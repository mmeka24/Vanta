#pragma once

#include <functional>
#include <vector>

#include "vanta/alpaca/http.hpp"

// An HTTP transport for tests: records every request and answers with whatever
// the test has set. No network.
class FakeTransport final : public vanta::IHttpTransport {
  public:
    std::vector<vanta::HttpRequest> requests;
    // Optional second record that outlives the transport, for tests where the
    // transport is handed over and may be destroyed.
    std::vector<vanta::HttpRequest>* shared_log = nullptr;
    vanta::HttpResponse next;  // what the next send() returns

    vanta::HttpResponse send(const vanta::HttpRequest& request) override {
        requests.push_back(request);
        if (shared_log != nullptr) {
            shared_log->push_back(request);
        }
        return next;
    }

    // A reply with a status and a body.
    void reply(int status, const std::string& body = "") {
        next = vanta::HttpResponse{status, body, false, ""};
    }

    void replyTimeout() {
        next = vanta::HttpResponse{0, "", true, "timed out"};
    }

    void replyNoConnection() {
        next = vanta::HttpResponse{0, "", false, "Unable to connect"};
    }
};
