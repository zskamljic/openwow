/// @file client_qsort_test.cpp
/// The client's qsort (orig: _qsort 0x0040BE50, shortsort 0x0040BDC0; T-0617): sorted output, and the order of
/// equal elements its algorithm gives.
#include "ow/core/client_qsort.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

using Item = std::pair<int, char>; // key, tag
int byKey(const Item& a, const Item& b) {
    return static_cast<int>(a.first > b.first) - static_cast<int>(a.first < b.first);
}

std::string tags(const std::vector<Item>& items) {
    std::string out;
    for (const auto& [key, tag] : items) {
        out += tag;
    }
    return out;
}

} // namespace

// shortsort by hand for three equal keys a b c: hi = 2, the max stays at 0 (no element compares greater), swap 0
// and 2: c b a; hi = 1, max 0, swap 0 and 1: b c a.
TEST_CASE("client qsort: shortsort moves the first of equal maxima to the end") {
    std::vector<Item> items{{1, 'a'}, {1, 'b'}, {1, 'c'}};
    ow::core::clientQsort(std::span{items}, byKey);
    CHECK(tags(items) == "bca");

    std::vector<Item> mixed{{2, 'a'}, {1, 'b'}, {2, 'c'}, {0, 'd'}};
    // hi 3: the max stays a (c is only equal), swap a and d: d b c a; hi 2: d, then b, then c is the max, already at
    // hi; hi 1: b is the max, at hi. Result d b c a.
    ow::core::clientQsort(std::span{mixed}, byKey);
    CHECK(tags(mixed) == "dbca");
}

TEST_CASE("client qsort: larger arrays come out sorted, every element kept") {
    std::mt19937 rng(12340); // NOLINT(bugprone-random-generator-seed,cert-msc32-c,cert-msc51-cpp) a repeatable sequence
    for (const int size : {9, 10, 17, 33, 100, 1000}) {
        for (const int keys : {2, 5, 1000}) {
            std::vector<Item> items;
            items.reserve(static_cast<std::size_t>(size));
            for (int i = 0; i < size; ++i) {
                items.emplace_back(static_cast<int>(rng() % static_cast<unsigned>(keys)),
                                   static_cast<char>('a' + (i % 26)));
            }
            auto expected = items;
            ow::core::clientQsort(std::span{items}, byKey);
            CHECK(std::ranges::is_sorted(items, {}, &Item::first));
            std::ranges::sort(items);
            std::ranges::sort(expected);
            CHECK(items == expected);
        }
    }
    std::vector<Item> one{{1, 'a'}};
    ow::core::clientQsort(std::span{one}, byKey);
    CHECK(tags(one) == "a");
}
