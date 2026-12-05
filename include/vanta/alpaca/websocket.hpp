#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace vanta {

struct WebSocketEvent {
    enum class Type { kOpen, kMessage, kError, kClosed };

    Type type = Type::kError;
    std::string text;  // message body, or the error/close reason
};

// The small slice of a WebSocket client the recorder needs. Production code
// uses IXWebSocket (makeIxWebSocket); tests plug in a scripted fake.
//
// The handler is called on the socket's own background thread.
class IWebSocket {
  public:
    using Handler = std::function<void(const WebSocketEvent&)>;

    virtual ~IWebSocket() = default;
    virtual void setHandler(Handler handler) = 0;
    virtual void start(std::string_view url) = 0;
    virtual bool sendText(std::string_view text) = 0;
    virtual void stop() = 0;  // blocks until the background thread has finished
};

// Creates a fresh socket. The recorder calls this once per connection attempt.
using WebSocketFactory = std::function<std::unique_ptr<IWebSocket>()>;

std::unique_ptr<IWebSocket> makeIxWebSocket();

}  // namespace vanta
