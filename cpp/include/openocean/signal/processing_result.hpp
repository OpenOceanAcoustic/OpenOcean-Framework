#pragma once
/// @file processing_result.hpp
/// @brief ProcessingResult + ResultArtifact — 信号处理输出（M01 数据契约重整）。
///
/// 审计要求：处理层输出独立于 SignalFrame，支持多种制品类型。

#include "openocean/core/tensor/tensor.hpp"
#include "openocean/core/parameter/parameter_set.hpp"
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace openocean { namespace signal {

/// @brief 输出制品类型。
enum class ArtifactType : std::uint8_t { kFile = 0, kVisualization = 1, kReport = 2, kStreamData = 3, kCustom = 99 };

/// @brief 结果制品（文件/可视化/报告/流数据）。
struct ResultArtifact {
    ArtifactType type = ArtifactType::kFile;
    std::string uri;              ///< 制品路径或 URL
    std::string mime_type;        ///< MIME 类型
    std::vector<std::uint8_t> binary_data; ///< 内联二进制数据（小制品）
    core::ParameterSet metadata;

    [[nodiscard]] bool is_file() const noexcept { return type == ArtifactType::kFile; }
    bool operator==(const ResultArtifact& r) const noexcept;
    bool operator!=(const ResultArtifact& r) const noexcept { return !(*this == r); }
    std::string to_json() const;
    static ResultArtifact from_json(std::string_view json) noexcept;
};

/// @brief 处理块通用输出结果。
struct ProcessingResult {
    bool success = true;
    std::string error_message;
    core::Tensor output_data;             ///< 主要输出数据
    std::vector<ResultArtifact> artifacts; ///< 附加制品
    core::ParameterSet metadata;

    [[nodiscard]] bool ok() const noexcept { return success; }
    [[nodiscard]] static ProcessingResult error(std::string msg) noexcept { ProcessingResult r; r.success=false; r.error_message=std::move(msg); return r; }

    bool operator==(const ProcessingResult& r) const noexcept;
    bool operator!=(const ProcessingResult& r) const noexcept { return !(*this == r); }
    std::string to_json() const;
    static ProcessingResult from_json(std::string_view json) noexcept;
};

}} // namespace
