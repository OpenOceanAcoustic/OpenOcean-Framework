#pragma once
/// @file builtin_registry.hpp
/// @brief BuiltinRegistry — 编译期只读注册表（M01 Registry 三层架构 Layer 1）。
///
/// 审计修复（2026-06-18）：
///   - P0: constexpr 内建表 + constinit，编译期初始化，零运行时锁。
///   - P1: to_string 返回 string_view 指向 constexpr 数据（生命周期 = 进程）。
///   - P1: 条目有序（constexpr 数组顺序），all() 返回 span，顺序稳定。
///
/// 设计模式：Immutable Registry（不可变注册表）

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace openocean {
namespace core {

// =============================================================================
// 统一枚举定义
// =============================================================================

/// @brief 领域角色（对应 kBuiltinDomainRoles）。
enum class DomainRole : std::uint8_t {
    kSource=0, kEnvironment=1, kPropagation=2, kNoise=3, kReverberation=4,
    kReceiver=5, kSynthesis=6, kProcessing=7, kDetection=8, kInversion=9,
    kVisualization=10, kDataSource=11, kDataSink=12, kControl=13, kCustom=99
};

/// @brief 能力位掩码（对应 kBuiltinCapabilities）。统一替代 PropagationCapability。
enum class Capability : std::uint32_t {
    kNone=0, kArrivals=1<<0, kImpulseResponse=1<<1, kCoherentPressure=1<<2,
    kIncoherentPressure=1<<3, kParticleVelocity=1<<4, kTransferFunction=1<<5,
    kTransmissionLoss=1<<6, kNoiseField=1<<7, kReverberationField=1<<8,
    kArrayTimeSeries=1<<9, kDOAEstimate=1<<10, kMatchedFieldResult=1<<11,
    kPressureField=kCoherentPressure,
};

[[nodiscard]] constexpr Capability operator|(Capability lhs, Capability rhs) noexcept {
    return static_cast<Capability>(
        static_cast<std::uint32_t>(lhs) | static_cast<std::uint32_t>(rhs));
}

[[nodiscard]] constexpr Capability operator&(Capability lhs, Capability rhs) noexcept {
    return static_cast<Capability>(
        static_cast<std::uint32_t>(lhs) & static_cast<std::uint32_t>(rhs));
}

constexpr Capability& operator|=(Capability& lhs, Capability rhs) noexcept {
    lhs = lhs | rhs;
    return lhs;
}

[[nodiscard]] constexpr bool has_capability(Capability caps, Capability flag) noexcept {
    return (static_cast<std::uint32_t>(caps) & static_cast<std::uint32_t>(flag)) != 0U;
}

/// @brief 信号域（对应 kBuiltinSignalDomains）。
enum class SignalDomain : std::uint8_t {
    kTimeDomain=0, kFrequencyDomain=1, kComplexEnvelope=2, kBeamDomain=3, kFeatureStream=4
};

/// @brief 注册表条目（编译期常量）。
struct RegistryEntry {
    std::string_view name;         ///< 唯一标识符（如 "Source", "arrivals"）
    std::uint32_t    id;           ///< 数值 ID（DomainRole/Capability/SignalDomain 枚举值）
    std::string_view display_name; ///< 显示名称（中文，如 "声源/目标"）
    std::string_view category;     ///< 分类（如 "DomainRole", "Propagation"）
};

// =============================================================================
// 内建条目表（constexpr，编译期常量）
// =============================================================================

/// @brief 14 种声纳方程领域角色。
constexpr RegistryEntry kBuiltinDomainRoles[] = {
    {"Source",        0,  "声源/目标",    "DomainRole"},
    {"Environment",   1,  "环境场",       "DomainRole"},
    {"Propagation",   2,  "声传播",       "DomainRole"},
    {"Noise",         3,  "环境噪声",     "DomainRole"},
    {"Reverberation", 4,  "混响",         "DomainRole"},
    {"Receiver",      5,  "接收平台/阵列", "DomainRole"},
    {"Synthesis",     6,  "信号合成",     "DomainRole"},
    {"Processing",    7,  "信号处理",     "DomainRole"},
    {"Detection",     8,  "检测/DT",      "DomainRole"},
    {"Inversion",     9,  "反演",         "DomainRole"},
    {"Visualization", 10, "可视化",       "DomainRole"},
    {"DataSource",    11, "数据源",       "DomainRole"},
    {"DataSink",      12, "数据汇",       "DomainRole"},
    {"Control",       13, "控制流",       "DomainRole"},
};

/// @brief 12 种传播/处理能力。
constexpr RegistryEntry kBuiltinCapabilities[] = {
    {"arrivals",             0,  "到达结构",         "Propagation"},
    {"impulse_response",     1,  "冲激响应",         "Propagation"},
    {"coherent_pressure",    2,  "相干声压场",       "Propagation"},
    {"incoherent_pressure",  3,  "非相干声压场",     "Propagation"},
    {"particle_velocity",    4,  "质点振速场",       "Propagation"},
    {"transfer_function",    5,  "传递函数",         "Propagation"},
    {"transmission_loss",    6,  "传播损失场",       "Propagation"},
    {"noise_field",          7,  "噪声场",           "Noise"},
    {"reverberation_field",  8,  "混响场",           "Reverberation"},
    {"array_timeseries",     9,  "阵列时间序列",     "Receiver"},
    {"doa_estimate",         10, "波达方向估计",     "Processing"},
    {"matched_field_result", 11, "匹配场定位结果",   "Processing"},
};

/// @brief 5 种信号域。
constexpr RegistryEntry kBuiltinSignalDomains[] = {
    {"TimeDomain",      0, "时域实信号",   "SignalDomain"},
    {"FrequencyDomain", 1, "频域复信号",   "SignalDomain"},
    {"ComplexEnvelope", 2, "复包络/基带",  "SignalDomain"},
    {"BeamDomain",      3, "波束域",       "SignalDomain"},
    {"FeatureStream",   4, "特征流",       "SignalDomain"},
};

// =============================================================================
// BuiltinRegistry — constexpr 编译期只读查找
// =============================================================================

/// @brief 不可变注册表（零运行时锁，零堆分配）。
///
/// 使用方式：
/// @code
///   constexpr auto& reg = BuiltinRegistry::domain_roles();
///   auto* entry = reg.find("Source");
///   REQUIRE(entry && entry->display_name == "声源/目标");
/// @endcode
class BuiltinRegistry {
public:
    /// @brief 从 constexpr 数组构造（编译期初始化）。
    template <std::size_t N>
    constexpr explicit BuiltinRegistry(const RegistryEntry (&entries)[N]) noexcept
        : entries_(entries), size_(N) {}

    // ---- 预置单例（constexpr，进程生命周期） ----
    [[nodiscard]] static const BuiltinRegistry& domain_roles() noexcept;
    [[nodiscard]] static const BuiltinRegistry& capabilities() noexcept;
    [[nodiscard]] static const BuiltinRegistry& signal_domains() noexcept;

    // ---- 查询（O(n) 线性，n≤14，无锁） ----
    /// @brief 按名称查找。未找到返回 nullptr。
    [[nodiscard]] const RegistryEntry* find(std::string_view name) const noexcept {
        for (std::size_t i = 0; i < size_; ++i)
            if (entries_[i].name == name) return &entries_[i];
        return nullptr;
    }
    /// @brief 按 ID 查找。
    [[nodiscard]] const RegistryEntry* find(std::uint32_t id) const noexcept {
        for (std::size_t i = 0; i < size_; ++i)
            if (entries_[i].id == id) return &entries_[i];
        return nullptr;
    }
    /// @brief 返回所有条目（编译期顺序，稳定有序）。
    [[nodiscard]] std::span<const RegistryEntry> all() const noexcept {
        return std::span<const RegistryEntry>(entries_, size_);
    }
    [[nodiscard]] constexpr std::size_t size() const noexcept { return size_; }

private:
    const RegistryEntry* entries_;
    std::size_t size_;
};

}  // namespace core
}  // namespace openocean
