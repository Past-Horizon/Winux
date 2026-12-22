#pragma once

#include <Winux/Core/Threading/BackgroundExecutor.h>
#include <Winux/Core/Threading/Task.h>
#include <Winux/Core/Results.h>

#include <chrono>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace Winux::Contracts {

/*
    @summary
    Sends HTTP requests and returns their responses.
*/
class INetwork {
public:
    using Header = std::pair<std::string, std::string>;
    using HeaderList = std::vector<Header>;

    /*
        @summary
        Describes one HTTP request.
    */
    struct Request {
        std::string Method = "GET";
        std::string Url;
        HeaderList Headers;
        std::vector<std::byte> Body;
        std::chrono::milliseconds Timeout{30000};
        bool FollowRedirects = false;
    };

    /*
        @summary
        Contains an HTTP response.
    */
    struct Response {
        long StatusCode = 0;
        HeaderList Headers;
        std::vector<std::byte> Body;
    };

    virtual ~INetwork() = default;

    /*
        @summary
        Schedules one HTTP request on the supplied background executor.

        @param request
        Owned request data, including its method, URL, headers, body, and timeout.

        @param executor
        Executor that runs the request on a worker thread.

        @returns
        A task whose result contains the HTTP response for any received status
        code, or a failure for invalid input or a transport error.
    */
    virtual Core::Threading::Task<Response> SendAsync(
        Request request,
        Core::Threading::BackgroundExecutor& executor);
};

}