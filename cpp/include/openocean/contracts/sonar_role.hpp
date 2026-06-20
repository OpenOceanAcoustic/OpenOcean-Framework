#pragma once

#include <string_view>

namespace openocean::contracts {

enum class SonarRole {
    kUnknown = 0,
    kSource,
    kEnvironment,
    kPropagation,
    kNoise,
    kReverberation,
    kReceiver,
    kSignalSynthesis,
    kProcessing,
    kResult,
    kAdapter,
    kCustom,
};

[[nodiscard]] std::string_view to_string(SonarRole role) noexcept;
[[nodiscard]] SonarRole sonar_role_from_string(std::string_view text) noexcept;

}  // namespace openocean::contracts
