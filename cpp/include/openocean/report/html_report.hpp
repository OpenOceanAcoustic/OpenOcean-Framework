#pragma once
/// @file html_report.hpp
/// @brief Offline HTML renderer for RunSnapshot reports.

#include "openocean/provenance/run_snapshot.hpp"

#include <string>
#include <string_view>

namespace openocean {
namespace report {

[[nodiscard]] std::string escape_html(std::string_view text);

class HtmlReportBuilder {
public:
    [[nodiscard]] static std::string render(const provenance::RunSnapshot& snapshot);
};

}  // namespace report
}  // namespace openocean
