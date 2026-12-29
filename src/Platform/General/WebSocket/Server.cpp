#include <Winux/Contracts/IWebSocket.h>
#include <Winux/Platform/General/WebSocket/Events.h>

#include <ixwebsocket/IXSocketTLSOptions.h>
#include <ixwebsocket/IXWebSocket.h>
#include <ixwebsocket/IXWebSocketServer.h>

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

Winux::Core::Result<void> ValidateServerOptions(
    const Winux::Contracts::WebSocketServerOptions& options)
{
    if (options.port == 0 || options.host.empty()
        || options.host.find('\0') != std::string::npos
        || options.backlog <= 0 || options.maxConnections == 0)
    {
        return Winux::Core::Result<void>::Failure(
            "WebSocket server requires a host, non-zero port, positive backlog, and connection limit.");
    }
    if (options.addressFamily != Winux::Contracts::WebSocketAddressFamily::IPv4
        && options.addressFamily != Winux::Contracts::WebSocketAddressFamily::IPv6)
    {
        return Winux::Core::Result<void>::Failure(
            "The WebSocket server address family is invalid.");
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
    if (!FitsIntSeconds(options.sendTimeout, false))
    {
        return Winux::Core::Result<void>::Failure(
            "Send timeout must be positive and fit in an int.");
    }

    auto tls = ToIxTlsOptions(options.tls);
    tls.tls = options.enableTls;
    if (tls.tls && (tls.certFile.empty() || tls.keyFile.empty()))
    {
        return Winux::Core::Result<void>::Failure(
            "TLS WebSocket servers require a certificate and key file.");
    }
    if (tls.tls && !tls.isValid())
    {
        return Winux::Core::Result<void>::Failure(
            "Invalid WebSocket TLS options: " + tls.getErrorMsg());
    }
    return Winux::Core::Result<void>::Success();
}

struct ServerHandlerState
{
    std::mutex mutex;
    std::mutex lifecycleMutex;
    Winux::Contracts::WebSocketServerHandler handler;
    std::map<Winux::Contracts::WebSocketClientId, std::weak_ptr<ix::WebSocket>> clients;
    bool started = false;
    bool destroyed = false;
};

class ServerImplementation final : public Winux::Contracts::IWebSocketServer
{
public:
    explicit ServerImplementation(Winux::Contracts::WebSocketServerOptions options)
        : state(std::make_shared<ServerHandlerState>())
    {
        server = std::make_shared<ix::WebSocketServer>(
            static_cast<int>(options.port),
            options.host,
            options.backlog,
            options.maxConnections,
            static_cast<int>(options.handshakeTimeout.count()),
            options.addressFamily == Winux::Contracts::WebSocketAddressFamily::IPv6
                ? AF_INET6
                : ix::SocketServer::kDefaultAddressFamily,
            static_cast<int>(options.pingInterval.count()),
            static_cast<int>(options.sendTimeout.count()));
        if (!options.enablePong)
        {
            server->disablePong();
        }
        if (!options.perMessageDeflate)
        {
            server->disablePerMessageDeflate();
        }

        auto tls = ToIxTlsOptions(options.tls);
        tls.tls = options.enableTls;
        server->setTLSOptions(tls);

        const auto callbackState = state;
        server->setOnConnectionCallback(
            [callbackState](std::weak_ptr<ix::WebSocket> client,
                    std::shared_ptr<ix::ConnectionState> connection)
            {
                const auto clientId = connection->getId();
                const auto clientSocket = client.lock();
                if (!clientSocket)
                {
                    return;
                }

                clientSocket->setOnMessageCallback(
                    [callbackState, clientId, client](const ix::WebSocketMessagePtr& message)
                    {
                        if (!message)
                        {
                            return;
                        }

                        auto event =
                            Winux::Platform::General::WebSocket::ConvertEvent(*message);
                        Winux::Contracts::WebSocketServerHandler messageHandler;
                        {
                            std::lock_guard lock(callbackState->mutex);
                            if (event.type == Winux::Contracts::WebSocketEventType::Open)
                            {
                                callbackState->clients[clientId] = client;
                            }
                            else if (event.type == Winux::Contracts::WebSocketEventType::Close)
                            {
                                callbackState->clients.erase(clientId);
                            }
                            messageHandler = callbackState->handler;
                        }
                        if (messageHandler)
                        {
                            messageHandler(clientId, event);
                        }
                    });
            });
    }

    ~ServerImplementation() override
    {
        std::lock_guard lock(state->lifecycleMutex);
        state->destroyed = true;
        if (state->started)
        {
            server->stop();
            state->started = false;
        }
    }

    Winux::Core::Threading::Task<void> StartAsync(
        Winux::Core::Threading::BackgroundExecutor& executor) override
    {
        const auto socketServer = server;
        const auto lifecycle = state;
        return executor.SubmitTask([socketServer, lifecycle]
        {
            std::lock_guard lifecycleLock(lifecycle->lifecycleMutex);
            if (lifecycle->destroyed)
            {
                throw std::runtime_error("The WebSocket server has been destroyed.");
            }
            if (lifecycle->started)
            {
                throw std::runtime_error("The WebSocket server is already started.");
            }

            const auto [started, error] = socketServer->listen();
            if (!started)
            {
                throw std::runtime_error("WebSocket server could not listen: " + error);
            }
            socketServer->start();
            lifecycle->started = true;
        });
    }

    Winux::Core::Threading::Task<void> StopAsync(
        Winux::Core::Threading::BackgroundExecutor& executor) override
    {
        const auto socketServer = server;
        const auto lifecycle = state;
        return executor.SubmitTask([socketServer, lifecycle]
        {
            std::lock_guard lifecycleLock(lifecycle->lifecycleMutex);
            if (lifecycle->destroyed)
            {
                throw std::runtime_error("The WebSocket server has been destroyed.");
            }
            if (lifecycle->started)
            {
                socketServer->stop();
                lifecycle->started = false;
            }
        });
    }

    Winux::Core::Threading::Task<Winux::Contracts::WebSocketSendResult> SendAsync(
        Winux::Core::Threading::BackgroundExecutor& executor,
        Winux::Contracts::WebSocketClientId clientId,
        std::string data,
        const bool binary) override
    {
        const auto clientState = state;
        return executor.SubmitTask(
            [clientState, clientId = std::move(clientId), data = std::move(data), binary]
            {
                std::shared_ptr<ix::WebSocket> client;
                {
                    std::lock_guard lock(clientState->mutex);
                    const auto position = clientState->clients.find(clientId);
                    if (position != clientState->clients.end())
                    {
                        client = position->second.lock();
                        if (!client)
                        {
                            clientState->clients.erase(position);
                        }
                    }
                }
                if (!client)
                {
                    throw std::runtime_error("WebSocket client is not connected.");
                }

                const auto sendInfo = client->send(data, binary);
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

    Winux::Core::Threading::Task<std::size_t> BroadcastAsync(
        Winux::Core::Threading::BackgroundExecutor& executor,
        std::string data,
        const bool binary) override
    {
        const auto socketServer = server;
        return executor.SubmitTask(
            [socketServer, data = std::move(data), binary]
            {
                std::size_t sentCount = 0;
                for (const auto& client : socketServer->getClients())
                {
                    const auto sendInfo = client->send(data, binary);
                    if (!sendInfo.success)
                    {
                        throw std::runtime_error(
                            sendInfo.compressionError
                                ? "WebSocket message compression failed during broadcast."
                                : "WebSocket message broadcast failed.");
                    }
                    ++sentCount;
                }
                return sentCount;
            });
    }

    void SetHandler(Winux::Contracts::WebSocketServerHandler handler) override
    {
        std::lock_guard lock(state->mutex);
        state->handler = std::move(handler);
    }

    std::uint16_t GetPort() const noexcept override
    {
        return static_cast<std::uint16_t>(server->getPort());
    }

    std::size_t GetClientCount() const noexcept override
    {
        std::lock_guard lock(state->mutex);
        std::size_t count = 0;
        for (auto position = state->clients.begin(); position != state->clients.end();)
        {
            if (position->second.expired())
            {
                position = state->clients.erase(position);
            }
            else
            {
                ++count;
                ++position;
            }
        }
        return count;
    }

private:
    std::shared_ptr<ix::WebSocketServer> server;
    std::shared_ptr<ServerHandlerState> state;
};

}

namespace Winux::Contracts {

Core::Result<std::unique_ptr<IWebSocketServer>> IWebSocket::CreateServer(
    WebSocketServerOptions options) const
{
    const auto validation = ValidateServerOptions(options);
    if (validation.Failed())
    {
        return Core::Result<std::unique_ptr<IWebSocketServer>>::Failure(
            validation.Message());
    }
    return Core::Result<std::unique_ptr<IWebSocketServer>>::Success(
        std::make_unique<ServerImplementation>(std::move(options)));
}

}
