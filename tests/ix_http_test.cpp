#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <string>
#include <thread>

#include <ixwebsocket/IXGetFreePort.h>
#include <ixwebsocket/IXHttpServer.h>
#include <nlohmann/json.hpp>

#include "vanta/alpaca/http.hpp"

using namespace std::chrono_literals;
using namespace vanta;
using nlohmann::json;

namespace {

// A small HTTP server inside the test process. The handler decides each reply.
class TestServer {
  public:
    explicit TestServer(ix::HttpServer::OnConnectionCallback handler)
        : port_(ix::getFreePort()), server_(port_, "127.0.0.1") {
        server_.setOnConnectionCallback(std::move(handler));
        const auto listening = server_.listen();
        REQUIRE(listening.first);
        server_.start();
    }

    ~TestServer() {
        server_.stop();
    }

    std::string url(const std::string& path) const {
        return "http://127.0.0.1:" + std::to_string(port_) + path;
    }

  private:
    int port_;
    ix::HttpServer server_;
};

ix::HttpResponsePtr reply(int status, const std::string& body) {
    return std::make_shared<ix::HttpResponse>(status, "", ix::HttpErrorCode::Ok,
                                              ix::WebSocketHttpHeaders(), body);
}

// Answers with what it received, so the test can check what was sent.
ix::HttpServer::OnConnectionCallback echo() {
    return [](ix::HttpRequestPtr request, std::shared_ptr<ix::ConnectionState>) {
        const json seen = {{"method", request->method},
                           {"uri", request->uri},
                           {"body", request->body},
                           {"key_header", request->headers["APCA-API-KEY-ID"]},
                           {"type_header", request->headers["Content-Type"]}};
        return reply(200, seen.dump());
    };
}

}  // namespace

TEST_CASE("a GET reaches the server and the reply comes back", "[http]") {
    TestServer server(echo());
    auto transport = makeIxHttpTransport();

    HttpRequest request;
    request.method = "GET";
    request.url = server.url("/v2/orders:by_client_order_id?client_order_id=abc");
    const HttpResponse response = transport->send(request);

    REQUIRE(response.status == 200);
    const json seen = json::parse(response.body);
    CHECK(seen["method"] == "GET");
    CHECK(seen["uri"] == "/v2/orders:by_client_order_id?client_order_id=abc");
}

TEST_CASE("a POST carries its headers and body", "[http]") {
    TestServer server(echo());
    auto transport = makeIxHttpTransport();

    HttpRequest request;
    request.method = "POST";
    request.url = server.url("/v2/orders");
    request.headers = {{"APCA-API-KEY-ID", "test-key-id"}, {"Content-Type", "application/json"}};
    request.body = R"({"symbol":"AAPL","qty":"52"})";
    const HttpResponse response = transport->send(request);

    REQUIRE(response.status == 200);
    const json seen = json::parse(response.body);
    CHECK(seen["method"] == "POST");
    CHECK(seen["body"] == R"({"symbol":"AAPL","qty":"52"})");
    CHECK(seen["key_header"] == "test-key-id");
    CHECK(seen["type_header"] == "application/json");
}

TEST_CASE("an error status and its body are passed through", "[http]") {
    TestServer server([](ix::HttpRequestPtr, std::shared_ptr<ix::ConnectionState>) {
        return reply(422, R"({"message":"qty must be > 0"})");
    });
    auto transport = makeIxHttpTransport();

    HttpRequest request;
    request.method = "POST";
    request.url = server.url("/v2/orders");
    request.body = "{}";
    const HttpResponse response = transport->send(request);

    CHECK(response.status == 422);
    CHECK(response.body == R"({"message":"qty must be > 0"})");
}

TEST_CASE("a refused connection is a transport failure, not a status", "[http]") {
    const int unused_port = ix::getFreePort();  // nothing is listening here
    auto transport = makeIxHttpTransport();

    HttpRequest request;
    request.method = "GET";
    request.url = "http://127.0.0.1:" + std::to_string(unused_port) + "/";
    request.headers = {{"APCA-API-SECRET-KEY", "test-secret-value"}};
    request.timeout_seconds = 2;
    const HttpResponse response = transport->send(request);

    CHECK(response.status == 0);
    CHECK_FALSE(response.error.empty());
    CHECK(response.error.find("test-secret-value") == std::string::npos);
}

TEST_CASE("a server that answers too slowly is a transport failure", "[http][timeout]") {
    TestServer server([](ix::HttpRequestPtr, std::shared_ptr<ix::ConnectionState>) {
        std::this_thread::sleep_for(2500ms);
        return reply(200, "too late");
    });
    auto transport = makeIxHttpTransport();

    HttpRequest request;
    request.method = "GET";
    request.url = server.url("/slow");
    request.timeout_seconds = 1;

    const auto start = std::chrono::steady_clock::now();
    const HttpResponse response = transport->send(request);
    const auto elapsed = std::chrono::steady_clock::now() - start;

    CHECK(response.status == 0);
    CHECK(response.body.empty());
    CHECK(elapsed < 2300ms);  // gave up well before the server answered
}
