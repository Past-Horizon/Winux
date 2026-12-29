#include <Winux/Winux.h>
#include "TestPlatform.h"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <utility>

TEST(WebSocketTests, CreatesClientWithSupportedUrl)
{
    auto& webSocket = Winux::Testing::Get<Winux::WebSocket>();
    Winux::WebSocketClientOptions options;
    options.url = "ws://127.0.0.1:8080/";

    auto clientResult = webSocket.CreateClient(std::move(options));

    ASSERT_TRUE(clientResult.Succeeded()) << clientResult.Message();
    auto client = std::move(clientResult).Value();
    ASSERT_NE(client, nullptr);
}

TEST(WebSocketTests, RejectsUnsupportedClientUrl)
{
    auto& webSocket = Winux::Testing::Get<Winux::WebSocket>();
    Winux::WebSocketClientOptions options;
    options.url = "http://127.0.0.1/";

    const auto result = webSocket.CreateClient(std::move(options));
    EXPECT_TRUE(result.Failed());
    EXPECT_FALSE(result.Message().empty());
}

TEST(WebSocketTests, RejectsInvalidClientTimeout)
{
    auto& webSocket = Winux::Testing::Get<Winux::WebSocket>();
    Winux::WebSocketClientOptions options;
    options.url = "ws://127.0.0.1:8080/";
    options.handshakeTimeout = std::chrono::seconds::zero();

    const auto result = webSocket.CreateClient(std::move(options));
    EXPECT_TRUE(result.Failed());
    EXPECT_FALSE(result.Message().empty());
}

TEST(WebSocketTests, RejectsUnsafeClientHeader)
{
    auto& webSocket = Winux::Testing::Get<Winux::WebSocket>();
    Winux::WebSocketClientOptions options;
    options.url = "ws://127.0.0.1:8080/";
    options.headers.emplace("X-Test", "value\r\nInjected: true");

    const auto result = webSocket.CreateClient(std::move(options));
    EXPECT_TRUE(result.Failed());
    EXPECT_EQ(result.Message(), "A WebSocket header is invalid.");
}

TEST(WebSocketTests, RejectsServerTlsWithoutCertificateAndKey)
{
    auto& webSocket = Winux::Testing::Get<Winux::WebSocket>();
    Winux::WebSocketServerOptions options;
    options.enableTls = true;

    const auto result = webSocket.CreateServer(std::move(options));
    EXPECT_TRUE(result.Failed());
    EXPECT_FALSE(result.Message().empty());
}

TEST(WebSocketTests, RejectsInvalidServerTlsFiles)
{
    auto& webSocket = Winux::Testing::Get<Winux::WebSocket>();
    Winux::WebSocketServerOptions options;
    options.enableTls = true;
    options.tls.certificateFile = "/nonexistent/winux-websocket-cert.pem";
    options.tls.keyFile = "/nonexistent/winux-websocket-key.pem";

    const auto result = webSocket.CreateServer(std::move(options));
    EXPECT_TRUE(result.Failed());
    EXPECT_FALSE(result.Message().empty());
}

TEST(WebSocketTests, StartsAndStopsServer)
{
    auto& webSocket = Winux::Testing::Get<Winux::WebSocket>();
    Winux::Core::Threading::BackgroundExecutor executor(1);
    Winux::WebSocketServerOptions options;
    options.port = 43573;
    auto serverResult = webSocket.CreateServer(std::move(options));
    ASSERT_TRUE(serverResult.Succeeded()) << serverResult.Message();
    auto server = std::move(serverResult).Value();

    const auto startResult = server->StartAsync(executor).Get();
    ASSERT_TRUE(startResult.Succeeded()) << startResult.Message();

    const auto stopResult = server->StopAsync(executor).Get();
    EXPECT_TRUE(stopResult.Succeeded()) << stopResult.Message();
}

TEST(WebSocketTests, ReportsListenFailureThroughTaskResult)
{
    auto& webSocket = Winux::Testing::Get<Winux::WebSocket>();
    Winux::Core::Threading::BackgroundExecutor executor(1);
    Winux::WebSocketServerOptions options;
    options.port = 43575;
    auto firstResult = webSocket.CreateServer(options);
    ASSERT_TRUE(firstResult.Succeeded()) << firstResult.Message();
    auto first = std::move(firstResult).Value();
    auto secondResult = webSocket.CreateServer(std::move(options));
    ASSERT_TRUE(secondResult.Succeeded()) << secondResult.Message();
    auto second = std::move(secondResult).Value();

    const auto firstStart = first->StartAsync(executor).Get();
    ASSERT_TRUE(firstStart.Succeeded()) << firstStart.Message();

    const auto secondStart = second->StartAsync(executor).Get();
    EXPECT_TRUE(secondStart.Failed());
    EXPECT_NE(secondStart.Message().find("could not listen"), std::string::npos);

    EXPECT_TRUE(first->StopAsync(executor).Get().Succeeded());
}

