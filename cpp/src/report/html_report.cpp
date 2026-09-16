#include "openocean/report/html_report.hpp"

#include <sstream>
#include <string>

#include "openocean/diagnostics/severity.hpp"

namespace openocean {
namespace report {

namespace {

template <typename T>
void append_cell(std::ostringstream& out, const T& value) {
    std::ostringstream cell;
    cell << value;
    out << "<td>" << escape_html(cell.str()) << "</td>";
}

void append_header_cell(std::ostringstream& out, std::string_view value) {
    out << "<th>" << escape_html(value) << "</th>";
}

void append_metadata_row(std::ostringstream& out, std::string_view key, std::string_view value) {
    out << "<tr>";
    append_header_cell(out, key);
    append_cell(out, value);
    out << "</tr>\n";
}

std::string node_state(const provenance::NodeExecutionRecord& node) {
    if (node.failed) return node.failure_handled ? "failed_recovered" : "failed";
    if (node.cancelled) return "cancelled";
    if (node.skipped_by_cache) return "skipped_by_cache";
    if (node.skipped_by_resume) return "skipped_by_resume";
    if (node.skipped_by_control) return "skipped_by_control";
    if (node.completed) return "completed";
    if (node.started) return "running";
    return "pending";
}

template <typename Range>
std::string join_strings(const Range& values) {
    std::ostringstream out;
    bool first = true;
    for (const auto& value : values) {
        if (!first) out << ", ";
        out << value;
        first = false;
    }
    return out.str();
}

template <typename Map>
std::string join_map(const Map& values) {
    std::ostringstream out;
    bool first = true;
    for (const auto& [key, value] : values) {
        if (!first) out << "; ";
        out << key << "=" << value;
        first = false;
    }
    return out.str();
}

void append_empty_row(std::ostringstream& out, std::string_view message, int columns) {
    out << "<tr><td colspan=\"" << columns << "\" class=\"empty\">" << escape_html(message)
        << "</td></tr>\n";
}

void append_diagnostics(std::ostringstream& out,
                        const std::vector<provenance::DiagnosticRecord>& diagnostics) {
    out << "<section><h2>Diagnostics</h2><table><thead><tr>";
    append_header_cell(out, "Severity");
    append_header_cell(out, "Code");
    append_header_cell(out, "Message");
    append_header_cell(out, "Node");
    append_header_cell(out, "Pin");
    append_header_cell(out, "Field");
    append_header_cell(out, "Suggestion");
    out << "</tr></thead><tbody>\n";
    if (diagnostics.empty()) {
        append_empty_row(out, "No diagnostics recorded.", 7);
    }
    for (const auto& diagnostic : diagnostics) {
        out << "<tr>";
        append_cell(out, std::string(diagnostics::to_string(diagnostic.severity)));
        append_cell(out, diagnostic.code);
        append_cell(out, diagnostic.message);
        append_cell(out, diagnostic.node_id);
        append_cell(out, diagnostic.pin_id);
        append_cell(out, diagnostic.field_path);
        append_cell(out, diagnostic.suggestion);
        out << "</tr>\n";
    }
    out << "</tbody></table></section>\n";
}

void append_nodes(std::ostringstream& out,
                  const std::vector<provenance::NodeExecutionRecord>& nodes) {
    out << "<section><h2>Nodes</h2><table><thead><tr>";
    append_header_cell(out, "Node");
    append_header_cell(out, "Manifest");
    append_header_cell(out, "Plugin");
    append_header_cell(out, "State");
    append_header_cell(out, "Schema");
    append_header_cell(out, "Type");
    append_header_cell(out, "Adapter");
    append_header_cell(out, "Dataset Mapping");
    append_header_cell(out, "Cache Key");
    append_header_cell(out, "Message");
    append_header_cell(out, "Attributes");
    out << "</tr></thead><tbody>\n";
    if (nodes.empty()) {
        append_empty_row(out, "No node execution records.", 11);
    }
    for (const auto& node : nodes) {
        out << "<tr>";
        append_cell(out, node.node_id);
        append_cell(out, node.manifest_node_id);
        append_cell(out, node.plugin_id);
        append_cell(out, node_state(node));
        append_cell(out, node.schema_id);
        append_cell(out, node.type_id);
        append_cell(out, node.adapter_id);
        append_cell(out, node.dataset_mapping_id);
        append_cell(out, node.cache_key);
        append_cell(out, node.message);
        append_cell(out, join_map(node.attributes));
        out << "</tr>\n";
    }
    out << "</tbody></table></section>\n";
}

void append_cache_records(std::ostringstream& out,
                          const std::vector<provenance::CacheRecord>& records) {
    out << "<section><h2>Cache</h2><table><thead><tr>";
    append_header_cell(out, "Node");
    append_header_cell(out, "Outcome");
    append_header_cell(out, "Cache Key");
    append_header_cell(out, "Timestamp");
    append_header_cell(out, "Message");
    out << "</tr></thead><tbody>\n";
    if (records.empty()) {
        append_empty_row(out, "No cache records.", 5);
    }
    for (const auto& record : records) {
        out << "<tr>";
        append_cell(out, record.node_id);
        append_cell(out, record.outcome);
        append_cell(out, record.cache_key);
        append_cell(out, record.timestamp_unix_millis);
        append_cell(out, record.message);
        out << "</tr>\n";
    }
    out << "</tbody></table></section>\n";
}

void append_inputs_outputs(std::ostringstream& out,
                           const std::vector<provenance::InputDigest>& inputs,
                           const std::vector<provenance::OutputDigest>& outputs) {
    out << "<section><h2>Inputs</h2><table><thead><tr>";
    append_header_cell(out, "Id");
    append_header_cell(out, "Node");
    append_header_cell(out, "Pin");
    append_header_cell(out, "Digest");
    append_header_cell(out, "Content Type");
    append_header_cell(out, "Schema");
    append_header_cell(out, "Size");
    append_header_cell(out, "Artifact");
    out << "</tr></thead><tbody>\n";
    if (inputs.empty()) append_empty_row(out, "No input digests.", 8);
    for (const auto& input : inputs) {
        out << "<tr>";
        append_cell(out, input.id);
        append_cell(out, input.node_id);
        append_cell(out, input.pin_id);
        append_cell(out, input.digest);
        append_cell(out, input.content_type);
        append_cell(out, input.schema_id);
        append_cell(out, input.size_bytes);
        append_cell(out, input.artifact_uri);
        out << "</tr>\n";
    }
    out << "</tbody></table></section>\n";

    out << "<section><h2>Outputs</h2><table><thead><tr>";
    append_header_cell(out, "Id");
    append_header_cell(out, "Node");
    append_header_cell(out, "Pin");
    append_header_cell(out, "Digest");
    append_header_cell(out, "Content Type");
    append_header_cell(out, "Schema");
    append_header_cell(out, "Size");
    append_header_cell(out, "Artifact");
    out << "</tr></thead><tbody>\n";
    if (outputs.empty()) append_empty_row(out, "No output digests.", 8);
    for (const auto& output : outputs) {
        out << "<tr>";
        append_cell(out, output.id);
        append_cell(out, output.node_id);
        append_cell(out, output.pin_id);
        append_cell(out, output.digest);
        append_cell(out, output.content_type);
        append_cell(out, output.schema_id);
        append_cell(out, output.size_bytes);
        append_cell(out, output.artifact_uri);
        out << "</tr>\n";
    }
    out << "</tbody></table></section>\n";
}

}  // namespace

std::string escape_html(std::string_view text) {
    std::string escaped;
    escaped.reserve(text.size());
    for (const char ch : text) {
        switch (ch) {
            case '&':
                escaped += "&amp;";
                break;
            case '<':
                escaped += "&lt;";
                break;
            case '>':
                escaped += "&gt;";
                break;
            case '"':
                escaped += "&quot;";
                break;
            case '\'':
                escaped += "&#39;";
                break;
            default:
                escaped.push_back(ch);
                break;
        }
    }
    return escaped;
}

std::string HtmlReportBuilder::render(const provenance::RunSnapshot& snapshot) {
    std::ostringstream out;
    out << "<!doctype html>\n<html lang=\"en\"><head><meta charset=\"utf-8\">\n"
        << "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
        << "<title>OpenOcean RunSnapshot Report</title>\n"
        << "<style>"
        << "body{font-family:system-ui,-apple-system,Segoe "
           "UI,sans-serif;margin:24px;color:#18202a;background:#f7f8fa;}"
        << "h1{font-size:24px;margin:0 0 16px;}h2{font-size:18px;margin:28px 0 10px;}"
        << "section{margin:0 0 22px;}table{border-collapse:collapse;width:100%;background:#fff;}"
        << "th,td{border:1px solid #d9dee7;padding:7px "
           "9px;text-align:left;vertical-align:top;font-size:13px;}"
        << "th{background:#eef2f6;font-weight:650;}.empty{color:#657286;font-style:italic;}";
    out << ".summary{max-width:960px;}.status{font-weight:700;}";
    out << "</style></head><body>\n";

    out << "<h1>OpenOcean RunSnapshot Report</h1>\n";
    out << "<section class=\"summary\"><h2>Run Metadata</h2><table><tbody>\n";
    append_metadata_row(out, "Schema Version", std::to_string(snapshot.metadata.schema_version));
    append_metadata_row(out, "Run Id", snapshot.metadata.run_id);
    append_metadata_row(out, "Graph Id", snapshot.metadata.graph_id);
    append_metadata_row(out, "Plan Id", snapshot.metadata.plan_id);
    append_metadata_row(out, "Workflow", snapshot.metadata.workflow_name);
    append_metadata_row(out, "Outcome",
                        std::string(provenance::to_string(snapshot.metadata.outcome)));
    append_metadata_row(out, "Started Unix Millis",
                        std::to_string(snapshot.metadata.started_unix_millis));
    append_metadata_row(out, "Finished Unix Millis",
                        std::to_string(snapshot.metadata.finished_unix_millis));
    append_metadata_row(out, "Attributes", join_map(snapshot.attributes));
    out << "</tbody></table></section>\n";

    append_diagnostics(out, snapshot.diagnostics);
    append_nodes(out, snapshot.nodes);
    append_cache_records(out, snapshot.cache_records);
    append_inputs_outputs(out, snapshot.inputs, snapshot.outputs);

    out << "<section><h2>Environment</h2><table><thead><tr>";
    append_header_cell(out, "Key");
    append_header_cell(out, "Value");
    out << "</tr></thead><tbody>\n";
    if (snapshot.environment.values.empty()) append_empty_row(out, "No environment values.", 2);
    for (const auto& [key, value] : snapshot.environment.values) {
        out << "<tr>";
        append_cell(out, key);
        append_cell(out, value);
        out << "</tr>\n";
    }
    out << "</tbody></table></section>\n";

    out << "</body></html>\n";
    return out.str();
}

}  // namespace report
}  // namespace openocean
