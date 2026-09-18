#include <array>
#include <atomic>
#include <functional>
#include <thread>

#include "command_receipts.hpp"
#include "command_scheduler.hpp"
#include "host_internal.hpp"
#include "openocean/io/json.hpp"
#include "openocean/process/local_control_channel.hpp"
#include "openocean/resource/scope_guard.hpp"
#include "response_publisher.hpp"
namespace openocean::app_host {
namespace {
bool control_command(std::string_view name) {
    return name == "request_cancel" || name == "request_pause" || name == "run_status_light" ||
           name == "performance_policy" || name == "ping" || name == "command_receipt" ||
           name == "faults";
}
}  // namespace
int run_interactive(const InteractiveOptions& options) {
    using Clock = CommandScheduler::Clock;
    const auto config = engine_config(options.workspace_root, options.plugin_store_root);
    openocean::app::OpenOceanEngine engine(config);
    const auto& policy = config.performance;
    const auto write_timeout = std::chrono::milliseconds(policy.response_write_timeout_ms);
    std::atomic<bool> stopping{}, control_ready{}, ordinary_fault{};
    std::uint64_t generation = 0;
    std::unique_ptr<process::LocalControlChannel> control;
    std::unique_ptr<ResponsePublisher> control_output;
    std::thread control_reader;
    ResponsePublisher ordinary_output(policy.response_frame_bytes, policy.response_queue_bytes,
                                      policy.command_queue_count, write_timeout,
                                      process::write_standard_output);
    CommandScheduler scheduler(policy);
    CommandReceipts receipts(config.workspace_root / "command_receipts");
    auto publish = [&](const Json& response, bool on_control, Clock::time_point deadline) {
        if (on_control)
            control_output->publish(response, deadline);
        else
            ordinary_output.publish(response, deadline);
    };
    auto fail_transport = [&](bool on_control) noexcept {
        if (on_control) {
            stopping = true;
            if (control) control->shutdown();
        } else
            ordinary_fault = true;
    };
    std::function<void(Json, bool, std::size_t)> dispatch;
    resource::ScopeGuard shutdown([&]() noexcept {
        stopping = true;
        if (control) control->shutdown();
        try {
            (void)engine.request_shutdown();
        } catch (...) {
        }
        if (control_reader.joinable()) control_reader.join();
        scheduler.stop();
        scheduler.drain();
        if (control_output) control_output->close();
        ordinary_output.close();
    });
    dispatch = [&](Json request, bool on_control, std::size_t bytes) {
        const auto accepted = Clock::now();
        auto deadline = accepted + std::chrono::minutes(2);
        std::string id, command;
        try {
            if (!request.is_object() || !request.contains("id") || !request["id"].is_string() ||
                !request.contains("command") || !request["command"].is_string())
                throw std::invalid_argument("Requests require string id and command fields");
            id = request["id"].get<std::string>();
            command = request["command"].get<std::string>();
            if (id.empty() || command.empty())
                throw std::invalid_argument("Request identity is empty");
            if (request.contains("deadline_unix_ms")) {
                const auto& value = request["deadline_unix_ms"];
                if (!value.is_number_unsigned() ||
                    value.get<std::uint64_t>() > static_cast<std::uint64_t>(INT64_MAX))
                    throw std::invalid_argument(
                        "deadline_unix_ms must be a finite positive integer");
                const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::system_clock::now().time_since_epoch())
                                        .count();
                deadline = accepted + std::chrono::milliseconds(std::clamp<std::int64_t>(
                                          value.get<std::int64_t>() - now_ms, 0, 86400000));
            }
            if (on_control && (!control_command(command) ||
                               request.value("host_generation", std::uint64_t{}) != generation))
                throw std::invalid_argument(
                    "Control command is unsupported or belongs to another host generation");
            if (command == "connect_control") {
                if (on_control || control_ready || !request.contains("port") ||
                    !request["port"].is_number_unsigned())
                    throw std::invalid_argument(
                        "Control bootstrap is invalid or already completed");
                const auto port = request["port"].get<std::uint64_t>();
                const auto token = request.at("token").get<std::string>();
                generation = request.at("generation").get<std::uint64_t>();
                if (!port || port > 65535 || !generation || token.size() != 64 ||
                    !std::all_of(token.begin(), token.end(), [](char c) {
                        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                    }))
                    throw std::invalid_argument("Control bootstrap identity is invalid");
                control = process::LocalControlChannel::connect(static_cast<std::uint16_t>(port),
                                                                accepted + write_timeout);
                const auto hello = encode_response(Json{{"format", "openocean.local_control.v1"},
                                                        {"token", token},
                                                        {"generation", generation}},
                                                   policy.control_frame_bytes) +
                                   "\n";
                control->send(hello, accepted + write_timeout);
                control_output = std::make_unique<ResponsePublisher>(
                    policy.control_frame_bytes, policy.control_response_bytes,
                    policy.control_queue_count, write_timeout,
                    [&](std::string_view line, Clock::time_point until) {
                        control->send(line, until);
                    });
                control_ready = true;
                control_reader = std::thread([&]() noexcept {
                    try {
                        while (!stopping && !control->closed()) {
                            auto line = control->receive(policy.control_frame_bytes, write_timeout);
                            if (!line) continue;
                            auto decoded = io::parse_json(
                                *line, {.max_bytes =
                                            static_cast<std::size_t>(policy.control_frame_bytes)});
                            if (!decoded.ok())
                                throw std::runtime_error("Invalid control JSON frame");
                            dispatch(Json(std::move(decoded).value()), true, line->size());
                        }
                    } catch (...) {
                        fail_transport(true);
                    }
                    stopping = true;
                });
                publish(interactive_success(
                            id, command,
                            Json{{"generation", generation}, {"independent_control", true}}),
                        false, deadline);
                return;
            }
            if (request.contains("required_capabilities") &&
                request["required_capabilities"].is_array()) {
                const auto& required = request["required_capabilities"];
                if (std::find(required.begin(), required.end(), "independent_control.v1") !=
                        required.end() &&
                    !control_ready)
                    throw std::invalid_argument(
                        "Independent control transport must be established before admission");
            }
            if (command == "command_receipt_result") {
                // Original responses may exceed a control frame. This read uses
                // only the bounded ordinary response channel.
                if (on_control)
                    throw std::invalid_argument("Read original results on the ordinary channel");
                auto result = receipts.result(request.at("request_id").get<std::string>());
                publish(interactive_success(id, command, Json{{"response", std::move(result)}}),
                        false, deadline);
                return;
            }
            if (command == "command_receipt") {
                auto receipt = receipts.query(request.at("request_id").get<std::string>());
                receipt["observed_generation"] = generation;
                if (receipt.value("host_generation", generation) != generation &&
                    (receipt.value("state", "") == "executing" ||
                     receipt.value("state", "") == "accepted")) {
                    receipt["last_confirmed_state"] = receipt["state"];
                    receipt["state"] = "unknown";
                }
                publish(interactive_success(id, command, std::move(receipt)), on_control, deadline);
                return;
            }
            if (command == "ping") {
                publish(interactive_success(id, command,
                                            Json{{"host", "openocean_app_host"},
                                                 {"mode", "interactive"},
                                                 {"generation", generation},
                                                 {"independent_control", control_ready.load()},
                                                 {"ordinary_available",
                                                  !ordinary_fault && !ordinary_output.failed()}}),
                        on_control, deadline);
                return;
            }
            const auto session = request.value("session_id", std::string{});
            bool concurrent = on_control;
            if (request.contains("required_capabilities") &&
                request["required_capabilities"].is_array()) {
                const auto& caps = request["required_capabilities"];
                concurrent = concurrent || std::find(caps.begin(), caps.end(),
                                                     "concurrent_commands.v1") != caps.end();
            }
            auto execute = [&, request = std::move(request), id, command, on_control, deadline](
                               bool expired, double queue_ms) {
                const auto started = Clock::now();
                try {
                    const auto receipt_policy = CommandReceipts::policy(command);
                    const bool tracked = receipt_policy == ReceiptPolicy::kDurable;
                    if (tracked) {
                        if (auto previous = receipts.claim(request, generation)) {
                            auto duplicate = interactive_failure(
                                id, command,
                                host_status(
                                    ErrorCode::kInvalidArgument,
                                    "Request identity already claimed; query its receipt instead "
                                    "of replaying",
                                    "request_id",
                                    "Use command_receipt with the original request identity."));
                            duplicate["receipt"] = std::move(*previous);
                            publish(duplicate, on_control, deadline);
                            return;
                        }
                    }
                    Json reply;
                    if (expired)
                        reply = interactive_failure(
                            id, command,
                            host_status(ErrorCode::kTimeout, "Command expired before execution",
                                        "deadline_unix_ms",
                                        "Query request status; do not replay mutations."));
                    else {
                        if (tracked) receipts.executing(id);
                        if (command == "shutdown") {
                            reply = interactive_success(id, command, Json{{"shutdown", true}});
                        } else {
                            auto result = execute_command(engine, options.workspace_root, request);
                            if (!result) throw std::runtime_error("Command produced no response");
                            reply = interactive_response(id, command, std::move(*result));
                        }
                    }
                    if (tracked) receipts.finish(id, reply, expired);
                    reply["receipt_policy"] = std::string(to_string(receipt_policy));
                    reply["timing"] =
                        Json{{"queue_ms", queue_ms},
                             {"processing_ms",
                              std::chrono::duration<double, std::milli>(Clock::now() - started)
                                  .count()}};
                    publish(reply, on_control, deadline);
                    if (command == "shutdown") stopping = true;
                } catch (...) {
                    publish(
                        interactive_failure(id, command,
                                            host_status(ErrorCode::kInternal,
                                                        "Command response failed; its execution "
                                                        "outcome requires reconciliation",
                                                        "app_host.response",
                                                        "Query the original request identity; "
                                                        "never automatically replay.")),
                        on_control, deadline);
                }
            };
            if (!concurrent) {
                scheduler.drain();
                execute(Clock::now() >= deadline, 0);
            } else {
                CommandScheduler::Work work{session, bytes, deadline, std::move(execute)};
                work.on_failure = [&, on_control](std::exception_ptr) {
                    fail_transport(on_control);
                };
                if (!scheduler.submit(std::move(work), on_control || control_command(command)))
                    publish(interactive_failure(
                                id, command,
                                host_status(ErrorCode::kResourceExhausted,
                                            "Command queue budget exhausted", "performance_policy",
                                            "Inspect the configured queue budget.")),
                            on_control, deadline);
            }
        } catch (...) {
            try {
                publish(
                    interactive_failure(
                        id, command,
                        host_status(ErrorCode::kInvalidArgument,
                                    "Invalid request or unavailable response transport", "request",
                                    "Inspect the request contract and transport state.")),
                    on_control, deadline);
            } catch (...) {
                fail_transport(on_control);
            }
        }
    };
    std::string pending;
    const auto dispatch_frame = [&](std::string_view frame) {
        auto decoded = io::parse_json(frame, {.max_bytes = kMaxScenarioBytes});
        if (decoded.ok()) {
            dispatch(Json(std::move(decoded).value()), false, frame.size());
            return;
        }
        publish(interactive_failure(
                    {}, {},
                    host_status(ErrorCode::kJsonSyntax, decoded.status().message(), "request",
                                "Send one valid JSON request object per NDJSON line.")),
                false, Clock::now() + write_timeout);
    };
    bool input_closed = false;
    while (!stopping) {
        if (control_ready && control_output->failed()) {
            stopping = true;
            break;
        }
        if (ordinary_fault || ordinary_output.failed()) {
            if (!input_closed) {
                process::close_standard_input();
                input_closed = true;
            }
            if (!control_ready) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        std::array<char, 4096> buffer{};
        try {
            auto count =
                process::read_standard_input(buffer, Clock::now() + std::chrono::milliseconds(100));
            if (!count) continue;
            if (*count == 0) {
                if (!pending.empty()) {
                    dispatch_frame(pending);
                }
                if (control_ready) {
                    ordinary_fault = true;
                    continue;
                }
                break;
            }
            for (std::size_t i = 0; i < *count; ++i) {
                if (buffer[i] == '\n') {
                    dispatch_frame(pending);
                    pending.clear();
                    if (stopping || ordinary_fault) break;
                } else {
                    if (pending.size() >= kMaxScenarioBytes)
                        throw std::length_error("Request frame exceeds byte limit");
                    pending.push_back(buffer[i]);
                }
            }
        } catch (...) {
            ordinary_fault = true;
        }
    }
    return (ordinary_fault || ordinary_output.failed() ||
            (control_ready && control_output->failed()))
               ? 2
               : 0;
}
}  // namespace openocean::app_host
