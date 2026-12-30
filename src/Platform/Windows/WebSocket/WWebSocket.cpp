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
    if (!networkInitialized)
    {
        return Core::Result<void>::Success();
    }
    if (!ix::uninitNetSystem())
    {
        return Core::Result<void>::Failure(
            "Unable to shut down Winsock for WebSocket support.");
    }

    networkInitialized = false;
    return Core::Result<void>::Success();
}

}
