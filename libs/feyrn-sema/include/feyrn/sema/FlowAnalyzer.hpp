#pragma once

#include "feyrn/frontend/Ast.hpp"
#include "feyrn/sema/SemaContext.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace feyrn::sema {

enum class TriBool : uint8_t {
    Unknown,
    AlwaysTrue,
    AlwaysFalse
};

enum class NullState : uint8_t {
    Bottom,
    DefinitelyNull,
    DefinitelyNonNull,
    MaybeNull
};

/// Closed integer interval [lo, hi] with saturation at INT64_MIN / INT64_MAX.
/// An empty interval (bottom) is represented by lo > hi.
struct IntInterval {
    int64_t lo = std::numeric_limits<int64_t>::min();
    int64_t hi = std::numeric_limits<int64_t>::max();

    static constexpr int64_t kMin = std::numeric_limits<int64_t>::min();
    static constexpr int64_t kMax = std::numeric_limits<int64_t>::max();

    static constexpr IntInterval top() noexcept { return IntInterval{kMin, kMax}; }
    static constexpr IntInterval bottom() noexcept { return IntInterval{1, 0}; }
    static constexpr IntInterval exact(int64_t v) noexcept { return IntInterval{v, v}; }
    static constexpr IntInterval range(int64_t a, int64_t b) noexcept {
        return a <= b ? IntInterval{a, b} : bottom();
    }

    constexpr bool isEmpty() const noexcept { return lo > hi; }
    constexpr bool isTop() const noexcept { return lo == kMin && hi == kMax; }
    constexpr bool isExact() const noexcept { return !isEmpty() && lo == hi; }
    constexpr bool contains(int64_t v) const noexcept { return !isEmpty() && v >= lo && v <= hi; }
    constexpr bool isSubsetOf(const IntInterval& other) const noexcept {
        if (isEmpty()) return true;
        if (other.isEmpty()) return false;
        return lo >= other.lo && hi <= other.hi;
    }

    static IntInterval join(const IntInterval& a, const IntInterval& b) noexcept;
    static IntInterval meet(const IntInterval& a, const IntInterval& b) noexcept;
    static IntInterval add(const IntInterval& a, const IntInterval& b) noexcept;
    static IntInterval sub(const IntInterval& a, const IntInterval& b) noexcept;
    static IntInterval mul(const IntInterval& a, const IntInterval& b) noexcept;
    static IntInterval neg(const IntInterval& a) noexcept;
    static IntInterval mod(const IntInterval& a, const IntInterval& b) noexcept;

    static TriBool evalRel(const IntInterval& lhs, frontend::TokenKind op, const IntInterval& rhs) noexcept;
    static IntInterval refineTrue(const IntInterval& x, frontend::TokenKind op, const IntInterval& rhs) noexcept;
    static IntInterval refineFalse(const IntInterval& x, frontend::TokenKind op, const IntInterval& rhs) noexcept;
};

/// Sorted disjoint union of closed integer intervals, merging adjacent ranges.
class IntervalSet {
public:
    void add(int64_t lo, int64_t hi);
    void add(const IntInterval& iv) {
        if (!iv.isEmpty()) add(iv.lo, iv.hi);
    }
    bool covers(int64_t lo, int64_t hi) const noexcept;
    bool covers(const IntInterval& iv) const noexcept {
        return iv.isEmpty() || covers(iv.lo, iv.hi);
    }
    bool empty() const noexcept { return intervals_.empty(); }
    const std::vector<IntInterval>& ranges() const noexcept { return intervals_; }

private:
    std::vector<IntInterval> intervals_;
};

/// Abstract interpretation pass performing:
/// - Interval arithmetic & relational contradiction/tautology detection
/// - Nullability lattice tracking
/// - Static array-bounds and division-by-zero proofs
/// - Mathematical `when` interval/tuple/enum/union subsumption & exhaustiveness
/// - Dead-code detection after terminating statements
/// - AST-backed Feyrn idiom modernization suggestions
class FlowAnalyzer {
public:
    static void analyze(const std::vector<const frontend::Program*>& programs, SemaContext& ctx);
};

} // namespace feyrn::sema
