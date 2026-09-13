#include "descendant_process.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <thread>

namespace {

int success(const char* input_path, const char* output_path) {
    std::ifstream input(input_path, std::ios::binary);
    if (!input) {
        std::cerr << "missing input";
        return 31;
    }
    std::string payload((std::istreambuf_iterator<char>(input)),
                        std::istreambuf_iterator<char>());
    std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
    if (!output) {
        std::cerr << "cannot open output";
        return 32;
    }
    output << "{\"ok\":true,\"echo\":" << payload << "}";
    std::cout << "mock command completed";
    return 0;
}

int stderr_success(const char* input_path, const char* output_path) {
    std::cerr << "non fatal warning";
    return success(input_path, output_path);
}

int fail() {
    std::cerr << "mock command failed";
    return 7;
}

int missing_output() {
    std::cout << "mock command skipped output";
    return 0;
}

int malformed_output(const char*, const char* output_path) {
    std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
    if (!output) {
        std::cerr << "cannot open output";
        return 32;
    }
    output << "{not-json";
    std::cout << "mock command wrote malformed output";
    return 0;
}

int large_streams(const char*, const char* output_path) {
    std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
    if (!output) {
        std::cerr << "cannot open output";
        return 32;
    }
    std::cout << std::string(4096, 'o');
    std::cerr << std::string(4096, 'e');
    output << "{\"ok\":true}";
    return 0;
}

int plain_output(const char*, const char* output_path) {
    std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
    if (!output) {
        std::cerr << "cannot open output";
        return 32;
    }
    output << "plain text output";
    return 0;
}

int large_output(const char*, const char* output_path) {
    std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
    if (!output) {
        std::cerr << "cannot open output";
        return 32;
    }
    output << std::string(4096, 'x');
    return 0;
}

int argv_json(int argc, char** argv) {
    if (argc < 4) {
        std::cerr << "argv-json requires output path";
        return 34;
    }
    const std::string output_path = argv[argc - 1];
    std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
    if (!output) {
        std::cerr << "cannot open output";
        return 32;
    }
    output << "{\"argc\":" << argc << ",\"args\":[";
    for (int i = 0; i < argc; ++i) {
        if (i != 0) output << ',';
        output << '"';
        for (const char* p = argv[i]; *p != '\0'; ++p) {
            if (*p == '"' || *p == '\\') output << '\\';
            output << *p;
        }
        output << '"';
    }
    output << "]}";
    return 0;
}

int artifact_output(const char*, const char* output_path) {
    std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
    if (!output) {
        std::cerr << "cannot open artifact output";
        return 32;
    }
    output << "OPENOCEAN-COMMAND-ARTIFACT";
    std::cout << "mock command wrote artifact";
    return 0;
}

int empty_artifact(const char*, const char* output_path) {
    std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
    if (!output) {
        std::cerr << "cannot open artifact output";
        return 32;
    }
    std::cout << "mock command wrote empty artifact";
    return 0;
}

int sleep_for_ms(const char* millis_text) {
    const auto millis = std::stoi(millis_text);
    std::this_thread::sleep_for(std::chrono::milliseconds(millis));
    return 0;
}

int stdin_stdout_json() {
    std::string payload((std::istreambuf_iterator<char>(std::cin)),
                        std::istreambuf_iterator<char>());
    std::cout << "{\"ok\":true,\"echo\":" << payload << "}";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "missing mode";
        return 2;
    }
    const std::string mode = argv[1];
    if (mode == "--tree-descendant" && argc == 3) return write_delayed_descendant_marker(argv[2]);
    if ((mode == "tree-timeout" || mode == "tree-exit") && argc == 3) {
        if (!spawn_test_descendant(argv[0], argv[2])) return 71;
        if (mode == "tree-timeout") std::this_thread::sleep_for(std::chrono::seconds(15));
        return 0;
    }
    if (mode == "success" && argc == 4) return success(argv[2], argv[3]);
    if (mode == "stderr-success" && argc == 4) return stderr_success(argv[2], argv[3]);
    if (mode == "fail") return fail();
    if (mode == "missing-output") return missing_output();
    if (mode == "malformed-output" && argc == 4) return malformed_output(argv[2], argv[3]);
    if (mode == "large-streams" && argc == 4) return large_streams(argv[2], argv[3]);
    if (mode == "plain-output" && argc == 4) return plain_output(argv[2], argv[3]);
    if (mode == "large-output" && argc == 4) return large_output(argv[2], argv[3]);
    if (mode == "argv-json" && argc >= 4) return argv_json(argc, argv);
    if (mode == "artifact" && argc == 4) return artifact_output(argv[2], argv[3]);
    if (mode == "empty-artifact" && argc == 4) return empty_artifact(argv[2], argv[3]);
    if (mode == "sleep" && argc == 3) return sleep_for_ms(argv[2]);
    if (mode == "stdin-stdout-json") return stdin_stdout_json();
    std::cerr << "bad mode";
    return 3;
}
