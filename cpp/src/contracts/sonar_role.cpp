#include "openocean/contracts/sonar_role.hpp"

namespace openocean::contracts {

std::string_view to_string(SonarRole role) noexcept {
    switch (role) {
        case SonarRole::kSource: return "Source";
        case SonarRole::kEnvironment: return "Environment";
        case SonarRole::kPropagation: return "Propagation";
        case SonarRole::kNoise: return "Noise";
        case SonarRole::kReverberation: return "Reverberation";
        case SonarRole::kReceiver: return "Receiver";
        case SonarRole::kSignalSynthesis: return "SignalSynthesis";
        case SonarRole::kProcessing: return "Processing";
        case SonarRole::kResult: return "Result";
        case SonarRole::kAdapter: return "Adapter";
        case SonarRole::kCustom: return "Custom";
        case SonarRole::kUnknown: return "Unknown";
    }
    return "Unknown";
}

SonarRole sonar_role_from_string(std::string_view text) noexcept {
    if (text == "Source") return SonarRole::kSource;
    if (text == "Environment") return SonarRole::kEnvironment;
    if (text == "Propagation") return SonarRole::kPropagation;
    if (text == "Noise") return SonarRole::kNoise;
    if (text == "Reverberation") return SonarRole::kReverberation;
    if (text == "Receiver") return SonarRole::kReceiver;
    if (text == "SignalSynthesis" || text == "Synthesis") return SonarRole::kSignalSynthesis;
    if (text == "Processing") return SonarRole::kProcessing;
    if (text == "Result") return SonarRole::kResult;
    if (text == "Adapter") return SonarRole::kAdapter;
    if (text == "Custom") return SonarRole::kCustom;
    return SonarRole::kUnknown;
}

}  // namespace openocean::contracts
