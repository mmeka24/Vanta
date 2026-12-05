#include <ixwebsocket/IXWebSocket.h>

#include "vanta/alpaca/websocket.hpp"

namespace vanta {

namespace {

// Adapts IXWebSocket to the IWebSocket interface.
class IxWebSocket final : public IWebSocket {
  public:
    void setHandler(Handler handler) override {
        handler_ = std::move(handler);
        socket_.setOnMessageCallback([this](const ix::WebSocketMessagePtr& message) {
            switch (message->type) {
                case ix::WebSocketMessageType::Open:
                    handler_({WebSocketEvent::Type::kOpen, ""});
                    break;
                case ix::WebSocketMessageType::Message:
                    handler_({WebSocketEvent::Type::kMessage, message->str});
                    break;
                case ix::WebSocketMessageType::Error:
                    handler_({WebSocketEvent::Type::kError, message->errorInfo.reason});
                    break;
                case ix::WebSocketMessageType::Close:
                    handler_({WebSocketEvent::Type::kClosed, message->closeInfo.reason});
                    break;
                default:
                    break;  // ping/pong/fragment: nothing to do
            }
        });
    }

    void start(std::string_view url) override {
        socket_.setUrl(std::string(url));
        socket_.disableAutomaticReconnection();  // the recorder handles reconnects itself
        socket_.start();
    }

    bool sendText(std::string_view text) override {
        return socket_.sendText(std::string(text)).success;
    }

    void stop() override {
        socket_.stop();
    }

  private:
    ix::WebSocket socket_;
    Handler handler_;
};

}  // namespace

std::unique_ptr<IWebSocket> makeIxWebSocket() {
    return std::make_unique<IxWebSocket>();
}

}  // namespace vanta
