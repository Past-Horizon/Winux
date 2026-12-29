#include <Winux/Platform/General/WebSocket/Events.h>

namespace Winux::Platform::General::WebSocket {

Contracts::WebSocketEvent ConvertEvent(const ix::WebSocketMessage& message)
{
    Contracts::WebSocketEvent event;
    event.data = message.str;
    event.binary = message.binary;

    switch (message.type)
    {
        case ix::WebSocketMessageType::Message:
            event.type = Contracts::WebSocketEventType::Message;
            break;
        case ix::WebSocketMessageType::Open:
            event.type = Contracts::WebSocketEventType::Open;
            event.uri = message.openInfo.uri;
            event.protocol = message.openInfo.protocol;
            event.headers.insert(
                message.openInfo.headers.begin(),
                message.openInfo.headers.end());
            break;
        case ix::WebSocketMessageType::Close:
            event.type = Contracts::WebSocketEventType::Close;
            event.closeCode = message.closeInfo.code;
            event.remoteClose = message.closeInfo.remote;
            event.reason = message.closeInfo.reason;
            break;
        case ix::WebSocketMessageType::Error:
            event.type = Contracts::WebSocketEventType::Error;
            event.error = message.errorInfo.reason;
            break;
        case ix::WebSocketMessageType::Ping:
            event.type = Contracts::WebSocketEventType::Ping;
            break;
        case ix::WebSocketMessageType::Pong:
            event.type = Contracts::WebSocketEventType::Pong;
            break;
        case ix::WebSocketMessageType::Fragment:
            event.type = Contracts::WebSocketEventType::Fragment;
            break;
    }

    return event;
}

Contracts::WebSocketState ConvertState(const ix::ReadyState state) noexcept
{
    switch (state)
    {
        case ix::ReadyState::Connecting:
            return Contracts::WebSocketState::Connecting;
        case ix::ReadyState::Open:
            return Contracts::WebSocketState::Open;
        case ix::ReadyState::Closing:
            return Contracts::WebSocketState::Closing;
        case ix::ReadyState::Closed:
            return Contracts::WebSocketState::Closed;
    }

    return Contracts::WebSocketState::Closed;
}

Contracts::WebSocketSendResult ConvertSendResult(
    const ix::WebSocketSendInfo& sendInfo)
{
    return {
        sendInfo.payloadSize,
        sendInfo.wireSize
    };
}

}
