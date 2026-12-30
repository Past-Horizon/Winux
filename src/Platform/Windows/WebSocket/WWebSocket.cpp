#include <ixwebsocket/IXNetSystem.h>

#include <Winux/Platform/Windows/Win32.h>

namespace Winux::Platform::Windows {

Core::Result<void> Win32::InitializeServices()
{
    if (networkInitialized)
    {
        return Core::Result<void>::Failure(
            "Windows platform services have already been initialized.");
    }
    if (!ix::initNetSystem())
    {
        return Core::Result<void>::Failure(
            "Unable to initialize Winsock for WebSocket support.");
    }

    networkInitialized = true;
    return Core::Result<void>::Success();
}

Core::Result<void> Win32::ShutdownServices()
{
    std::string shutdownError;
    const auto inputShutdown = ReleaseAll();
    if (inputShutdown.Failed())
    {
        shutdownError = "Unable to release held input: " + inputShutdown.Message();
    }

    if (networkInitialized && !ix::uninitNetSystem())
    {
        if (!shutdownError.empty())
        {
            shutdownError += "; ";
        }
        shutdownError += "Unable to shut down Winsock for WebSocket support.";
    }
    else
    {
        networkInitialized = false;
    }

    if (!shutdownError.empty())
    {
        return Core::Result<void>::Failure(std::move(shutdownError));
    }
    return Core::Result<void>::Success();
}

}
