#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"
#include "openocean/compiler/execution_plan.hpp"
#include "openocean/concurrency/cancellation_token.hpp"
#include "openocean/core/field_path.hpp"
#include "openocean/plugin/manifest.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/schema/schema.hpp"
#include "openocean/types/type_registry.hpp"

namespace openocean::command {

using DataPayload = runtime::RunContext::DataPayload;

inline constexpr std::string_view kCommandPluginId = "openocean.command";
inline constexpr std::string_view kCommandExternalNodeId = "Command.External";
inline constexpr std::string_view kCommandJsonSchemaId = "CommandJson";
inline constexpr std::string_view kCommandArtifactSchemaId = "CommandArtifact";
inline constexpr std::string_view kCommandSpecSchemaId = "CommandSpec";
inline constexpr std::string_view kCommandJsonTypeId = "command.json";
inline constexpr std::string_view kCommandArtifactTypeId = "command.artifact";
inline constexpr std::string_view kCommandInputPinId = "input";
inline constexpr std::string_view kCommandOutputPinId = "output";

struct LiteralArgument {
    std::string text;
};
enum class StagingReference { kInputFile, kOutputFile, kDirectory };
struct InputReference {
    core::FieldPath path;
};
using ArgumentPart = std::variant<LiteralArgument, StagingReference, InputReference>;
struct CommandArgument {
    std::vector<ArgumentPart> parts;
};
void to_json(nlohmann::json& value, const CommandArgument& argument);
void from_json(const nlohmann::json& value, CommandArgument& argument);
[[nodiscard]] Result<std::vector<CommandArgument>> parse_legacy_command_arguments(
    const std::vector<std::string>& arguments);

struct CommandSpec {
    std::filesystem::path executable;
    std::vector<std::string> arguments;  // External source-compatibility adapter only.
    std::optional<std::vector<CommandArgument>> argument_templates;
    std::filesystem::path staging_root;
    std::string input_file = "input.json";
    std::string output_file = "output.json";
    std::string output_pin_id = "output";
    std::string cache_identity;
    std::chrono::milliseconds timeout{30000};
    int expected_exit_code = 0;
    std::size_t max_stdout_bytes = 64U * 1024U;
    std::size_t max_stderr_bytes = 64U * 1024U;
    std::size_t max_output_bytes = 1024U * 1024U;
    bool require_json_input = true;
    bool require_json_output = true;
    bool input_via_stdin = false;
    bool output_from_stdout = false;
    bool output_as_artifact = false;
    std::string output_artifact_media_type = "application/octet-stream";
    std::string output_artifact_content_encoding = "binary";
    bool keep_staging_on_failure = false;
    bool keep_staging_on_success = false;
    bool allow_path_traversal = false;
};

struct ProcessRunRequest {
    std::shared_ptr<process::ProcessWorkerBudget> worker_budget;
    const void* budget_owner = nullptr;
    // In-memory control only; never serialized or included in cache identity.
    concurrency::CancellationToken cancellation;
    std::filesystem::path executable;
    std::vector<std::string> arguments;
    std::filesystem::path working_directory;
    std::filesystem::path stdin_path;
    std::chrono::milliseconds timeout{30000};
    std::size_t max_stdout_bytes = 64U * 1024U;
    std::size_t max_stderr_bytes = 64U * 1024U;
};

struct ProcessResult {
    int exit_code = -1;
    bool timed_out = false;
    bool stdout_truncated = false;
    bool stderr_truncated = false;
    std::string stdout_text;
    std::string stderr_text;
};

struct StagingArea {
    std::filesystem::path directory;
    std::filesystem::path input_path;
    std::filesystem::path output_path;
};

struct CommandResult {
    Status status = Status::Ok();
    int exit_code = -1;
    bool timed_out = false;
    bool stdout_truncated = false;
    bool stderr_truncated = false;
    bool kept_staging = false;
    std::string stdout_text;
    std::string stderr_text;
    std::filesystem::path staging_directory;
    std::filesystem::path output_path;
    DataPayload output_payload;

    [[nodiscard]] bool ok() const noexcept { return status.ok(); }
};

class FileStaging {
public:
    [[nodiscard]] Result<StagingArea> prepare(const CommandSpec& spec,
                                              const DataPayload& input_payload) const;
    [[nodiscard]] Result<DataPayload> read_output(const CommandSpec& spec,
                                                  const StagingArea& area) const;
    [[nodiscard]] Status cleanup(const StagingArea& area) const;
};

class ProcessRunner {
public:
    [[nodiscard]] Result<ProcessResult> run(const ProcessRunRequest& request) const;
};

class CommandRuntime {
public:
    [[nodiscard]] CommandResult run(
        const CommandSpec& spec, const DataPayload& input_payload,
        concurrency::CancellationToken cancellation = {},
        std::shared_ptr<process::ProcessWorkerBudget> worker_budget = nullptr,
        const void* budget_owner = nullptr) const;
};

struct CommandRuntimeOptions {
    std::shared_ptr<process::ProcessWorkerBudget> worker_budget;
    const void* budget_owner = nullptr;
    std::unordered_map<std::string, CommandSpec> specs_by_node_id;
    std::unordered_map<runtime::ExecutorKey, CommandSpec> specs_by_executor_key;
    std::unordered_map<std::string, CommandSpec> specs_by_manifest_node_id;
    std::unordered_map<std::string, DataPayload> default_inputs_by_node_id;
    DataPayload default_input_payload = DataPayload{'{', '}'};
    std::string default_manifest_node_id = "Command.External";
    bool require_cache_identity = true;
};

[[nodiscard]] Result<CommandSpec> prepare_command_spec(const CommandSpec& spec);
[[nodiscard]] Result<std::vector<std::string>> expand_command_arguments(
    const std::vector<CommandArgument>& arguments, const StagingArea& area,
    const nlohmann::json& input);
[[nodiscard]] Status validate_command_spec(const CommandSpec& spec);
[[nodiscard]] std::string command_spec_to_json(const CommandSpec& spec);
[[nodiscard]] Result<CommandSpec> command_spec_from_json(std::string_view json_text);
[[nodiscard]] plugin::PluginManifest command_plugin_manifest();
[[nodiscard]] std::vector<schema::Schema> command_schemas();
[[nodiscard]] std::vector<types::PinType> command_pin_types();
[[nodiscard]] types::TypeRegistry command_type_registry();

void to_json(nlohmann::json& j, const CommandSpec& spec);
void from_json(const nlohmann::json& j, CommandSpec& spec);

[[nodiscard]] Status install_command_node_executor(runtime::NodeExecutorRegistry& registry,
                                                   CommandRuntimeOptions options);

}  // namespace openocean::command
