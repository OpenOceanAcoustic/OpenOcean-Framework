#include <catch2/catch_test_macros.hpp>
#include <string>
#include <utility>

#include "openocean/report/html_report.hpp"

using namespace openocean;

TEST_CASE("HtmlReportBuilder: renders RunSnapshot sections and escapes untrusted text",
          "[unit][report][m18][defensive]") {
    provenance::RunSnapshot snapshot;
    snapshot.metadata.run_id = "run-<script>alert(1)</script>";
    snapshot.metadata.graph_id = "graph-A";
    snapshot.metadata.plan_id = "plan-A";
    snapshot.metadata.workflow_name = "M18 smoke";
    snapshot.metadata.outcome = provenance::RunOutcome::kSucceeded;
    snapshot.metadata.started_unix_millis = 10;
    snapshot.metadata.finished_unix_millis = 20;
    snapshot.attributes["mapping"] = "select+scale";
    snapshot.environment.values["PATH"] = "D:/MSYS2/ucrt64/bin";

    provenance::DiagnosticRecord diagnostic;
    diagnostic.severity = diagnostics::Severity::kWarning;
    diagnostic.code = "OO-REPORT-TEST";
    diagnostic.message = "escaped <b>diagnostic</b>";
    diagnostic.node_id = "node<&>";
    diagnostic.pin_id = "pin\"";
    diagnostic.field_path = "payload.sum";
    diagnostic.suggestion = "do not run <script>";
    snapshot.diagnostics.push_back(std::move(diagnostic));

    provenance::NodeExecutionRecord node;
    node.node_id = "adder";
    node.manifest_node_id = "ExampleAdder";
    node.plugin_id = "openocean.example";
    node.schema_id = "example.arithmetic.sum_result.v1";
    node.type_id = "example.arithmetic.SumResult";
    node.completed = true;
    node.cache_key = "adder@cache:abc";
    node.message = "sum=2";
    node.attributes["field_binding"] = "scale";
    snapshot.nodes.push_back(std::move(node));

    snapshot.cache_records.push_back(
        provenance::CacheRecord{"adder", "adder@cache:abc", "miss", "computed", 30});
    snapshot.inputs.push_back(provenance::InputDigest{"input-1", "adder", "in", "sha256:input",
                                                      "application/json",
                                                      "example.arithmetic.sum_request.v1", 32, ""});
    snapshot.outputs.push_back(
        provenance::OutputDigest{"output-1", "adder", "out", "sha256:output", "application/json",
                                 "example.arithmetic.sum_result.v1", 16, "artifacts/out.json"});

    const auto html = report::HtmlReportBuilder{}.render(snapshot);

    REQUIRE(html.find("Run Metadata") != std::string::npos);
    REQUIRE(html.find("Diagnostics") != std::string::npos);
    REQUIRE(html.find("Nodes") != std::string::npos);
    REQUIRE(html.find("Cache") != std::string::npos);
    REQUIRE(html.find("Inputs") != std::string::npos);
    REQUIRE(html.find("Outputs") != std::string::npos);
    REQUIRE(html.find("Environment") != std::string::npos);
    REQUIRE(html.find("run-&lt;script&gt;alert(1)&lt;/script&gt;") != std::string::npos);
    REQUIRE(html.find("escaped &lt;b&gt;diagnostic&lt;/b&gt;") != std::string::npos);
    REQUIRE(html.find("<script>alert(1)</script>") == std::string::npos);
    REQUIRE(html.find("<b>diagnostic</b>") == std::string::npos);
}

TEST_CASE("escape_html: escapes special HTML characters", "[unit][report][m18][defensive]") {
    REQUIRE(report::escape_html("<tag attr=\"a&b\">'x'</tag>") ==
            "&lt;tag attr=&quot;a&amp;b&quot;&gt;&#39;x&#39;&lt;/tag&gt;");
}
