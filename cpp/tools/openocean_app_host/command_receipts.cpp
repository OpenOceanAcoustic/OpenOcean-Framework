#include "command_receipts.hpp"

#include <set>
#include <stdexcept>

#include "openocean/hashing/semantic_encoding.hpp"
#include "openocean/io/json.hpp"
#include "openocean/io/read_text_file.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "response_encoding.hpp"
namespace openocean::app_host {
namespace {
constexpr std::size_t receipt_limit = 64U * 1024U;
constexpr std::size_t inline_result_limit = 16U * 1024U;
constexpr std::size_t result_limit = 8U * 1024U * 1024U - receipt_limit;
std::string digest(const nlohmann::json& value) {
    hashing::HashBuilder hash;
    auto status = hashing::append_semantic_value(hash, value);
    if (!status.ok()) throw std::invalid_argument(status.message());
    return hash.finalize().to_hex();
}
CommandReceipts::Json load(const std::filesystem::path& path, std::size_t limit = receipt_limit) {
    auto text = io::read_text_file_bounded(path, limit);
    if (!text.ok()) throw std::runtime_error(text.status().message());
    auto object = io::parse_json(text.value(), {.max_bytes = limit});
    if (!object.ok()) throw std::runtime_error(object.status().message());
    return CommandReceipts::Json(std::move(object).value());
}
}  // namespace
std::string_view to_string(ReceiptPolicy policy) noexcept {
    switch (policy) {
        case ReceiptPolicy::kNone:
            return "none";
        case ReceiptPolicy::kVolatile:
            return "volatile";
        case ReceiptPolicy::kDurable:
            return "durable";
    }
    return "durable";
}

ReceiptPolicy CommandReceipts::policy(std::string_view command) {
    // Cooperative pause/cancel are idempotent signals scoped to an existing
    // run and generation. They must reach the control plane without disk I/O.
    if (command == "request_pause" || command == "request_cancel") return ReceiptPolicy::kVolatile;
    // Explicit read-only catalog: new commands conservatively require receipts.
    static const std::set<std::string_view> reads{"faults",
                                                  "probe",
                                                  "ping",
                                                  "connect_control",
                                                  "command_receipt",
                                                  "command_receipt_result",
                                                  "list_control_commands",
                                                  "performance_policy",
                                                  "plugin_editor_description",
                                                  "plugin_catalog",
                                                  "list_sessions",
                                                  "project_status",
                                                  "list_blueprint_assets",
                                                  "get_blueprint_asset",
                                                  "project_history",
                                                  "project_recovery_candidates",
                                                  "diff_blueprint_assets",
                                                  "export_blueprint_document_json",
                                                  "export_graph_json",
                                                  "export_graph",
                                                  "list_blueprint_node_templates",
                                                  "list_interface_bindings",
                                                  "inspect_function_signature",
                                                  "inspect_composite_package",
                                                  "validate_composite_package",
                                                  "resolve_package_dependency_graph",
                                                  "recommend_adapters",
                                                  "validate_blueprint_asset",
                                                  "validate_graph",
                                                  "run_status",
                                                  "run_status_light",
                                                  "events_since",
                                                  "resource_status",
                                                  "simulation_status",
                                                  "language_program_status",
                                                  "trace_events",
                                                  "trace_summary",
                                                  "debug_status",
                                                  "debug_call_stack",
                                                  "debug_watch_values"};
    return reads.contains(command) ? ReceiptPolicy::kNone : ReceiptPolicy::kDurable;
}

bool CommandReceipts::required(std::string_view command) {
    return policy(command) == ReceiptPolicy::kDurable;
}
std::filesystem::path CommandReceipts::directory(const std::string& id) const {
    if (id.empty() || id.size() > 4096)
        throw std::invalid_argument("Receipt identity exceeds its byte limit");
    const auto key = digest(id);
    return root_ / key.substr(0, 2) / key;
}
void CommandReceipts::store(const std::filesystem::path& path, const Json& value) const {
    auto text = encode_response(value, receipt_limit);
    resource::AtomicFileWriter writer(path);
    auto status = writer.open();
    if (status.ok()) status = writer.write(text.data(), text.size());
    if (status.ok()) status = writer.commit();
    if (!status.ok()) throw std::runtime_error(status.message());
}
CommandReceipts::Json CommandReceipts::query(const std::string& id) const {
    const auto folder = directory(id);
    if (!std::filesystem::exists(folder))
        return Json{{"request_id", id}, {"state", "not_found"}, {"evidence", "no durable receipt"}};
    const auto path = folder / "receipt.json";
    if (!std::filesystem::exists(path))
        return Json{{"request_id", id},
                    {"state", "unknown"},
                    {"evidence", "claim exists but receipt publication is incomplete"}};
    auto record = load(path);
    if (record.at("format") != "openocean.command_receipt.v1" || record.at("request_id") != id)
        throw std::runtime_error("Receipt identity or format mismatch");
    return record;
}
std::optional<CommandReceipts::Json> CommandReceipts::claim(const Json& request,
                                                            std::uint64_t generation) {
    const auto id = request.at("id").get<std::string>();
    nlohmann::json semantic = request;
    for (const auto* field : {"id", "deadline_unix_ms", "host_generation"}) semantic.erase(field);
    const auto fingerprint = digest(semantic);
    const auto folder = directory(id);
    std::filesystem::create_directories(root_);
    // Sync each newly reachable directory through the existing atomic writer.
    // No command may execute while its claim can disappear after a crash.
    store(root_.parent_path() / "command_receipts.layout.json",
          Json{{"format", "openocean.command_receipt_layout.v1"}});
    std::filesystem::create_directories(folder.parent_path());
    store(root_ / (folder.parent_path().filename().string() + ".index.json"),
          Json{{"format", "openocean.command_receipt_shard.v1"}});
    if (!std::filesystem::create_directory(folder)) {
        auto previous = query(id);
        if (previous.contains("request_digest") && previous.at("request_digest") != fingerprint)
            throw std::invalid_argument("Request identity was already used with different content");
        return previous;
    }
    store(folder.parent_path() / (folder.filename().string() + ".claim.json"),
          Json{{"request_id", id}});
    // The claim directory survives any failure here. An absent/partial receipt
    // means unknown, never permission to run the request again.
    Json record{{"format", "openocean.command_receipt.v1"},
                {"request_id", id},
                {"command", request.at("command")},
                {"host_generation", generation},
                {"request_digest_algorithm", "semantic_encoding.v1.xxhash256"},
                {"request_digest", fingerprint},
                {"run_id", request.value("run_id", std::string{})},
                {"state", "accepted"}};
    store(folder / "receipt.json", record);
    return std::nullopt;
}

CommandReceipts::Json CommandReceipts::result(const std::string& id) const {
    const auto record = query(id);
    if (record.value("state", "") != "completed" && record.value("state", "") != "rejected")
        throw std::runtime_error(
            "Original command result is not confirmed; reconciliation is required");
    if (record.contains("response") && record.contains("response_ref"))
        throw std::runtime_error("Receipt has conflicting result representations");
    Json response;
    if (record.contains("response")) {
        response = record.at("response");
    } else if (record.contains("response_ref")) {
        const auto& ref = record.at("response_ref");
        if (ref.at("request_id") != id || !ref.at("bytes").is_number_unsigned())
            throw std::runtime_error("Receipt result reference identity or size is invalid");
        const auto bytes = ref.at("bytes").get<std::uint64_t>();
        const auto path = directory(id) / "response.json";
        if (bytes > result_limit || std::filesystem::is_symlink(path) ||
            std::filesystem::file_size(path) != bytes)
            throw std::runtime_error("Receipt result size or file ownership is invalid");
        response = load(path, result_limit);
        if (ref.at("digest") != digest(nlohmann::json(response)))
            throw std::runtime_error("Receipt result reference digest mismatch");
    } else {
        throw std::runtime_error(
            "Legacy receipt has no retained original response; use its authoritative result or "
            "reconcile");
    }
    if (!response.is_object() || response.value("id", "") != id ||
        response.at("command") != record.at("command") ||
        record.at("response_digest") != digest(nlohmann::json(response)))
        throw std::runtime_error("Receipt original response identity or digest mismatch");
    return response;
}

void CommandReceipts::executing(const std::string& id) {
    auto record = query(id);
    if (record.at("state") != "accepted")
        throw std::runtime_error("Receipt cannot begin execution from this state");
    record["state"] = "executing";
    store(directory(id) / "receipt.json", record);
}
void CommandReceipts::finish(const std::string& id, const Json& response, bool rejected) {
    auto record = query(id);
    if (record.value("state", "") != "accepted" && record.value("state", "") != "executing")
        throw std::runtime_error("Receipt cannot finish from this state");
    if (!response.is_object() || response.value("id", "") != id ||
        response.at("command") != record.at("command"))
        throw std::invalid_argument("Original response identity does not match its receipt");
    // Publish result content before the receipt that references it. A crash in
    // between leaves an executing claim, never permission to replay the command.
    const auto encoded = encode_response(response, result_limit);
    const auto response_digest = digest(nlohmann::json(response));
    if (encoded.size() <= inline_result_limit) {
        record["response"] = response;
    } else {
        resource::AtomicFileWriter writer(directory(id) / "response.json");
        auto written = writer.open();
        if (written.ok()) written = writer.write(encoded.data(), encoded.size());
        if (written.ok()) written = writer.commit();
        if (!written.ok()) throw std::runtime_error(written.message());
        record["response_ref"] = Json{{"request_id", id},
                                      {"bytes", encoded.size()},
                                      {"digest", response_digest},
                                      {"query", "command_receipt_result"}};
    }
    record["durability"] = "durable";
    record["response_digest"] = response_digest;
    record["response_ok"] = response.value("ok", false);
    record["state"] = rejected ? "rejected" : "completed";
    if (response.contains("result") && response["result"].is_object()) {
        const auto& result = response["result"];
        if (result.contains("run_id") && result["run_id"].is_string())
            record["run_id"] = result["run_id"];
    }
    store(directory(id) / "receipt.json", record);
}
}  // namespace openocean::app_host
