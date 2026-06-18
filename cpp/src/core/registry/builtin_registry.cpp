/// @file builtin_registry.cpp — BuiltinRegistry 单例实现（M01，constexpr 零锁）。
#include "openocean/core/registry/builtin_registry.hpp"
namespace openocean { namespace core {

const BuiltinRegistry& BuiltinRegistry::domain_roles() noexcept {
    static constexpr BuiltinRegistry reg(kBuiltinDomainRoles); return reg;
}
const BuiltinRegistry& BuiltinRegistry::capabilities() noexcept {
    static constexpr BuiltinRegistry reg(kBuiltinCapabilities); return reg;
}
const BuiltinRegistry& BuiltinRegistry::signal_domains() noexcept {
    static constexpr BuiltinRegistry reg(kBuiltinSignalDomains); return reg;
}
}} // namespace
