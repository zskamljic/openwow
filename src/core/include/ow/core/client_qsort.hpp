#pragma once
/// @file client_qsort.hpp
/// The client's qsort (orig: _qsort @ 0x0040BE50 and shortsort @ 0x0040BDC0, the Visual Studio 2005 CRT's), for
/// the lists whose order the scripts can see. It is not stable: elements the comparator calls equal end up in an
/// order that depends on the algorithm, and the client's lists show that order (the skill frame's hidden lines,
/// docs/re/skills.md). std::sort would give another.

#include <array>
#include <cstddef>
#include <span>
#include <tuple>
#include <utility>

namespace ow::core {

namespace detail {

/// One partition step's state: the range, the pivot's index (it moves when swapped) and the two scan indices.
template <typename T, typename Compare> struct ClientQsort {
    std::span<T> a;
    Compare& cmp;

    T& at(std::ptrdiff_t i) { return a[static_cast<std::size_t>(i)]; }
    int compare(std::ptrdiff_t x, std::ptrdiff_t y) { return cmp(at(x), at(y)); }

    /// shortsort (0x0040BDC0): for lo..hi inclusive, the largest (the first of equals) swapped to the end,
    /// repeatedly.
    void shortSort(std::ptrdiff_t lo, std::ptrdiff_t hi) {
        for (; lo < hi; --hi) {
            std::ptrdiff_t max = lo;
            for (std::ptrdiff_t p = lo + 1; p <= hi; ++p) {
                max = compare(p, max) > 0 ? p : max;
            }
            if (max != hi) {
                std::swap(at(max), at(hi));
            }
        }
    }

    /// The median of lo, mid and hi into mid (three compare-and-swaps).
    void medianOfThree(std::ptrdiff_t lo, std::ptrdiff_t mid, std::ptrdiff_t hi) {
        for (const auto& [x, y] : {std::pair{lo, mid}, std::pair{lo, hi}, std::pair{mid, hi}}) {
            if (compare(x, y) > 0) {
                std::swap(at(x), at(y));
            }
        }
    }

    /// The left scan: up past elements <= the pivot; reaching the pivot, on past it up to hi.
    std::ptrdiff_t scanUp(std::ptrdiff_t l, std::ptrdiff_t mid, std::ptrdiff_t hi) {
        if (l < mid) {
            ++l;
            while (l < mid && compare(l, mid) <= 0) {
                ++l;
            }
            if (l < mid) {
                return l; // stopped at an element above the pivot
            }
        }
        ++l;
        while (l <= hi && compare(l, mid) <= 0) {
            ++l;
        }
        return l;
    }

    /// The right scan: down past elements above the pivot, not below it.
    std::ptrdiff_t scanDown(std::ptrdiff_t h, std::ptrdiff_t mid) {
        --h;
        while (h > mid && compare(h, mid) > 0) {
            --h;
        }
        return h;
    }

    /// After the scans crossed: down from h + 1 past elements equal to the pivot (to the pivot, then on to lo), so
    /// they are not sorted again.
    std::ptrdiff_t skipEquals(std::ptrdiff_t h, std::ptrdiff_t mid, std::ptrdiff_t lo) {
        ++h;
        if (h > mid) {
            --h;
            while (h > mid && compare(h, mid) == 0) {
                --h;
            }
            if (h > mid) {
                return h;
            }
        }
        --h;
        while (h > lo && compare(h, mid) == 0) {
            --h;
        }
        return h;
    }

    /// Partition lo..hi around the median of three; the ends of the two sides left to sort (lo..h and l..hi).
    std::pair<std::ptrdiff_t, std::ptrdiff_t> partition(std::ptrdiff_t lo, std::ptrdiff_t hi) {
        std::ptrdiff_t mid = lo + ((hi - lo + 1) / 2);
        medianOfThree(lo, mid, hi);
        std::ptrdiff_t l = lo;
        std::ptrdiff_t h = hi;
        for (;;) {
            l = scanUp(l, mid, hi);
            h = scanDown(h, mid);
            if (h < l) {
                break;
            }
            if (l != h) {
                std::swap(at(l), at(h));
            }
            mid = mid == h ? l : mid;
        }
        return {skipEquals(h, mid, lo), l};
    }
};

} // namespace detail

/// Sort `a` as the client's qsort does; `cmp(x, y)` returns <0, 0 or >0 like the client's comparators.
template <typename T, typename Compare> void clientQsort(std::span<T> a, Compare cmp) {
    constexpr std::ptrdiff_t kCutoff = 8; // shortsort for 8 elements or fewer
    if (a.size() < 2) {
        return;
    }
    detail::ClientQsort<T, Compare> sort{.a = a, .cmp = cmp};
    // The client's two 30-entry stacks of pending sides; the larger side is pushed, so 30 is enough.
    std::array<std::pair<std::ptrdiff_t, std::ptrdiff_t>, 30> stack{};
    std::size_t depth = 0;
    std::ptrdiff_t lo = 0;
    std::ptrdiff_t hi = static_cast<std::ptrdiff_t>(a.size()) - 1;
    for (;;) {
        bool next = false; // go on with a side of this partition, else pop
        if (hi - lo + 1 <= kCutoff) {
            sort.shortSort(lo, hi);
        } else {
            const auto [h, l] = sort.partition(lo, hi);
            // Push the larger side, go on with the smaller.
            const bool leftSmaller = h - lo < hi - l;
            const auto pushed = leftSmaller ? std::pair{l, hi} : std::pair{lo, h};
            if (pushed.first < pushed.second && depth < stack.size()) {
                stack.at(depth++) = pushed;
            }
            const auto kept = leftSmaller ? std::pair{lo, h} : std::pair{l, hi};
            next = kept.first < kept.second;
            std::tie(lo, hi) = next ? kept : std::pair{lo, hi};
        }
        if (!next) {
            if (depth == 0) {
                return;
            }
            std::tie(lo, hi) = stack.at(--depth);
        }
    }
}

} // namespace ow::core
