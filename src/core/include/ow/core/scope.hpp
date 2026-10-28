#pragma once

// Runs a callable when the scope it was made in ends, however it ends (a return, an early exit): for undoing
// a temporary change that has no owner of its own to undo it, such as state lent to another object for one
// call. std::scope_exit is still only in the Library Fundamentals TS.

#include <utility>

namespace ow::core {

template <class F> class [[nodiscard]] ScopeExit {
public:
    explicit ScopeExit(F onExit) : m_onExit(std::move(onExit)) {}
    ~ScopeExit() { m_onExit(); }

    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete;
    ScopeExit(ScopeExit&&) = delete;
    ScopeExit& operator=(ScopeExit&&) = delete;

private:
    F m_onExit;
};

} // namespace ow::core
