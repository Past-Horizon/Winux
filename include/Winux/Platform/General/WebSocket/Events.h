#pragma once

#include <Winux/Contracts/IWebSocket.h>

#include <ixwebsocket/IXWebSocket.h>

namespace Winux::Platform::General::WebSocket {

Contracts::WebSocketEvent ConvertEvent(const ix::WebSocketMessage& message);
Contracts::WebSocketState ConvertState(ix::ReadyState state) noexcept;
Contracts::WebSocketSendResult ConvertSendResult(
    const ix::WebSocketSendInfo& sendInfo);

}
