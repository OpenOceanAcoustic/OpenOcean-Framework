/// @file test_diagnostic_sink.cpp
/// @brief DiagnosticSink + Diagnostic + Severity 完整测试。

#include <catch2/catch_test_macros.hpp>
#include <thread>
#include <vector>

#include "openocean/diagnostics/diagnostic_sink.hpp"
#include "openocean/diagnostics/severity.hpp"

using namespace openocean::diagnostics;

TEST_CASE("Severity: 字符串转换", "[diagnostics]") {
    REQUIRE(to_string(Severity::kDebug) == "debug");
    REQUIRE(to_string(Severity::kInfo) == "info");
    REQUIRE(to_string(Severity::kWarning) == "warning");
    REQUIRE(to_string(Severity::kError) == "error");
    REQUIRE(to_string(Severity::kFatal) == "fatal");
}

TEST_CASE("Diagnostic: error 工厂方法", "[diagnostics]") {
    auto d = Diagnostic::error("OO-TYPE-001", "type mismatch");
    REQUIRE(d.severity == Severity::kError);
    REQUIRE(d.code == "OO-TYPE-001");
    REQUIRE(d.message == "type mismatch");
}

TEST_CASE("Diagnostic: warning 工厂方法", "[diagnostics]") {
    auto d = Diagnostic::warning("OO-DEP-001", "deprecated API");
    REQUIRE(d.severity == Severity::kWarning);
}

TEST_CASE("Diagnostic: info 工厂方法", "[diagnostics]") {
    auto d = Diagnostic::info("task started");
    REQUIRE(d.severity == Severity::kInfo);
    REQUIRE(d.message == "task started");
}

TEST_CASE("DiagnosticSink: 单条写入和收集", "[diagnostics]") {
    DiagnosticSink sink;
    sink.emit(Diagnostic::error("E001", "error msg"));
    REQUIRE(sink.count() == 1);
    auto all = sink.collect_all();
    REQUIRE(all.size() == 1);
    REQUIRE(all[0].code == "E001");
}

TEST_CASE("DiagnosticSink: 多条写入按顺序收集", "[diagnostics]") {
    DiagnosticSink sink;
    for (int i = 0; i < 10; ++i) {
        sink.emit(Diagnostic::info("msg" + std::to_string(i)));
    }
    auto all = sink.collect_all();
    REQUIRE(all.size() == 10);
}

TEST_CASE("DiagnosticSink: 按 Severity 过滤", "[diagnostics]") {
    DiagnosticSink sink;
    sink.emit(Diagnostic::info("info1"));
    sink.emit(Diagnostic::warning("W001", "warn1"));
    sink.emit(Diagnostic::error("E001", "err1"));
    sink.emit(Diagnostic::error("E002", "err2"));

    auto errors = sink.collect_filtered(Severity::kError);
    REQUIRE(errors.size() == 2);

    auto warns = sink.collect_filtered(Severity::kWarning);
    REQUIRE(warns.size() == 3);  // warnings + errors

    auto all = sink.collect_filtered(Severity::kDebug);
    REQUIRE(all.size() == 4);  // 全部
}

TEST_CASE("DiagnosticSink: 按 NodeId 过滤", "[diagnostics]") {
    DiagnosticSink sink;
    auto d1 = Diagnostic::error("E001", "err on node-A");
    d1.node_id = "node-A";
    auto d2 = Diagnostic::error("E002", "err on node-B");
    d2.node_id = "node-B";
    auto d3 = Diagnostic::error("E003", "err on node-A");
    d3.node_id = "node-A";

    sink.emit(d1);
    sink.emit(d2);
    sink.emit(d3);

    auto node_a = sink.collect_for_node("node-A");
    REQUIRE(node_a.size() == 2);
    auto node_b = sink.collect_for_node("node-B");
    REQUIRE(node_b.size() == 1);
    auto node_c = sink.collect_for_node("node-C");
    REQUIRE(node_c.empty());
}

TEST_CASE("DiagnosticSink: clear 清空", "[diagnostics]") {
    DiagnosticSink sink;
    sink.emit(Diagnostic::error("E001", "err"));
    REQUIRE(sink.count() == 1);
    sink.clear();
    REQUIRE(sink.count() == 0);
}

TEST_CASE("DiagnosticSink: error_count 和 warning_count", "[diagnostics]") {
    DiagnosticSink sink;
    sink.emit(Diagnostic::info("i"));
    sink.emit(Diagnostic::warning("W", "w"));
    sink.emit(Diagnostic::error("E1", "e"));
    sink.emit(Diagnostic::error("E2", "e"));
    sink.emit(Diagnostic::error("E3", "e"));  // 被当作 error 但不是 fatal

    REQUIRE(sink.error_count() >= 3);
    REQUIRE(sink.warning_count() == 1);
}

TEST_CASE("DiagnosticSink: 字段完整性（NodeId/PinId/field_path/suggestion）", "[diagnostics]") {
    DiagnosticSink sink;
    auto d = Diagnostic::error("OO-COMPILER-TYPE-001", "Pin type mismatch");
    d.node_id = "node-compute";
    d.pin_id = "input-ssp";
    d.field_path = "request.settings.profile";
    d.suggestion = "Insert TensorFieldToTransferFunction node";
    sink.emit(d);

    auto all = sink.collect_all();
    REQUIRE(all[0].node_id == "node-compute");
    REQUIRE(all[0].pin_id == "input-ssp");
    REQUIRE(all[0].field_path == "request.settings.profile");
    REQUIRE(all[0].suggestion.find("TransferFunction") != std::string::npos);
}

TEST_CASE("DiagnosticSink: 多线程并发写入", "[diagnostics][thread]") {
    DiagnosticSink sink;
    constexpr int kThreads = 8;
    constexpr int kMsgs = 200;

    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&sink, t] {
            for (int i = 0; i < kMsgs; ++i) {
                sink.emit(Diagnostic::info("t" + std::to_string(t) + "m" + std::to_string(i)));
            }
        });
    }
    for (auto& th : threads) th.join();

    REQUIRE(sink.count() == kThreads * kMsgs);
}

TEST_CASE("Diagnostic preserves native status location and explicit overrides", "[diagnostics]") {
    const auto status =
        openocean::Status::Error(openocean::ErrorCode::kTypeMismatch, "invalid input", "compiler",
                                 "inner-node", "input", "inputs.value", "Bind a compatible value.");
    const auto diagnostic = Diagnostic::from_status(status, "run-1");
    REQUIRE(diagnostic.node_id == "inner-node");
    REQUIRE(diagnostic.pin_id == "input");
    REQUIRE(diagnostic.field_path == "inputs.value");
    REQUIRE(diagnostic.suggestion == "Bind a compatible value.");
    REQUIRE(diagnostic.run_id == "run-1");
    const auto overridden = Diagnostic::from_status(status, "run-2", "outer-node", "public-input");
    REQUIRE(overridden.node_id == "outer-node");
    REQUIRE(overridden.pin_id == "public-input");
    REQUIRE(overridden.field_path == diagnostic.field_path);
}
