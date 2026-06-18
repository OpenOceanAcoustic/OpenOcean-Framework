/// @file test_processing_result.cpp — ProcessingResult contract tests.
#include "openocean/signal/processing_result.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace openocean::signal;

TEST_CASE("ResultArtifact: JSON round-trip", "[signal][processing]") {
    ResultArtifact artifact;
    artifact.type = ArtifactType::kVisualization;
    artifact.uri = "file://beam.png";
    artifact.mime_type = "image/png";
    artifact.binary_data = {1, 2, 3, 4};

    auto parsed = ResultArtifact::from_json(artifact.to_json());
    REQUIRE(parsed == artifact);
    REQUIRE_FALSE(parsed.is_file());
}

TEST_CASE("ProcessingResult: JSON round-trip success with artifacts", "[signal][processing]") {
    ProcessingResult result;
    result.success = true;
    result.artifacts.push_back({ArtifactType::kReport, "report.md", "text/markdown", {9, 8, 7}, {}});

    auto parsed = ProcessingResult::from_json(result.to_json());
    REQUIRE(parsed == result);
    REQUIRE(parsed.ok());
}

TEST_CASE("ProcessingResult: error factory and JSON round-trip", "[signal][processing]") {
    auto result = ProcessingResult::error("beamforming failed");
    auto parsed = ProcessingResult::from_json(result.to_json());
    REQUIRE(parsed == result);
    REQUIRE_FALSE(parsed.ok());
}

TEST_CASE("ProcessingResult: invalid JSON returns default success", "[signal][processing]") {
    REQUIRE(ProcessingResult::from_json("not json") == ProcessingResult{});
}
