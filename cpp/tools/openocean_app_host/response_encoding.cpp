#include "response_encoding.hpp"

#include <ostream>
#include <stdexcept>
#include <streambuf>
#include <utility>
namespace openocean::app_host {
namespace {
class ResponseBuffer final : public std::streambuf {
public:
    explicit ResponseBuffer(std::size_t maximum) : maximum_(maximum) {}
    std::string take() { return std::move(bytes_); }

protected:
    std::streamsize xsputn(const char* data, std::streamsize count) override {
        if (count < 0 || static_cast<std::size_t>(count) > maximum_ - bytes_.size())
            throw std::length_error(
                "Response exceeds its transport byte budget; use paging or Artifact retrieval");
        bytes_.append(data, static_cast<std::size_t>(count));
        return count;
    }
    int_type overflow(int_type value) override {
        if (traits_type::eq_int_type(value, traits_type::eof())) return traits_type::not_eof(value);
        const char byte = traits_type::to_char_type(value);
        xsputn(&byte, 1);
        return value;
    }

private:
    std::size_t maximum_;
    std::string bytes_;
};
}  // namespace
std::string encode_response(const nlohmann::ordered_json& value, std::size_t max_bytes) {
    ResponseBuffer buffer(max_bytes);
    std::ostream stream(&buffer);
    stream.exceptions(std::ios::badbit | std::ios::failbit);
    stream << value;
    return buffer.take();
}
}  // namespace openocean::app_host
