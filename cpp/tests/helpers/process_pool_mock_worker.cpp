#include <nlohmann/json.hpp>

#include <chrono>
#include <iostream>
#include <string>
#include <thread>

namespace {

using Json = nlohmann::json;

constexpr const char* kProtocol = "openocean.process_worker.v1";

bool fail_reset = false;
bool fail_health = false;

void write_response(Json response) {
    std::cout << response.dump() << '\n';
    std::cout.flush();
}

Json base_response(const Json& request) {
    return Json{
        {"protocol", kProtocol},
        {"kind", request.value("kind", "")},
        {"request_id", request.value("request_id", "")},
        {"ok", true},
        {"payload", Json::object()},
    };
}

void respond_error(const Json& request, const std::string& message) {
    auto response = base_response(request);
    response["ok"] = false;
    response["error"] = message;
    write_response(std::move(response));
}

void handle_run(const Json& request) {
    const auto payload = request.value("payload", Json::object());
    const auto mode = payload.value("mode", "sum");

    if (mode == "sleep") {
        std::this_thread::sleep_for(
            std::chrono::milliseconds(payload.value("ms", 1000)));
    }
    if (mode == "bad_json") {
        std::cout << "{not-json\n";
        std::cout.flush();
        return;
    }
    if (mode == "mismatch") {
        auto response = base_response(request);
        response["request_id"] = "wrong-request-id";
        write_response(std::move(response));
        return;
    }
    if (mode == "large_output") {
        const auto bytes = payload.value("bytes", std::size_t{8192});
        auto response = base_response(request);
        response["payload"] = Json{
            {"blob", std::string(bytes, 'x')},
        };
        write_response(std::move(response));
        return;
    }
    if (mode == "reset_failure") {
        fail_reset = true;
    }
    if (mode == "health_failure") {
        fail_health = true;
    }

    const auto lhs = payload.value("lhs", 1);
    const auto rhs = payload.value("rhs", 1);
    auto response = base_response(request);
    response["payload"] = Json{
        {"result", lhs + rhs},
        {"mode", mode},
    };
    write_response(std::move(response));
}

void handle_request(const Json& request) {
    const auto kind = request.value("kind", "");
    if (request.value("protocol", "") != kProtocol) {
        respond_error(request, "bad protocol");
        return;
    }
    if (kind == "init") {
        write_response(base_response(request));
        return;
    }
    if (kind == "run") {
        handle_run(request);
        return;
    }
    if (kind == "reset") {
        if (fail_reset) {
            respond_error(request, "reset failed by test mode");
            return;
        }
        write_response(base_response(request));
        return;
    }
    if (kind == "health") {
        if (fail_health) {
            respond_error(request, "health failed by test mode");
            return;
        }
        write_response(base_response(request));
        return;
    }
    if (kind == "shutdown") {
        write_response(base_response(request));
        return;
    }
    respond_error(request, "unknown kind");
}

}  // namespace

int main() {
    std::string line;
    while (std::getline(std::cin, line)) {
        const auto request = Json::parse(line, nullptr, false);
        if (request.is_discarded()) {
            std::cout << "{\"protocol\":\"" << kProtocol
                      << "\",\"kind\":\"parse\",\"request_id\":\"\",\"ok\":false,"
                         "\"error\":\"bad json\"}\n";
            std::cout.flush();
            continue;
        }
        const auto kind = request.value("kind", "");
        handle_request(request);
        if (kind == "shutdown") return 0;
    }
    return 0;
}
