#pragma once

// A non-owning reference to a callable, for a callback that is only called during the call it is passed to:
// unlike std::function it never copies the callable, so it never allocates. The callable must be an object
// (wrap a plain function in a lambda) and outlive the FunctionRef, as a lambda passed straight to the
// function taking it does. std::function_ref is C++26.

#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace ow::core {

template <class Signature> class FunctionRef;

template <class R, class... Args> class FunctionRef<R(Args...)> {
public:
    template <class F>
        requires(!std::is_same_v<std::remove_cvref_t<F>, FunctionRef> &&
                 !std::is_function_v<std::remove_reference_t<F>> && std::is_invocable_r_v<R, F&, Args...>)
    // Implicit, as std::function's is; only f's address is kept, so it is not forwarded.
    // NOLINTNEXTLINE(*-explicit-constructor,hicpp-explicit-conversions,cppcoreguidelines-missing-std-forward)
    FunctionRef(F&& f) noexcept
        // NOLINTNEXTLINE(*-const-cast) m_call casts back to F's own constness
        : m_object(const_cast<void*>(static_cast<const void*>(std::addressof(f)))),
          m_call([](void* object, Args... args) -> R {
              return std::invoke(*static_cast<std::add_pointer_t<std::remove_reference_t<F>>>(object),
                                 std::forward<Args>(args)...);
          }) {}

    R operator()(Args... args) const { return m_call(m_object, std::forward<Args>(args)...); }

private:
    void* m_object;
    R (*m_call)(void*, Args...);
};

} // namespace ow::core