TEST(WebSocketTests, ExchangesMessagesBetweenClientAndServer)
{
    auto& webSocket = Winux::Testing::Get<Winux::WebSocket>();
    Winux::Core::Threading::BackgroundExecutor executor(2);
    Winux::WebSocketServerOptions serverOptions;
    serverOptions.port = 43574;
    auto serverResult = webSocket.CreateServer(std::move(serverOptions));
    ASSERT_TRUE(serverResult.Succeeded()) << serverResult.Message();
    auto server = std::move(serverResult).Value();

    std::mutex mutex;
    std::condition_variable condition;
    bool serverOpened = false;
    bool serverReceived = false;
    bool clientOpened = false;
    bool clientReceived = false;
    std::size_t clientReceiveCount = 0;
    bool binaryReceived = false;
    std::string binaryMessage;
    std::string clientId;
    std::string serverMessage;
    std::string clientMessage;

    server->SetHandler(
        [&](const Winux::WebSocketClientId& connectedClient,
            const Winux::WebSocketEvent& event)
        {
            std::lock_guard lock(mutex);
            if (event.type == Winux::WebSocketEventType::Open)
            {
                serverOpened = true;
                clientId = connectedClient;
            }
            else if (event.type == Winux::WebSocketEventType::Message)
            {
                serverReceived = true;
                serverMessage = event.data;
                binaryReceived = event.binary;
                if (event.binary)
                {
                    binaryMessage = event.data;
                }
            }
            condition.notify_all();
        });

    const auto serverStart = server->StartAsync(executor).Get();
    ASSERT_TRUE(serverStart.Succeeded()) << serverStart.Message();

    Winux::WebSocketClientOptions clientOptions;
    clientOptions.url = "ws://127.0.0.1:43574/";
    auto clientResult = webSocket.CreateClient(std::move(clientOptions));
    ASSERT_TRUE(clientResult.Succeeded()) << clientResult.Message();
    auto client = std::move(clientResult).Value();
    client->SetHandler(
        [&](const Winux::WebSocketEvent& event)
        {
            std::lock_guard lock(mutex);
            if (event.type == Winux::WebSocketEventType::Open)
            {
                clientOpened = true;
            }
            else if (event.type == Winux::WebSocketEventType::Message)
            {
                clientReceived = true;
                ++clientReceiveCount;
                clientMessage = event.data;
            }
            condition.notify_all();
        });

    const auto clientStart = client->StartAsync(executor).Get();
    ASSERT_TRUE(clientStart.Succeeded()) << clientStart.Message();
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds(5),
            [&] { return serverOpened && clientOpened; }));
    }

    const auto clientSend = client->SendAsync(executor, "request").Get();
    ASSERT_TRUE(clientSend.Succeeded()) << clientSend.Message();
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds(5),
            [&] { return serverReceived; }));
        EXPECT_EQ(serverMessage, "request");
    }

    const auto serverSend =
        server->SendAsync(executor, clientId, "response").Get();
    ASSERT_TRUE(serverSend.Succeeded()) << serverSend.Message();
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds(5),
            [&] { return clientReceived; }));
        EXPECT_EQ(clientMessage, "response");
    }

    const std::string binaryData("\0winux", 6);
    const auto binarySend = client->SendAsync(executor, binaryData, true).Get();
    ASSERT_TRUE(binarySend.Succeeded()) << binarySend.Message();
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds(5),
            [&] { return binaryReceived; }));
        EXPECT_EQ(binaryMessage, binaryData);
    }

    const auto broadcast = server->BroadcastAsync(executor, "broadcast").Get();
    ASSERT_TRUE(broadcast.Succeeded()) << broadcast.Message();
    EXPECT_EQ(broadcast.Value(), 1);
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds(5),
            [&] { return clientReceiveCount == 2; }));
        EXPECT_EQ(clientMessage, "broadcast");
    }

    EXPECT_TRUE(client->StopAsync(executor).Get().Succeeded());
    EXPECT_TRUE(server->StopAsync(executor).Get().Succeeded());
}

TEST(WebSocketTests, EchoesTextThroughPublicWebSocketServer)
{
    auto& webSocket = Winux::Testing::Get<Winux::WebSocket>();
    Winux::Core::Threading::BackgroundExecutor executor(1);
    Winux::WebSocketClientOptions options;
    options.url = "wss://ws.postman-echo.com/raw";
    options.handshakeTimeout = std::chrono::seconds(15);
    options.headers.emplace("X-Winux-Test", "websocket");
    auto clientResult = webSocket.CreateClient(std::move(options));
    ASSERT_TRUE(clientResult.Succeeded()) << clientResult.Message();
    auto client = std::move(clientResult).Value();

    std::mutex mutex;
    std::condition_variable condition;
    bool opened = false;
    bool echoed = false;
    std::string error;
    std::string message;
    client->SetHandler(
        [&](const Winux::WebSocketEvent& event)
        {
            std::lock_guard lock(mutex);
            if (event.type == Winux::WebSocketEventType::Open)
            {
                opened = true;
            }
            else if (event.type == Winux::WebSocketEventType::Error)
            {
                error = event.error;
            }
            else if (event.type == Winux::WebSocketEventType::Message)
            {
                echoed = true;
                message = event.data;
            }
            condition.notify_all();
        });

    const auto start = client->StartAsync(executor).Get();
    ASSERT_TRUE(start.Succeeded()) << start.Message();
    {
        std::unique_lock lock(mutex);
        const bool connectionEventReceived = condition.wait_for(
            lock,
            std::chrono::seconds(20),
            [&] { return opened || !error.empty(); });
        if (!connectionEventReceived || !opened)
        {
            GTEST_SKIP() << "Public WebSocket endpoint is unreachable: " << error;
        }
    }

    const auto send = client->SendAsync(executor, "winux-websocket-echo").Get();
    ASSERT_TRUE(send.Succeeded()) << send.Message();
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds(20),
            [&] { return echoed || !error.empty(); })) << error;
        ASSERT_TRUE(echoed) << error;
        EXPECT_EQ(message, "winux-websocket-echo");
    }

    const auto stop = client->StopAsync(executor).Get();
    EXPECT_TRUE(stop.Succeeded()) << stop.Message();
}
