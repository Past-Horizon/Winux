#pragma once

#include <Winux/Core/Threading/BackgroundExecutor.h>
#include <Winux/Core/Threading/Task.h>
#include <Winux/Core/Results.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace Winux::Contracts {

enum class WebSocketState
{
    Connecting,
    Open,
    Closing,
    Closed
};

enum class WebSocketEventType
{
    Message,
    Open,
    Close,
    Error,
    Ping,
    Pong,
    Fragment
};

enum class WebSocketAddressFamily
{
    IPv4,
    IPv6
};

struct WebSocketEvent
{
    WebSocketEventType type = WebSocketEventType::Message;
    std::string data;
    bool binary = false;
    std::string uri;
    std::string protocol;
    std::map<std::string, std::string> headers;
    std::uint16_t closeCode = 0;
    bool remoteClose = false;
    std::string reason;
    std::string error;
};

struct WebSocketSendResult
{
    std::size_t payloadSize = 0;
    std::size_t wireSize = 0;
};

struct WebSocketTlsOptions
{
    std::string caFile = "SYSTEM";
    std::string certificateFile;
    std::string keyFile;
    std::string ciphers = "DEFAULT";
    bool disableHostnameValidation = false;
};

struct WebSocketClientOptions
{
    std::string url;
    std::map<std::string, std::string> headers;
    std::vector<std::string> subProtocols;
    std::chrono::seconds handshakeTimeout{10};
    std::chrono::seconds pingInterval{30};
    std::chrono::seconds minReconnectWait{1};
    std::chrono::seconds maxReconnectWait{60};
    std::string pingMessage;
    bool automaticReconnection = false;
    bool enablePong = true;
    bool perMessageDeflate = false;
    WebSocketTlsOptions tls;
};

struct WebSocketServerOptions
{
    std::string host = "127.0.0.1";
    std::uint16_t port = 8080;
    WebSocketAddressFamily addressFamily = WebSocketAddressFamily::IPv4;
    int backlog = 128;
    std::size_t maxConnections = 100;
    std::chrono::seconds handshakeTimeout{10};
    std::chrono::seconds pingInterval{30};
    std::chrono::seconds sendTimeout{30};
    bool enableTls = false;
    bool enablePong = true;
    bool perMessageDeflate = true;
    WebSocketTlsOptions tls;
};

using WebSocketHandler = std::function<void(const WebSocketEvent&)>;
using WebSocketClientId = std::string;
using WebSocketServerHandler =
    std::function<void(const WebSocketClientId&, const WebSocketEvent&)>;

class IWebSocketClient
{
public:
    virtual ~IWebSocketClient() = default;

    /*
        @summary
        Starts the client. Open and Error events tell you how the connection went.
    */
    virtual Core::Threading::Task<void> StartAsync(
        Core::Threading::BackgroundExecutor& executor) = 0;

    /*
        @summary
        Closes the connection and waits for the client to stop.
    */
    virtual Core::Threading::Task<void> StopAsync(
        Core::Threading::BackgroundExecutor& executor,
        std::uint16_t closeCode = 1000,
        std::string reason = {}) = 0;

    /*
        @summary
        Sends a text or binary message.
    */
    virtual Core::Threading::Task<WebSocketSendResult> SendAsync(
        Core::Threading::BackgroundExecutor& executor,
        std::string data,
        bool binary = false) = 0;

    /*
        @summary
        Sets the callback for connection and message events. It runs on a
        WebSocket worker thread.
    */
    virtual void SetHandler(WebSocketHandler handler) = 0;

    /*
        @summary
        Gets the current connection state.
    */
    virtual WebSocketState GetState() const noexcept = 0;
};

class IWebSocketServer
{
public:
    virtual ~IWebSocketServer() = default;

    /*
        @summary
        Starts listening for clients.
    */
    virtual Core::Threading::Task<void> StartAsync(
        Core::Threading::BackgroundExecutor& executor) = 0;

    /*
        @summary
        Stops the server and closes active connections.
    */
    virtual Core::Threading::Task<void> StopAsync(
        Core::Threading::BackgroundExecutor& executor) = 0;

    /*
        @summary
        Sends a text or binary message to one client.
    */
    virtual Core::Threading::Task<WebSocketSendResult> SendAsync(
        Core::Threading::BackgroundExecutor& executor,
        WebSocketClientId clientId,
        std::string data,
        bool binary = false) = 0;

    /*
        @summary
        Sends a text or binary message to every client.
    */
    virtual Core::Threading::Task<std::size_t> BroadcastAsync(
        Core::Threading::BackgroundExecutor& executor,
        std::string data,
        bool binary = false) = 0;

    /*
        @summary
        Sets the callback for client and message events. It runs on a
        WebSocket worker thread.
    */
    virtual void SetHandler(WebSocketServerHandler handler) = 0;

    /*
        @summary
        Gets the listening port.
    */
    virtual std::uint16_t GetPort() const noexcept = 0;

    /*
        @summary
        Gets the number of connected clients.
    */
    virtual std::size_t GetClientCount() const noexcept = 0;
};

class IWebSocket
{
public:
    virtual ~IWebSocket() = default;

    /*
        @summary
        Creates a client with these options.

        @returns
        The client, or a failure describing invalid options.
    */
    Core::Result<std::unique_ptr<IWebSocketClient>> CreateClient(
        WebSocketClientOptions options) const;

    /*
        @summary
        Creates a server with these options.

        @returns
        The server, or a failure describing invalid options.
    */
    Core::Result<std::unique_ptr<IWebSocketServer>> CreateServer(
        WebSocketServerOptions options = {}) const;
};

}
