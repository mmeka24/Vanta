#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "manual_clock.hpp"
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
    std::string quote = R"([{"T":"q","S":"AAPL","bp":190.25,"ap":190.27}])";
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
            reply(alpaca_.quote);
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

const std::string kTimedQuote =
    R"([{"T":"q","S":"AAPL","bp":99.99,"ap":100.01,"t":"2026-12-05T14:30:00.5Z"}])";

// Runs the scripted two-connection session and returns the raw bytes of the file.
// Arrival times come from a stepping clock, so two runs write identical bytes.
std::string recordOnce(const std::filesystem::path& path, vanta::TickQueue* ticks) {
    std::filesystem::remove(path);

    FakeAlpaca alpaca;
    alpaca.quote = kTimedQuote;
    auto factory = [&alpaca]() -> std::unique_ptr<vanta::IWebSocket> {
        ++alpaca.connections;
        return std::make_unique<FakeSocket>(alpaca);
    };
    SteppingClock clock(1000);
    vanta::RecorderOptions options{/*queue_capacity=*/2, /*initial_reconnect_delay=*/1ms,
                                   /*maximum_reconnect_delay=*/2ms, /*clock=*/nullptr};
    options.clock = &clock;

    vanta::AlpacaRecorder recorder(kConfig, path, factory, options);
    if (ticks != nullptr) {
        recorder.setTickQueue(ticks);
    }
    REQUIRE(recorder.isReady());
    CHECK(recorder.run(alpaca.stop_requested));

    std::ifstream file(path, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::filesystem::remove(path);
    return bytes;
}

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
                                      /*maximum_reconnect_delay=*/2ms, /*clock=*/nullptr};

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

TEST_CASE("arrival times come from the injected clock", "[alpaca][recorder][clock]") {
    const auto path = std::filesystem::temp_directory_path() / "vanta_test_clock.ndjson";
    const std::string bytes = recordOnce(path, nullptr);

    // quote, gap, reconnecting, quote: the clock is read once per line, in order.
    std::vector<json> lines;
    std::size_t start = 0;
    while (start < bytes.size()) {
        const std::size_t end = bytes.find('\n', start);
        lines.push_back(json::parse(bytes.substr(start, end - start)));
        start = end + 1;
    }
    REQUIRE(lines.size() == 4);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        CHECK(lines[i]["arrival_ns"] == static_cast<std::int64_t>(i) * 1000);
    }
}

TEST_CASE("attaching the hedger queue does not change the recorded bytes",
          "[alpaca][recorder][ticks]") {
    const auto path = std::filesystem::temp_directory_path() / "vanta_test_identical.ndjson";

    const std::string detached = recordOnce(path, nullptr);

    vanta::TickQueue ticks(16);
    const std::string attached = recordOnce(path, &ticks);
    ticks.close();

    REQUIRE_FALSE(detached.empty());
    CHECK(attached == detached);

    // The hedger's copy has the same payload and the same arrival time as the
    // recording: one quote per connection, read by the clock at 0 and at 3000.
    const auto first = ticks.pop();
    const auto second = ticks.pop();
    REQUIRE(first);
    REQUIRE(second);
    CHECK_FALSE(ticks.pop());
    CHECK(first->payload == kTimedQuote);
    CHECK(second->payload == kTimedQuote);
    CHECK(first->arrival_ns == 0);
    CHECK(second->arrival_ns == 3000);
    CHECK(ticks.dropped() == 0);
}

TEST_CASE("a full hedger queue never delays recording", "[alpaca][recorder][ticks]") {
    const auto path = std::filesystem::temp_directory_path() / "vanta_test_fullqueue.ndjson";
    const std::string expected = recordOnce(path, nullptr);

    // Capacity 1 and nobody reading: the second quote cannot fit. If the
    // recorder waited for the hedger it would hang, so run it with a time limit.
    vanta::TickQueue ticks(1);
    auto run = std::async(std::launch::async, [&] { return recordOnce(path, &ticks); });
    if (run.wait_for(10s) != std::future_status::ready) {
        ticks.close();  // wakes a recorder stuck waiting, so the test can end
        FAIL("the recorder waited on a full hedger queue");
    }

    CHECK(run.get() == expected);
    CHECK(ticks.dropped() == 1);
}

TEST_CASE("the recorder tells the hedger queue when the connection drops",
          "[alpaca][recorder][link]") {
    const auto path = std::filesystem::temp_directory_path() / "vanta_test_link.ndjson";

    // The scripted session subscribes twice: the first connection is dropped by
    // the server, the second ends when the recorder is told to stop.
    vanta::TickQueue ticks(16);
    recordOnce(path, &ticks);

    CHECK(ticks.disconnects() == 2);
    CHECK_FALSE(ticks.linkUp());
}
