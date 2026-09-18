#include <fstream>
#include <iostream>
#include <thread>

#include "fixture.hpp"
#include "openocean/hashing/hash_builder.hpp"
#ifndef OO_GIT_COMMIT
#define OO_GIT_COMMIT "unknown"
#endif
int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--acceptance-identity") {
        std::cout << nlohmann::json{{"compiled_commit", OO_GIT_COMMIT},
                                    {"fixture", "openocean.acceptance.reference.v1"}}
                         .dump()
                  << '\n';
        return 0;
    }
    using namespace openocean;
    auto spec = acceptance::package(std::filesystem::absolute(argv[0]));
    return plugin::run_cpp_model_worker(
        spec, acceptance::input_schema, acceptance::output_schema,
        [](const nlohmann::ordered_json& input,
           plugin::WorkerInvocationContext& context) -> Result<nlohmann::ordered_json> {
            const auto mode = input.at("mode").get<std::string>();
            if (input.contains("evidence_path") &&
                !input.at("evidence_path").get<std::string>().empty()) {
                const auto path = std::filesystem::path(
                    input.at("evidence_path").get<std::string>() + ".started.json");
                std::filesystem::create_directories(path.parent_path());
                std::ofstream started(path);
                started << nlohmann::json{{"run_id", context.run_id()},
                                          {"node_id", context.node_id()}}
                               .dump();
            }
            if (mode == "crash") std::_Exit(17);
            if (mode == "failure")
                return Result<nlohmann::ordered_json>::Error(ErrorCode::kTaskFailed,
                                                             "acceptance injected failure");
            const auto size = input.at("artifact_bytes").get<std::size_t>();
            if (size > std::size_t{512} * 1024U * 1024U)
                return Result<nlohmann::ordered_json>::Error(ErrorCode::kResourceExhausted,
                                                             "fixture allocation is bounded");
            std::vector<std::uint8_t> bytes(size,
                                            static_cast<std::uint8_t>(input.at("lhs").get<int>()));
            hashing::HashBuilder hash;
            hash.update(bytes.data(), bytes.size());
            const auto digest = hash.finalize().to_hex();
            if (size) {
                plugin::WorkerArtifactSpec artifact;
                artifact.artifact_id = "reference-result";
                artifact.schema_id = "acceptance.bytes.v1";
                artifact.dtype = "u8";
                artifact.shape = {size};
                auto published = context.publish_artifact(artifact, bytes);
                if (!published.ok())
                    return Result<nlohmann::ordered_json>::Error(published.status());
                auto read = context.read_artifact(published.value());
                if (!read.ok()) return Result<nlohmann::ordered_json>::Error(read.status());
                if (read.value() != bytes)
                    return Result<nlohmann::ordered_json>::Error(ErrorCode::kCacheCorrupt,
                                                                 "artifact roundtrip mismatch");
            }
            if (mode == "failure_after_artifact" || mode == "crash_after_artifact") {
                const auto path = input.value("evidence_path", std::string{});
                if (!path.empty()) {
                    std::ofstream fault(path + ".fault.json");
                    fault << nlohmann::json{
                        {"run_id", context.run_id()},
                        {"node_id", context.node_id()},
                        {"mode", mode},
                        {"artifact_bytes",
                         size}}.dump();
                    fault.flush();
                    if (!fault)
                        return Result<nlohmann::ordered_json>::Error(
                            ErrorCode::kIoError, "cannot write injected fault evidence");
                }
            }
            if (mode == "failure_after_artifact")
                return Result<nlohmann::ordered_json>::Error(
                    ErrorCode::kTaskFailed, "acceptance failure after artifact commit");
            if (mode == "crash_after_artifact") std::_Exit(17);
            std::this_thread::sleep_for(std::chrono::milliseconds(input.at("delay_ms").get<int>()));
            if (input.contains("evidence_path") &&
                !input.at("evidence_path").get<std::string>().empty()) {
                const auto path =
                    std::filesystem::path(input.at("evidence_path").get<std::string>());
                std::filesystem::create_directories(path.parent_path());
                std::ofstream proof(path, std::ios::out | std::ios::trunc);
                if (!proof)
                    return Result<nlohmann::ordered_json>::Error(ErrorCode::kIoError,
                                                                 "cannot write fixture evidence");
                proof << nlohmann::ordered_json{
                    {"run_id", context.run_id()},
                    {"node_id", context.node_id()},
                    {"result", input.at("lhs").get<double>() + input.at("rhs").get<double>()},
                    {"artifact_bytes", size},
                    {"artifact_digest",
                     digest}}.dump();
            }
            return Result<nlohmann::ordered_json>::Ok(
                {{"result", input.at("lhs").get<double>() + input.at("rhs").get<double>()},
                 {"artifact_bytes", size},
                 {"artifact_digest", digest}});
        },
        argc, argv);
}
