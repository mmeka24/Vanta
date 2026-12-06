#include <exception>
#include <string>

#include <ixwebsocket/IXHttpClient.h>

#include "vanta/alpaca/http.hpp"

namespace vanta {

namespace {

class IxHttpTransport final : public IHttpTransport {
  public:
    HttpResponse send(const HttpRequest& request) override {
        try {
            ix::HttpClient client;
            ix::HttpRequestArgsPtr args = client.createRequest(request.url, request.method);
            for (const auto& [name, value] : request.headers) {
                args->extraHeaders[name] = value;
            }
            args->body = request.body;
            args->connectTimeout = request.timeout_seconds;
            args->transferTimeout = request.timeout_seconds;
            args->followRedirects = false;
            args->compress = false;

            const ix::HttpResponsePtr response =
                client.request(request.url, request.method, request.body, args);
            return convert(*response);
        } catch (const std::exception&) {
            return HttpResponse{0, "", false, "the HTTP client failed"};
        }
    }

  private:
    // The error text never includes the request, so it cannot carry the keys.
    static HttpResponse convert(const ix::HttpResponse& response) {
        if (response.errorCode == ix::HttpErrorCode::Ok && response.statusCode > 0) {
            return HttpResponse{response.statusCode, response.body, false, ""};
        }
        const bool timed_out = response.errorCode == ix::HttpErrorCode::Timeout;
        std::string error = response.errorMsg.empty() ? "no HTTP reply" : response.errorMsg;
        return HttpResponse{0, "", timed_out, error};
    }
};

}  // namespace

std::unique_ptr<IHttpTransport> makeIxHttpTransport() {
    return std::make_unique<IxHttpTransport>();
}

}  // namespace vanta
