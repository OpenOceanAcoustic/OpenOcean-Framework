#pragma once
/// @file cli.hpp
/// @brief Product CLI entrypoint helpers.

#include <iosfwd>

namespace openocean {
namespace cli {

struct CliStreams {
    std::ostream* out = nullptr;
    std::ostream* err = nullptr;
};

[[nodiscard]] int run(int argc, const char* const* argv, CliStreams streams = {});

}  // namespace cli
}  // namespace openocean
