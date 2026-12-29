#include <Winux/Contracts/IWebSocket.h>
#include <Winux/Platform/General/WebSocket/Events.h>

#include <ixwebsocket/IXSocketTLSOptions.h>
#include <ixwebsocket/IXWebSocket.h>

#include <limits>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace {

bool FitsIntSeconds(const std::chrono::seconds value, const bool allowZero)
{
    if (value.count() < (allowZero ? 0 : 1)
        || static_cast<std::uint64_t>(value.count())
            > static_cast<std::uint64_t>((std::numeric_limits<int>::max)()))
    {
        return false;
    }

    return true;
}

bool FitsUIntSeconds(const std::chrono::seconds value)
{
    if (value.count() < 0
        || static_cast<std::uint64_t>(value.count())
            > static_cast<std::uint64_t>((std::numeric_limits<std::uint32_t>::max)()))
    {
        return false;
    }

    return true;
}

ix::SocketTLSOptions ToIxTlsOptions(const Winux::Contracts::WebSocketTlsOptions& options)
{
    ix::SocketTLSOptions tls;
    tls.caFile = options.caFile;
    tls.certFile = options.certificateFile;
    tls.keyFile = options.keyFile;
    tls.ciphers = options.ciphers;
    tls.disable_hostname_validation = options.disableHostnameValidation;
    return tls;
}

Winux::Core::Result<void> ValidateClientOptions(
    const Winux::Contracts::WebSocketClientOptions& options)
{
    if (options.url.empty() || options.url.find('\0') != std::string::npos
        || (!options.url.starts_with("ws://") && !options.url.starts_with("wss://")))
    {
        return Winux::Core::Result<void>::Failure(
            "The WebSocket URL must use ws:// or wss://.");
    }
    if (!FitsIntSeconds(options.handshakeTimeout, false))
    {
        return Winux::Core::Result<void>::Failure(
            "Handshake timeout must be positive and fit in an int.");
    }
    if (!FitsIntSeconds(options.pingInterval, true))
    {
        return Winux::Core::Result<void>::Failure(
            "Ping interval must be non-negative and fit in an int.");
    }
    if (!FitsUIntSeconds(options.minReconnectWait)
        || !FitsUIntSeconds(options.maxReconnectWait))
    {
        return Winux::Core::Result<void>::Failure(
            "Reconnect waits must be non-negative and fit in a uint32_t.");
    }
    if (options.minReconnectWait > options.maxReconnectWait)
    {
        return Winux::Core::Result<void>::Failure(
            "Minimum reconnect wait must not exceed maximum reconnect wait.");
    }
    for (const auto& [name, value] : options.headers)
    {
        if (name.empty() || name.find(':') != std::string::npos
            || name.find_first_of("\r\n\0", 0, 3) != std::string::npos
            || value.find_first_of("\r\n\0", 0, 3) != std::string::npos)
        {
            return Winux::Core::Result<void>::Failure("A WebSocket header is invalid.");
        }
    }
    for (const auto& subProtocol : options.subProtocols)
    {
        if (subProtocol.empty()
            || subProtocol.find_first_of("\r\n\0", 0, 3) != std::string::npos)
        {
            return Winux::Core::Result<void>::Failure(
                "A WebSocket subprotocol is invalid.");
        }
    }

    auto tls = ToIxTlsOptions(options.tls);
    tls.tls = options.url.starts_with("wss://");
    if (tls.tls && !tls.isValid())
    {
        return Winux::Core::Result<void>::Failure(
            "Invalid WebSocket TLS options: " + tls.getErrorMsg());
    }
    return Winux::Core::Result<void>::Success();
}

struct ClientHandlerState
{
    std::mutex handlerMutex;
    std::mutex lifecycleMutex;
    Winux::Contracts::WebSocketHandler handler;
    bool started = false;
    bool destroyed = false;
};

