#include "descendant_process.hpp"
#include "openocean/wire/stable_abi.hpp"

#include <nlohmann/json.hpp>
#include "openocean/hashing/hash_builder.hpp"

#include <chrono>
#include <cstdlib>
#include <cstdint>
#include <string_view>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

using Json = nlohmann::json;

constexpr const char* kProtocolV1 = "openocean.process_worker.v1";
constexpr const char* kProtocolV2 = "openocean.process_worker.v2";
constexpr const char* kProtocolV3 = "openocean.process_worker.v3";
constexpr const char* kProtocolV4 = "openocean.process_worker.v4";

std::string test_executable;
bool fail_reset = false;
bool fail_health = false;

void write_response(Json response) {
    std::cout << response.dump() << '\n';
    std::cout.flush();
}

Json base_response(const Json& request) {
    return Json{
        {"protocol", request.value("protocol", kProtocolV1)},
        {"kind", request.value("kind", "")},
        {"request_id", request.value("request_id", "")},
        {"ok", true},
        {"payload", Json::object()},
    };
}

void respond_error(const Json& request, const std::string& message) {
    auto response = base_response(request);
    response["ok"] = false;
    response["error"] = message;
    write_response(std::move(response));
}

bool read_control_response(Json& response) {
    std::string line;
    if (!std::getline(std::cin, line)) return false;
    response = Json::parse(line, nullptr, false);
    return !response.is_discarded() && response.is_object();
}

