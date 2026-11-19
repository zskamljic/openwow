#include "ow/core/function_ref.hpp"

#include <doctest/doctest.h>

#include <string>

using ow::core::FunctionRef;

namespace {

int twice(FunctionRef<int(int)> f, int x) { return f(f(x)); }

int addOne(int x) { return x + 1; }

} // namespace

TEST_CASE("FunctionRef calls the callable it refers to, with its state") {
    int calls = 0;
    CHECK(twice(
              [&](int x) {
                  ++calls;
                  return x * 3;
              },
              2) == 18);
    CHECK(calls == 2);
    CHECK(twice([](int x) { return addOne(x); }, 5) == 7);
    const auto constant = [](int) { return 4; };
    CHECK(twice(constant, 0) == 4);
}

TEST_CASE("FunctionRef passes move-only and reference arguments through") {
    std::string seen;
    // Name the callable: FunctionRef stores its address, so a temporary lambda bound straight to
    // `take` would dangle after this statement (release builds compile the call to int3).
    auto setter = [&](std::string&& s) { seen = std::move(s); };
    const FunctionRef<void(std::string&&)> take(setter);
    take(std::string("moved"));
    CHECK(seen == "moved");
}
