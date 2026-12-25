#pragma once

#include <Winux/Core/Results.h>

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Winux::Contracts {

/*
    @summary
    Exposes operating-system identity information.
*/
class ISystem {
public:
    virtual ~ISystem() = default;

    /*
        @summary
        Returns the username of the current user.
    */
    virtual Core::Result<std::wstring> GetUsername() = 0;

    /*
        @summary
        Returns the host name of the current system.
    */
    virtual Core::Result<std::wstring> GetHostName() = 0;

    /*
        @summary
        Reads clipboard data in the requested MIME type.

        @param mime_type
        MIME type identifying the requested clipboard representation.

        @returns
        The clipboard payload, or a failure if it is unavailable or cannot be read.
    */
    virtual Core::Result<std::vector<std::byte>> GetClipboardData(
        std::string_view mime_type) = 0;

    /*
        @summary
        Replaces clipboard contents with the supplied MIME-typed payload.

        @param mime_type
        MIME type identifying the clipboard representation.

        @param data
        Payload bytes to publish.
    */
    virtual Core::Result<void> SetClipboardData(
        std::string_view mime_type,
        std::span<const std::byte> data) = 0;
};

}
