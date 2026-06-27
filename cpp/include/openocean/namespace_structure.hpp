#pragma once
/// @file namespace_structure.hpp
/// @brief Review map for OpenOcean public namespace ownership.
///
/// This header intentionally declares namespace boundaries only. Include it when
/// reviewing module placement without pulling concrete module dependencies.

namespace openocean {

// Root namespace owns cross-cutting public primitives such as Status, Result,
// and Version. Domain modules live in named child namespaces below.

namespace acoustics {}
namespace cache {}
namespace concurrency {}
namespace core {}
namespace diagnostics {}
namespace hashing {}
namespace logging {}
namespace memory {}
namespace plugin {}
namespace process {}
namespace resource {}
namespace runtime {}
namespace schema {}
namespace signal {}

// Planned contract namespaces for M03-M05. They are declared early so reviews
// can discuss ownership and header placement before implementation lands.
namespace blueprint {}
namespace compiler {}
namespace types {}

}  // namespace openocean
