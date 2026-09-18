#include "openocean/resource/performance_policy.hpp"

#include <limits>

#include "openocean/io/json.hpp"
#include "openocean/io/read_text_file.hpp"
namespace openocean::resource {
namespace {
Status invalid(const std::string& field) {
    return Status::Error(
        ErrorCode::kInvalidArgument, "PerformancePolicy requires a finite positive supported value",
        "performance_policy", {}, {}, field,
        "Adjust the named field in OPENOCEAN_PERFORMANCE_POLICY; physical inputs are unchanged.");
}
}  // namespace
Status PerformancePolicy::validate() const {
    if (command_queue_count == 0 ||
        command_queue_count > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                                  std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("command_queue_count");
    if (command_queue_bytes == 0 ||
        command_queue_bytes > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                                  std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("command_queue_bytes");
    if (control_queue_count == 0 ||
        control_queue_count > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                                  std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("control_queue_count");
    if (control_queue_bytes == 0 ||
        control_queue_bytes > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                                  std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("control_queue_bytes");
    if (upload_file_bytes == 0 ||
        upload_file_bytes > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                                std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("upload_file_bytes");
    if (upload_total_bytes == 0 ||
        upload_total_bytes > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                                 std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("upload_total_bytes");
    if (upload_file_count == 0 ||
        upload_file_count > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                                std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("upload_file_count");
    if (cache_bytes == 0 || cache_bytes > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                                              std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("cache_bytes");
    if (cache_entries == 0 ||
        cache_entries > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                            std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("cache_entries");
    if (cache_entry_bytes == 0 ||
        cache_entry_bytes > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                                std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("cache_entry_bytes");
    if (inline_engine_bytes == 0 ||
        inline_engine_bytes > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                                  std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("inline_engine_bytes");
    if (inline_run_bytes == 0 ||
        inline_run_bytes > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                               std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("inline_run_bytes");
    if (metadata_cache_bytes == 0 ||
        metadata_cache_bytes > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                                   std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("metadata_cache_bytes");
    if (history_cache_bytes == 0 ||
        history_cache_bytes > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                                  std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("history_cache_bytes");
    if (trace_cache_bytes == 0 ||
        trace_cache_bytes > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                                std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("trace_cache_bytes");
    if (compile_nodes == 0 ||
        compile_nodes > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                            std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("compile_nodes");
    if (compile_edges == 0 ||
        compile_edges > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                            std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("compile_edges");
    if (compile_bytes == 0 ||
        compile_bytes > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                            std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("compile_bytes");
    if (compile_timeout_ms == 0 ||
        compile_timeout_ms > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                                 std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("compile_timeout_ms");
    if (io_workers == 0 || io_workers > static_cast<std::uint64_t>(std::min<std::uint64_t>(
                                            std::numeric_limits<std::size_t>::max(), INT64_MAX)))
        return invalid("io_workers");
    if (!control_frame_bytes || control_frame_bytes > static_cast<std::uint64_t>(INT64_MAX))
        return invalid("control_frame_bytes");
    if (!control_response_bytes || control_response_bytes > static_cast<std::uint64_t>(INT64_MAX))
        return invalid("control_response_bytes");
    if (!response_frame_bytes || response_frame_bytes > static_cast<std::uint64_t>(INT64_MAX))
        return invalid("response_frame_bytes");
    if (!response_queue_bytes || response_queue_bytes > static_cast<std::uint64_t>(INT64_MAX))
        return invalid("response_queue_bytes");
    if (!response_write_timeout_ms ||
        response_write_timeout_ms > static_cast<std::uint64_t>(INT64_MAX))
        return invalid("response_write_timeout_ms");
    if (control_frame_bytes > control_response_bytes || response_frame_bytes > response_queue_bytes)
        return invalid("response_policy.relationships");
    if (upload_file_bytes > upload_total_bytes || inline_run_bytes > inline_engine_bytes ||
        cache_entry_bytes > cache_bytes || io_workers > 64)
        return invalid("policy.relationships");
    return Status::Ok();
}
nlohmann::json PerformancePolicy::to_json() const {
    return {{"format", "openocean.performance-policy.v1"},
            {"command_queue_count", command_queue_count},
            {"command_queue_bytes", command_queue_bytes},
            {"control_queue_count", control_queue_count},
            {"control_queue_bytes", control_queue_bytes},
            {"upload_file_bytes", upload_file_bytes},
            {"upload_total_bytes", upload_total_bytes},
            {"upload_file_count", upload_file_count},
            {"cache_bytes", cache_bytes},
            {"cache_entries", cache_entries},
            {"cache_entry_bytes", cache_entry_bytes},
            {"inline_engine_bytes", inline_engine_bytes},
            {"inline_run_bytes", inline_run_bytes},
            {"metadata_cache_bytes", metadata_cache_bytes},
            {"history_cache_bytes", history_cache_bytes},
            {"trace_cache_bytes", trace_cache_bytes},
            {"compile_nodes", compile_nodes},
            {"compile_edges", compile_edges},
            {"compile_bytes", compile_bytes},
            {"compile_timeout_ms", compile_timeout_ms},
            {"io_workers", io_workers},
            {"control_frame_bytes", control_frame_bytes},
            {"control_response_bytes", control_response_bytes},
            {"response_frame_bytes", response_frame_bytes},
            {"response_queue_bytes", response_queue_bytes},
            {"response_write_timeout_ms", response_write_timeout_ms}};
}
Result<PerformancePolicy> PerformancePolicy::from_json(const nlohmann::json& value) try {
    PerformancePolicy policy;
    if (!value.is_object() || value.value("format", "") != "openocean.performance-policy.v1")
        return Result<PerformancePolicy>::Error(invalid("format"));
    const auto defaults = policy.to_json();
    for (auto it = value.begin(); it != value.end(); ++it) {
        if (!defaults.contains(it.key()))
            return Result<PerformancePolicy>::Error(invalid(it.key()));
        if (it.key() != "format" && (!it->is_number_integer() ||
                                     (!it->is_number_unsigned() && it->get<std::int64_t>() <= 0)))
            return Result<PerformancePolicy>::Error(invalid(it.key()));
    }
    if (value.contains("command_queue_count"))
        policy.command_queue_count = value.at("command_queue_count").get<std::uint64_t>();
    if (value.contains("command_queue_bytes"))
        policy.command_queue_bytes = value.at("command_queue_bytes").get<std::uint64_t>();
    if (value.contains("control_queue_count"))
        policy.control_queue_count = value.at("control_queue_count").get<std::uint64_t>();
    if (value.contains("control_queue_bytes"))
        policy.control_queue_bytes = value.at("control_queue_bytes").get<std::uint64_t>();
    if (value.contains("upload_file_bytes"))
        policy.upload_file_bytes = value.at("upload_file_bytes").get<std::uint64_t>();
    if (value.contains("upload_total_bytes"))
        policy.upload_total_bytes = value.at("upload_total_bytes").get<std::uint64_t>();
    if (value.contains("upload_file_count"))
        policy.upload_file_count = value.at("upload_file_count").get<std::uint64_t>();
    if (value.contains("cache_bytes"))
        policy.cache_bytes = value.at("cache_bytes").get<std::uint64_t>();
    if (value.contains("cache_entries"))
        policy.cache_entries = value.at("cache_entries").get<std::uint64_t>();
    if (value.contains("cache_entry_bytes"))
        policy.cache_entry_bytes = value.at("cache_entry_bytes").get<std::uint64_t>();
    if (value.contains("inline_engine_bytes"))
        policy.inline_engine_bytes = value.at("inline_engine_bytes").get<std::uint64_t>();
    if (value.contains("inline_run_bytes"))
        policy.inline_run_bytes = value.at("inline_run_bytes").get<std::uint64_t>();
    if (value.contains("metadata_cache_bytes"))
        policy.metadata_cache_bytes = value.at("metadata_cache_bytes").get<std::uint64_t>();
    if (value.contains("history_cache_bytes"))
        policy.history_cache_bytes = value.at("history_cache_bytes").get<std::uint64_t>();
    if (value.contains("trace_cache_bytes"))
        policy.trace_cache_bytes = value.at("trace_cache_bytes").get<std::uint64_t>();
    if (value.contains("compile_nodes"))
        policy.compile_nodes = value.at("compile_nodes").get<std::uint64_t>();
    if (value.contains("compile_edges"))
        policy.compile_edges = value.at("compile_edges").get<std::uint64_t>();
    if (value.contains("compile_bytes"))
        policy.compile_bytes = value.at("compile_bytes").get<std::uint64_t>();
    if (value.contains("compile_timeout_ms"))
        policy.compile_timeout_ms = value.at("compile_timeout_ms").get<std::uint64_t>();
    if (value.contains("io_workers"))
        policy.io_workers = value.at("io_workers").get<std::uint64_t>();
    if (value.contains("control_frame_bytes"))
        policy.control_frame_bytes = value.at("control_frame_bytes").get<std::uint64_t>();
    if (value.contains("control_response_bytes"))
        policy.control_response_bytes = value.at("control_response_bytes").get<std::uint64_t>();
    if (value.contains("response_frame_bytes"))
        policy.response_frame_bytes = value.at("response_frame_bytes").get<std::uint64_t>();
    if (value.contains("response_queue_bytes"))
        policy.response_queue_bytes = value.at("response_queue_bytes").get<std::uint64_t>();
    if (value.contains("response_write_timeout_ms"))
        policy.response_write_timeout_ms =
            value.at("response_write_timeout_ms").get<std::uint64_t>();
    auto status = policy.validate();
    if (!status.ok()) return Result<PerformancePolicy>::Error(status);
    return Result<PerformancePolicy>::Ok(policy);
} catch (const std::exception&) {
    return Result<PerformancePolicy>::Error(invalid("policy"));
}
Result<PerformancePolicy> PerformancePolicy::load(const std::filesystem::path& path) {
    auto text = io::read_text_file_bounded(path, 65536);
    if (!text.ok()) return Result<PerformancePolicy>::Error(text.status());
    auto value = io::parse_json(text.value(), io::JsonParseOptions{.max_bytes = 65536});
    if (!value.ok()) return Result<PerformancePolicy>::Error(value.status());
    return from_json(value.value());
}
}  // namespace openocean::resource
