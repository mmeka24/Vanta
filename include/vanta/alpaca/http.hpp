#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace vanta {

struct HttpRequest {
    std::string method;  // "GET" or "POST"
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    int timeout_seconds = 10;
};

// status is 0 when no HTTP reply arrived at all; then `error` says why (never
// the request's headers or body) and `timed_out` says whether time ran out.
struct HttpResponse {
    int status = 0;
    std::string body;
    bool timed_out = false;
    std::string error;
};

// The small slice of an HTTP client the broker needs. send() never throws.
class IHttpTransport {
  public:
    virtual ~IHttpTransport() = default;
    virtual HttpResponse send(const HttpRequest& request) = 0;
};

// The real thing, built on IXWebSocket's HTTP client. It follows no redirects and
// opens a fresh connection for every request.
std::unique_ptr<IHttpTransport> makeIxHttpTransport();

}  // namespace vanta