class ClientImplementation final : public Winux::Contracts::IWebSocketClient
{
public:
    explicit ClientImplementation(Winux::Contracts::WebSocketClientOptions options)
        : socket(std::make_shared<ix::WebSocket>()),
          handlerState(std::make_shared<ClientHandlerState>())
    {
        socket->setUrl(options.url);
        ix::WebSocketHttpHeaders headers;
        headers.insert(options.headers.begin(), options.headers.end());
        socket->setExtraHeaders(headers);
        for (const auto& subProtocol : options.subProtocols)
        {
            socket->addSubProtocol(subProtocol);
        }
        socket->setHandshakeTimeout(static_cast<int>(options.handshakeTimeout.count()));
        socket->setPingInterval(static_cast<int>(options.pingInterval.count()));
        if (!options.pingMessage.empty())
        {
            socket->setPingMessage(options.pingMessage);
        }
        if (options.enablePong)
        {
            socket->enablePong();
        }
        else
        {
            socket->disablePong();
        }
        if (options.perMessageDeflate)
        {
            socket->enablePerMessageDeflate();
        }
        else
        {
            socket->disablePerMessageDeflate();
        }
        if (options.automaticReconnection)
        {
            socket->enableAutomaticReconnection();
        }
        else
        {
            socket->disableAutomaticReconnection();
        }
        socket->setMinWaitBetweenReconnectionRetries(
            static_cast<std::uint32_t>(options.minReconnectWait.count()));
        socket->setMaxWaitBetweenReconnectionRetries(
            static_cast<std::uint32_t>(options.maxReconnectWait.count()));

        auto tls = ToIxTlsOptions(options.tls);
        tls.tls = options.url.starts_with("wss://");
        socket->setTLSOptions(tls);

        const auto callbackState = handlerState;
        socket->setOnMessageCallback(
            [callbackState](const ix::WebSocketMessagePtr& message)
            {
                if (!message)
                {
                    return;
                }

                Winux::Contracts::WebSocketHandler handler;
                {
                    std::lock_guard lock(callbackState->handlerMutex);
                    handler = callbackState->handler;
                }
                if (handler)
                {
                    handler(Winux::Platform::General::WebSocket::ConvertEvent(*message));
                }
            });
    }

    ~ClientImplementation() override
    {
        std::lock_guard lock(handlerState->lifecycleMutex);
        handlerState->destroyed = true;
        if (handlerState->started)
        {
            socket->stop();
            handlerState->started = false;
        }
    }

    Winux::Core::Threading::Task<void> StartAsync(
        Winux::Core::Threading::BackgroundExecutor& executor) override
    {
        const auto websocket = socket;
        const auto state = handlerState;
        return executor.SubmitTask([websocket, state]
        {
            std::lock_guard lock(state->lifecycleMutex);
            if (state->destroyed)
            {
                throw std::runtime_error("The WebSocket client has been destroyed.");
            }
            if (state->started)
            {
                throw std::runtime_error("The WebSocket client is already started.");
            }
            websocket->start();
            state->started = true;
        });
    }

    Winux::Core::Threading::Task<void> StopAsync(
        Winux::Core::Threading::BackgroundExecutor& executor,
        const std::uint16_t closeCode,
        std::string reason) override
    {
        const auto websocket = socket;
        const auto state = handlerState;
        return executor.SubmitTask(
            [websocket, state, closeCode, reason = std::move(reason)]
            {
                std::lock_guard lock(state->lifecycleMutex);
                if (!state->destroyed && state->started)
                {
                    websocket->stop(closeCode, reason);
                    state->started = false;
                }
            });
    }

    Winux::Core::Threading::Task<Winux::Contracts::WebSocketSendResult> SendAsync(
        Winux::Core::Threading::BackgroundExecutor& executor,
        std::string data,
        const bool binary) override
    {
        const auto websocket = socket;
        return executor.SubmitTask(
            [websocket, data = std::move(data), binary]
            {
                const auto sendInfo = websocket->send(data, binary);
                if (!sendInfo.success)
                {
                    throw std::runtime_error(
                        sendInfo.compressionError
                            ? "WebSocket message compression failed."
                            : "WebSocket message could not be sent.");
                }
                return Winux::Platform::General::WebSocket::ConvertSendResult(sendInfo);
            });
    }

    void SetHandler(Winux::Contracts::WebSocketHandler handler) override
    {
        std::lock_guard lock(handlerState->handlerMutex);
        handlerState->handler = std::move(handler);
    }

    Winux::Contracts::WebSocketState GetState() const noexcept override
    {
        return Winux::Platform::General::WebSocket::ConvertState(socket->getReadyState());
    }

private:
    std::shared_ptr<ix::WebSocket> socket;
    std::shared_ptr<ClientHandlerState> handlerState;
};

}

namespace Winux::Contracts {

Core::Result<std::unique_ptr<IWebSocketClient>> IWebSocket::CreateClient(
    WebSocketClientOptions options) const
{
    const auto validation = ValidateClientOptions(options);
    if (validation.Failed())
    {
        return Core::Result<std::unique_ptr<IWebSocketClient>>::Failure(
            validation.Message());
    }
    return Core::Result<std::unique_ptr<IWebSocketClient>>::Success(
        std::make_unique<ClientImplementation>(std::move(options)));
}

}
