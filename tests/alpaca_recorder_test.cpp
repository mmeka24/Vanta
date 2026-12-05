#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "vanta/alpaca/recorder.hpp"

using namespace std::chrono_literals;
using nlohmann::json;

namespace {

// A scripted stand-in for Alpaca. On each connection it accepts the login,
// confirms the subscription and sends one AAPL quote. The first connection
// then drops; the second asks the recorder to stop.
struct FakeAlpaca {
    std::atomic<bool> stop_requested{false};
    int connections = 0;
    std::vector<std::string> sent;  // everything the recorder sent us
};

class FakeSocket final : public vanta::IWebSocket {
  public:
    explicit FakeSocket(FakeAlpaca& alpaca) : alpaca_(alpaca) {}

    void setHandler(Handler handler) override {
        handler_ = std::move(handler);
    }

    void start(std::string_view) override {
        handler_({vanta::WebSocketEvent::Type::kOpen, ""});
    }

    bool sendText(std::string_view text) override {
        alpaca_.sent.emplace_back(text);
        const json request = json::parse(text);

        if (request["action"] == "auth") {
            reply(R"([{"T":"success","msg":"authenticated"}])");
        } else if (request["action"] == "subscribe") {
            reply(R"([{"T":"subscription","quotes":["AAPL"],"trades":["AAPL"]}])");
            reply(R"([{"T":"q","S":"AAPL","bp":190.25,"ap":190.27}])");
            if (alpaca_.connections == 1) {
                handler_({vanta::WebSocketEvent::Type::kClosed, "test disconnect"});
            } else {
                alpaca_.stop_requested = true;
            }
        }
        return true;
    }

    void stop() override {}

  private:
    void reply(const std::string& text) {
        handler_({vanta::WebSocketEvent::Type::kMessage, text});
    }

    FakeAlpaca& alpaca_;
    Handler handler_;
};

std::vector<json> readLines(const std::filesystem::path& path) {
    std::vector<json> lines;
    std::ifstream file(path);
    for (std::string line; std::getline(file, line);) {
        lines.push_back(json::parse(line));
    }
    return lines;
}

json payloadOf(const json& line) {
    return json::parse(line["payload"].get<std::string>());
}

const vanta::AlpacaConfig kConfig{"wss://example.test", "test-key", "test-secret", "test", "AAPL"};

}  // namespace

TEST_CASE("backoff doubles up to the maximum and can be reset", "[alpaca][backoff]") {
    vanta::ReconnectBackoff backoff(10ms, 40ms);
    CHECK(backoff.next() == 10ms);
    CHECK(backoff.next() == 20ms);
    CHECK(backoff.next() == 40ms);
    CHECK(backoff.next() == 40ms);

    backoff.reset();
    CHECK(backoff.next() == 10ms);
}

TEST_CASE("invalid backoff settings are rejected", "[alpaca][backoff]") {
    CHECK_THROWS_AS(vanta::ReconnectBackoff(0ms, 10ms), std::invalid_argument);
    CHECK_THROWS_AS(vanta::ReconnectBackoff(20ms, 10ms), std::invalid_argument);
}

TEST_CASE("an unopenable output file is reported before connecting", "[alpaca][recorder]") {
    const auto path = std::filesystem::temp_directory_path() / "vanta-no-such-dir" / "raw.ndjson";
    vanta::AlpacaRecorder recorder(kConfig, path, [] { return nullptr; });
    CHECK_FALSE(recorder.isReady());
}

TEST_CASE("recorder logs in, records quotes, and marks a reconnect gap", "[alpaca][recorder]") {
    const auto path = std::filesystem::temp_directory_path() / "vanta_test_recorder.ndjson";
    std::filesystem::remove(path);

    FakeAlpaca alpaca;
    auto factory = [&alpaca]() -> std::unique_ptr<vanta::IWebSocket> {
        ++alpaca.connections;
        return std::make_unique<FakeSocket>(alpaca);
    };
    const vanta::RecorderOptions fast{/*queue_capacity=*/2, /*initial_reconnect_delay=*/1ms,
                                      /*maximum_reconnect_delay=*/2ms};

    vanta::AlpacaRecorder recorder(kConfig, path, factory, fast);
    REQUIRE(recorder.isReady());
    CHECK(recorder.run(alpaca.stop_requested));

    // Two connections, each sending auth then subscribe.
    CHECK(alpaca.connections == 2);
    REQUIRE(alpaca.sent.size() == 4);
    CHECK(json::parse(alpaca.sent[0])["action"] == "auth");
    CHECK(json::parse(alpaca.sent[1])["action"] == "subscribe");

    // quote, gap marker, reconnect marker, quote
    const auto lines = readLines(path);
    REQUIRE(lines.size() == 4);
    CHECK(payloadOf(lines[0])[0]["T"] == "q");
    CHECK(payloadOf(lines[1])["status"] == "gap");
    CHECK(payloadOf(lines[2])["status"] == "reconnecting");
    CHECK(payloadOf(lines[3])[0]["T"] == "q");

    for (std::size_t i = 0; i < lines.size(); ++i) {
        CHECK(lines[i]["seq"] == i + 1);
        CHECK(lines[i].dump().find("test-secret") == std::string::npos);
    }

    std::filesystem::remove(path);
}
