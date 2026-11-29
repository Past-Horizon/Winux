#pragma once

#include <memory>

namespace Winux::Core::Threading {

class CancellationToken
{
public:
    CancellationToken() noexcept = default;

    bool IsCancellationRequested() const noexcept;

private:
    struct State;
    explicit CancellationToken(std::shared_ptr<State> state) noexcept;

    std::shared_ptr<State> m_state;
    friend class CancellationSource;
};

class CancellationSource
{
public:
    CancellationSource();

    CancellationToken GetToken() const noexcept;
    bool IsCancellationRequested() const noexcept;
    bool RequestCancellation() noexcept;

private:
    std::shared_ptr<CancellationToken::State> m_state;
};

}
