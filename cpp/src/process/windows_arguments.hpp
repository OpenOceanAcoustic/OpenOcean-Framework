#pragma once
#include <string>
#include <string_view>
namespace openocean::process::detail {
// Microsoft CRT escaping: only quotes and trailing backslashes are doubled.
[[nodiscard]] inline std::string quote_windows_arg(std::string_view arg) {
    if (arg.empty()) return "\"\"";
    const bool needs_quotes = arg.find_first_of(" \t\n\v\"") != std::string_view::npos;
    if (!needs_quotes) return std::string(arg);

    std::string result = "\"";
    std::size_t backslashes = 0;
    for (const char ch : arg) {
        if (ch == '\\') {
            ++backslashes;
        } else if (ch == '"') {
            result.append(backslashes * 2U + 1U, '\\');
            result.push_back(ch);
            backslashes = 0;
        } else {
            result.append(backslashes, '\\');
            backslashes = 0;
            result.push_back(ch);
        }
    }
    result.append(backslashes * 2U, '\\');
    result.push_back('"');
    return result;
}

}  // namespace openocean::process::detail