bool write_shared_memory(const std::string& shared_name,
                         const std::string& text,
                         std::string& error) {
#ifdef _WIN32
    const auto handle = OpenFileMappingA(FILE_MAP_WRITE, FALSE, shared_name.c_str());
    if (handle == nullptr) {
        error = "OpenFileMappingA failed";
        return false;
    }
    auto* view = static_cast<unsigned char*>(MapViewOfFile(handle,
                                                           FILE_MAP_WRITE,
                                                           0,
                                                           0,
                                                           text.size()));
    if (view == nullptr) {
        CloseHandle(handle);
        error = "MapViewOfFile failed";
        return false;
    }
    std::memcpy(view, text.data(), text.size());
    UnmapViewOfFile(view);
    CloseHandle(handle);
    return true;
#else
    constexpr std::string_view prefix = "Local\\";
    if (!shared_name.starts_with(prefix) || text.empty()) {
        error = "invalid Framework shared mapping name or size";
        return false;
    }
    const auto name = "/" + shared_name.substr(prefix.size());
    const int fd = ::shm_open(name.c_str(), O_RDWR | O_CLOEXEC, 0);
    if (fd < 0) { error = "shm_open failed"; return false; }
    struct stat info{};
    if (::fstat(fd, &info) != 0 || info.st_size < 0 ||
        static_cast<std::uint64_t>(info.st_size) < text.size()) {
        ::close(fd);
        error = "shared mapping size is invalid";
        return false;
    }
    void* view = ::mmap(nullptr, text.size(), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    ::close(fd);
    if (view == MAP_FAILED) { error = "mmap failed"; return false; }
    std::memcpy(view, text.data(), text.size());
    const bool unmapped = ::munmap(view, text.size()) == 0;
    if (!unmapped) error = "munmap failed";
    return unmapped;
#endif
}

void handle_shared_artifact_run(const Json& request, const Json& payload) {
    const auto text = payload.value("text", "openocean-shared");
    auto alloc = base_response(request);
    alloc["kind"] = "alloc_request";
    alloc["payload"] = Json{
        {"run_id", payload.value("run_id", "mock-run")},
        {"node_id", payload.value("node_id", "sum_node")},
        {"artifact_id", payload.value("artifact_id", "mock_artifact")},
        {"schema_id", payload.value("schema_id", "openocean.mock.bytes.v1")},
        {"schema_version", payload.value("schema_version", "1")},
        {"media_type", "application/octet-stream"},
        {"producer_plugin_id", "example.process.sum"},
        {"producer_plugin_version", "1.0.0"},
        {"bytes", text.size()},
        {"dtype", "u8"},
        {"shape", Json::array({text.size()})},
        {"layout", "contiguous"},
        {"ephemeral", true},
    };
    write_response(std::move(alloc));

    Json alloc_response;
    if (!read_control_response(alloc_response) ||
        !alloc_response.value("ok", false)) {
        respond_error(request, "allocation response failed");
        return;
    }
    const auto alloc_payload = alloc_response.value("payload", Json::object());
    const auto lease_id = alloc_payload.value("lease_id", "");
    const auto shared_name = alloc_payload.value("shared_name", "");
    if (lease_id.empty() || shared_name.empty()) {
        respond_error(request, "allocation response is missing shared artifact identity");
        return;
    }

    if (payload.value("mode", "") == "incomplete_artifact_commit") {
        auto response = base_response(request);
        response["kind"] = "run_result";
        response["payload"] = Json{{"mode", "incomplete_artifact_commit"}};
        write_response(std::move(response));
        return;
    }

    std::string error;
    if (!write_shared_memory(shared_name, text, error)) {
        respond_error(request, error);
        return;
    }

    auto commit = base_response(request);
    commit["kind"] = "artifact_commit";
    commit["payload"] = Json{
        {"lease_id", lease_id},
        {"digest", payload.value("mode", "") == "shared_artifact_digest_mismatch"
                       ? "openocean-hash256:0000000000000000000000000000000000000000000000000000000000000000"
                       : payload.value("digest", "sha256:mock-shared-artifact")},
        {"bytes_written", payload.value("mode", "") == "shared_artifact_bytes_mismatch"
                              ? text.size() + 1U
                              : text.size()},
    };
    write_response(std::move(commit));

    Json commit_response;
    if (!read_control_response(commit_response) ||
        !commit_response.value("ok", false)) {
        respond_error(request, "artifact commit response failed");
        return;
    }

    auto response = base_response(request);
    response["kind"] = "run_result";
    response["payload"] = Json{
        {"mode", "shared_artifact"},
        {"bytes", text.size()},
        {"descriptor", commit_response.value("payload", Json::object()).value("descriptor", Json::object())},
    };
    write_response(std::move(response));
}

void handle_stable_envelope_run(const Json& request, const Json& payload) {
    const auto envelope_it = payload.find("envelope");
    if (envelope_it == payload.end() || !envelope_it->is_object()) {
        respond_error(request, "stable envelope payload is missing envelope object");
        return;
    }
    auto envelope = openocean::wire::payload_envelope_from_json(envelope_it->dump());
    if (envelope.is_error()) {
        respond_error(request, envelope.status().message());
        return;
    }
    auto response = base_response(request);
    response["payload"] = Json{
        {"mode", "stable_envelope"},
        {"stable_abi_version", envelope.value().stable_abi_version},
        {"encoding", envelope.value().encoding},
        {"schema_id", envelope.value().schema_id},
        {"schema_version", envelope.value().schema_version},
        {"interface_hash", envelope.value().interface_hash},
        {"payload_digest", envelope.value().payload_digest},
        {"transport", envelope.value().transport},
        {"envelope", *envelope_it},
    };
    write_response(std::move(response));
}

void handle_run(const Json& request) {
    const auto payload = request.value("payload", Json::object());
    const auto mode = payload.value("mode", "sum");

    if (mode == "tree_timeout" || mode == "tree_bad_json") {
        if (!spawn_test_descendant(test_executable, payload.at("marker").get<std::string>())) {
            respond_error(request, "failed to spawn descendant");
            return;
        }
        if (mode == "tree_timeout") std::this_thread::sleep_for(std::chrono::seconds(15));
        std::cout << "{invalid-json\n" << std::flush;
        return;
    }
    if (mode == "sleep") {
        std::this_thread::sleep_for(
            std::chrono::milliseconds(payload.value("ms", 1000)));
    }
    if (mode == "bad_json") {
        std::cout << "{not-json\n";
        std::cout.flush();
        return;
    }
    if (mode == "abrupt_exit") {
        std::_Exit(17);
    }
    if (mode == "stderr_overflow") {
        std::cerr << std::string(payload.value("bytes", std::size_t{8192}), 'e');
        std::cerr.flush();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (mode == "mismatch") {
        auto response = base_response(request);
        response["request_id"] = "wrong-request-id";
        write_response(std::move(response));
        return;
    }
    if (mode == "large_output") {
        const auto bytes = payload.value("bytes", std::size_t{8192});
        auto response = base_response(request);
        response["payload"] = Json{
            {"blob", std::string(bytes, 'x')},
        };
        write_response(std::move(response));
        return;
    }
    if (mode == "reset_failure") {
        fail_reset = true;
    }
    if (mode == "health_failure") {
        fail_health = true;
    }
    if (mode == "shared_artifact" ||
        mode == "shared_artifact_bytes_mismatch" ||
        mode == "shared_artifact_digest_mismatch" ||
        mode == "incomplete_artifact_commit") {
        handle_shared_artifact_run(request, payload);
        return;
    }
    if (mode == "stable_envelope") {
        handle_stable_envelope_run(request, payload);
        return;
    }
    if (mode == "echo_env") {
        const auto name = payload.value("name", "");
        const char* value = name.empty() ? nullptr : std::getenv(name.c_str());
        auto response = base_response(request);
        response["payload"] = Json{{"name", name}, {"value", value == nullptr ? "" : value}};
        write_response(std::move(response));
        return;
    }
    if (mode == "request_identity") {
        auto response = base_response(request);
        response["payload"] = Json{
            {"request_id", request.value("request_id", "")},
            {"run_id", request.value("run_id", "")},
            {"node_id", request.value("node_id", "")},
        };
        write_response(std::move(response));
        return;
    }
    if (mode == "console_diagnostics") {
        auto response = base_response(request);
        response["payload"] = Json{
            {"result", 2},
            {"diagnostics", Json::array({Json{
                {"severity", "info"},
                {"message", "OOB calculation finished in 74 milliseconds"},
            }})},
        };
        write_response(std::move(response));
        return;
    }
    if (mode == "export_record") {
        auto response = base_response(request);
        response["payload"] = Json{{"export_record", Json{
            {"relative_path", "results/oob-output.shd"},
            {"bytes", 4092088},
            {"sha256", "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},
        }}};
        write_response(std::move(response));
        return;
    }

    const auto lhs = payload.value("lhs", 1);
    const auto rhs = payload.value("rhs", 1);
    auto response = base_response(request);
    response["payload"] = Json{
        {"result", lhs + rhs},
        {"mode", mode},
    };
    write_response(std::move(response));
}

void handle_request(const Json& request) {
    const auto kind = request.value("kind", "");
    const auto protocol = request.value("protocol", "");
    if (protocol != kProtocolV1 && protocol != kProtocolV2 && protocol != kProtocolV3 &&
        protocol != kProtocolV4) {
        respond_error(request, "bad protocol");
        return;
    }
    if (kind == "init") {
        write_response(base_response(request));
        return;
    }
    if (kind == "run") {
        handle_run(request);
        return;
    }
    if (kind == "sim_init" || kind == "sim_activate" || kind == "sim_restore" ||
        kind == "sim_finalize") {
        handle_run(request);
        return;
    }
    if (kind == "sim_checkpoint") {
        openocean::hashing::HashBuilder state_hash;
        state_hash.update("AQID");
        auto response = base_response(request);
        response["payload"] = Json{{"schema_id", "mock.state.v1"},
                                   {"schema_version", 1},
                                   {"state", "AQID"},
                                   {"digest", state_hash.finalize().to_hex()}};
        write_response(std::move(response));
        return;
    }
    if (kind == "reset") {
        if (fail_reset) {
            respond_error(request, "reset failed by test mode");
            return;
        }
        write_response(base_response(request));
        return;
    }
    if (kind == "health") {
        if (fail_health) {
            respond_error(request, "health failed by test mode");
            return;
        }
        write_response(base_response(request));
        return;
    }
    if (kind == "shutdown") {
        write_response(base_response(request));
        return;
    }
    respond_error(request, "unknown kind");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--tree-descendant")
        return write_delayed_descendant_marker(argv[2]);
    test_executable = argv[0];
    std::string line;
    while (std::getline(std::cin, line)) {
        const auto request = Json::parse(line, nullptr, false);
        if (request.is_discarded()) {
            std::cout << "{\"protocol\":\"" << kProtocolV1
                      << "\",\"kind\":\"parse\",\"request_id\":\"\",\"ok\":false,"
                         "\"error\":\"bad json\"}\n";
            std::cout.flush();
            continue;
        }
        const auto kind = request.value("kind", "");
        handle_request(request);
        if (kind == "shutdown") return 0;
    }
    return 0;
}
