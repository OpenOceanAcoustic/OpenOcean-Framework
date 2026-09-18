#include "runtime_presentation.hpp"

#include <cmath>
#include <system_error>

#include "openocean/contracts/domain_contract.hpp"
#include "openocean/hashing/sha256.hpp"
#include "openocean/resource/atomic_file_writer.hpp"

namespace openocean::runtime::detail {
Result<std::optional<std::string>> persist_scalar_grid_preview(
    const RunContext::DataPayload& payload, const std::filesystem::path& snapshot_path) {
    using ResultType = Result<std::optional<std::string>>;
    constexpr std::size_t max_bytes = 8U * 1024U * 1024U;
    constexpr std::size_t max_cells = 262144U;
    if (payload.empty() || payload.size() > max_bytes) return ResultType::Ok(std::nullopt);
    // Outputs may be arbitrary binary data. A failed bounded parse makes an output
    // ineligible for JSON presentation; it must never be reparsed permissively.
    const auto decoded = contracts::parse_contract_json(
        std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size()));
    if (!decoded.ok()) return ResultType::Ok(std::nullopt);
    const auto& parsed = decoded.value();
    if (!parsed.is_object() || !parsed.contains("format") ||
        parsed.at("format") != "openocean.scalar-grid.v1")
        return ResultType::Ok(std::nullopt);
    const auto invalid = [] {
        return ResultType::Error(Status::Error(
            ErrorCode::kSchemaViolation,
            "declared scalar-grid preview has invalid or unbounded dimensions",
            "runtime.presentation", {}, {}, "openocean.scalar-grid.v1",
            "Provide finite axes, values and matching validity mask within 262144 cells."));
    };
    if (parsed.contains("title") && !parsed.at("title").is_string()) return invalid();
    for (const auto* name : {"x", "y"}) {
        if (!parsed.contains(name) || !parsed.at(name).is_object()) return invalid();
        const auto& axis = parsed.at(name);
        if (!axis.contains("values") || !axis.at("values").is_array() ||
            axis.at("values").empty() || !axis.contains("label") || !axis.at("label").is_string() ||
            !axis.contains("unit") || !axis.at("unit").is_string())
            return invalid();
        const auto& coordinates = axis.at("values");
        int direction = 0;
        for (std::size_t i = 0; i < coordinates.size(); ++i) {
            if (!coordinates[i].is_number() || !std::isfinite(coordinates[i].get<double>()))
                return invalid();
            if (i == 0) continue;
            const double delta = coordinates[i].get<double>() - coordinates[i - 1].get<double>();
            if (!std::isfinite(delta) || delta == 0) return invalid();
            const int sign = delta > 0 ? 1 : -1;
            if (direction != 0 && direction != sign) return invalid();
            direction = sign;
        }
        if (coordinates.size() > 1) {
            const double first =
                coordinates.front().get<double>() -
                (coordinates[1].get<double>() - coordinates.front().get<double>()) / 2;
            const double last = coordinates.back().get<double>() +
                                (coordinates.back().get<double>() -
                                 coordinates[coordinates.size() - 2].get<double>()) /
                                    2;
            if (!std::isfinite(first) || !std::isfinite(last) || !std::isfinite(last - first))
                return invalid();
        }
    }
    const auto nx = parsed.at("x").at("values").size();
    const auto ny = parsed.at("y").at("values").size();
    if (nx > max_cells || ny > max_cells / nx || !parsed.contains("values") ||
        !parsed.at("values").is_array() || parsed.at("values").size() != nx * ny ||
        !parsed.contains("valid") || !parsed.at("valid").is_array() ||
        parsed.at("valid").size() != nx * ny || !parsed.contains("value") ||
        !parsed.at("value").is_object())
        return invalid();
    for (const auto* name : {"label", "unit", "reference"})
        if (!parsed.at("value").contains(name) || !parsed.at("value").at(name).is_string())
            return invalid();
    for (std::size_t i = 0; i < nx * ny; ++i)
        if (!parsed.at("values")[i].is_number() ||
            !std::isfinite(parsed.at("values")[i].get<double>()) ||
            !parsed.at("valid")[i].is_boolean())
            return invalid();
    const std::string bytes(payload.begin(), payload.end());
    const auto digest = hashing::sha256(bytes).substr(7);
    const auto directory =
        snapshot_path.parent_path() / (snapshot_path.filename().string() + ".previews");
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec)
        return ResultType::Error(Status::Error(ErrorCode::kIoError,
                                               "failed to create snapshot preview directory",
                                               "runtime.presentation"));
    resource::AtomicFileWriter writer(directory / (digest + ".json"));
    auto status = writer.open();
    if (status.ok()) status = writer.write(bytes.data(), bytes.size());
    if (status.ok()) status = writer.commit();
    if (!status.ok()) return ResultType::Error(status);
    return ResultType::Ok("openocean-preview://sha256/" + digest);
}
}  // namespace openocean::runtime::detail
