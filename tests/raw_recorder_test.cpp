#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "vanta/recording/raw_recorder.hpp"

using nlohmann::json;
using vanta::RawFrame;
using vanta::RawRecorder;

namespace {

std::filesystem::path freshFile(const std::string& name) {
    auto path = std::filesystem::temp_directory_path() / ("vanta_test_" + name + ".ndjson");
    std::filesystem::remove(path);
    return path;
}

std::vector<std::string> readLines(const std::filesystem::path& path) {
    std::vector<std::string> lines;
    std::ifstream file(path);
    for (std::string line; std::getline(file, line);) {
        lines.push_back(line);
    }
    return lines;
}

}  // namespace

TEST_CASE("a frame becomes one JSON line with a fixed field order", "[recorder]") {
    const RawFrame frame{7, 1'700'000'000'123'456'789, R"([{"T":"q","S":"AAPL"}])"};

    CHECK(vanta::toNdjsonLine(frame) ==
          R"({"seq":7,"source":"market_data","arrival_ns":1700000000123456789,)"
          R"("payload":"[{\"T\":\"q\",\"S\":\"AAPL\"}]"})");
}

TEST_CASE("the payload is stored exactly as received", "[recorder]") {
    const auto path = freshFile("payload");
    const std::string tricky = "quote \" backslash \\ newline \n tab \t unicode é";
    {
        RawRecorder recorder(path);
        REQUIRE(recorder.record({1, 100, tricky}));
    }

    const auto lines = readLines(path);
    REQUIRE(lines.size() == 1);  // the newline inside the payload was escaped
    CHECK(json::parse(lines[0])["payload"] == tricky);
}

TEST_CASE("reopening a file appends instead of overwriting", "[recorder]") {
    const auto path = freshFile("append");
    {
        RawRecorder first(path);
        REQUIRE(first.record({1, 100, "first"}));
    }
    {
        RawRecorder second(path);
        REQUIRE(second.record({2, 200, "second"}));
    }

    const auto lines = readLines(path);
    REQUIRE(lines.size() == 2);
    CHECK(json::parse(lines[0])["payload"] == "first");
    CHECK(json::parse(lines[1])["payload"] == "second");
}

TEST_CASE("credentials are detected", "[recorder][credentials]") {
    CHECK(vanta::looksLikeCredentials(R"({"action":"auth","key":"k","secret":"s"})"));
    CHECK(vanta::looksLikeCredentials("APCA-API-KEY-ID: abc"));
    CHECK_FALSE(vanta::looksLikeCredentials(R"([{"T":"q","S":"AAPL","bp":190.25}])"));
}

TEST_CASE("a payload with credentials is replaced by a redaction line", "[recorder][credentials]") {
    const auto path = freshFile("redact");
    {
        RawRecorder recorder(path);
        REQUIRE(recorder.record({5, 100, R"({"action":"auth","secret":"hunter2"})"}));
    }

    const auto lines = readLines(path);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("hunter2") == std::string::npos);

    const json line = json::parse(lines[0]);
    CHECK(line["seq"] == 5);  // the gap is visible by sequence number
    CHECK(line["redacted"] == true);
    CHECK_FALSE(line.contains("payload"));
}

TEST_CASE("a file that cannot be opened is reported, not thrown", "[recorder]") {
    const auto path = std::filesystem::temp_directory_path() / "vanta-no-such-dir" / "raw.ndjson";
    RawRecorder recorder(path);

    CHECK_FALSE(recorder.isOpen());
    CHECK_FALSE(recorder.record({1, 100, "x"}));
}
