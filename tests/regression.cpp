// Regression tests for qrcodegen.hpp, built and run on the host. From the
// repository root:
//   g++ -std=c++23 -O2 -Wall -Wextra -Wpedantic -I. tests/regression.cpp -o qr-regression
// and again with -DNDEBUG. With MSVC (checked with VS 2026, cl 19.52), from the
// "x64 Native Tools Command Prompt":
//   cl /nologo /std:c++23 /permissive- /W4 /WX /O2 /EHsc /I. tests\regression.cpp /Fe:qr-regression.exe
// The macro must be defined BEFORE the header is first included.
#define QRCODEGEN_ENABLE_SELF_TESTS
#include "qrcodegen.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>
#include <random>
#include <span>
#include <string_view>
#include <vector>

namespace {
using namespace qrcodegen;

constexpr bool factory_cases() {
    std::array<std::uint8_t, 4> b{};
    b.fill(0xFF);
    const auto n = Segment::makeNumericInto("1234", b);
    // 123 on 10 bits, followed by 4 on 4 bits; the last two bits are zero.
    if (n.numChars != 4 || n.bitLength != 14 || n.data.size() != 2 ||
        b[0] != 0x1E || b[1] != 0xD0 || b[2] != 0xFF) return false;
    b.fill(0xFF);
    const auto a = Segment::makeAlphanumericInto("AB", b);
    // 10*45+11 = 461, on 11 bits.
    if (a.bitLength != 11 || a.data.size() != 2 ||
        b[0] != 0x39 || b[1] != 0xA0 || b[2] != 0xFF) return false;
    b.fill(0xFF);
    const auto odd = Segment::makeAlphanumericInto("A", b);
    if (odd.bitLength != 6 || b[0] != 0x28 || b[1] != 0xFF) return false;
    b.fill(0xFF);
    const auto empty = Segment::makeNumericInto("", b);
    if (empty.bitLength != 0 || !empty.data.empty() || b[0] != 0xFF) return false;
    constexpr std::array<long, 6> values{127, 128, 16383, 16384, 999999, 0};
    constexpr std::array<int, 6> lengths{8, 16, 16, 24, 24, 8};
    constexpr std::array<std::array<std::uint8_t, 3>, 6> expected{{
        {0x7F, 0, 0}, {0x80, 0x80, 0}, {0xBF, 0xFF, 0},
        {0xC0, 0x40, 0}, {0xCF, 0x42, 0x3F}, {0, 0, 0}
    }};
    for (std::size_t i = 0; i < values.size(); ++i) {
        b.fill(0xFF);
        const auto e = Segment::makeEciInto(values[i], b);
        if (e.bitLength != lengths[i] || b[3] != 0xFF) return false;
        for (std::size_t j = 0; j < 3; ++j)
            if (b[j] != expected[i][j]) return false;
    }
    return true;
}
static_assert(factory_cases());

bool compare_paths(std::string_view text, Ecc ecc, Mask mask, bool boost) {
    constexpr auto capacity = buffer_len_for_version(2);
    std::array<std::uint8_t, capacity> a{}, t{}, b{}, u{}, payload{};
    a.fill(0xA5); t.fill(0xFF); b.fill(0xA5); u.fill(0xFF);
    const auto direct = QrCode::encodeText(text, a, t, ecc, 1, 2, mask, boost);
    Segment seg{};
    if (!text.empty()) {
        if (Segment::isNumeric(text)) seg = Segment::makeNumericInto(text, payload);
        else if (Segment::isAlphanumeric(text)) seg = Segment::makeAlphanumericInto(text, payload);
        else seg = Segment::makeBytes(text);
    }
    const std::span<const Segment> segments{&seg, text.empty() ? std::size_t{0} : std::size_t{1}};
    const auto explicit_segments = QrCode::encodeSegmentsAdvanced(segments, b, u, ecc, 1, 2, mask, boost);
    if (!direct || !explicit_segments || direct->size() != explicit_segments->size()) return false;
    std::array<std::uint8_t, capacity> f{}, g{};
    const auto fast = QrCode::encodeText<Variant::fast>(text, f, g, ecc, 1, 2, mask, boost);
    if (!fast || fast->mask() != direct->mask() || !std::ranges::equal(fast->data(), direct->data())) return false;
    const auto x = direct->data(), y = explicit_segments->data();
    return x.size() == y.size() && std::ranges::equal(x, y);
}

constexpr bool constexpr_paths() {
    constexpr auto cap = buffer_len_for_version(1);
    for (std::string_view text : {"", "1234", "AB"}) {
        std::array<std::uint8_t, cap> b{}, t{};
        const auto qr = QrCode::encodeText(text, b, t, Ecc::low, 1, 1, Mask::m0, false);
        if (!qr || qr->size() != 21) return false;
    }
    return true;
}
static_assert(constexpr_paths());

// makeBytes beyond 4095 bytes: the segment is returned, but the encoding rejects it
// with DataCapacityExceeded (even with NDEBUG). Checked at compile time and at run time.
constexpr bool bytes_too_long() {
    std::array<std::uint8_t, 4096> data{};
    std::array<std::uint8_t, buffer_len_max> out{}, temp{};
    const auto big = Segment::makeBytes(data);
    const auto r = QrCode::encodeSegments({&big, 1}, out, temp, Ecc::low);
    return !r && r.error() == EncodeError::DataCapacityExceeded;
}
static_assert(bytes_too_long());

// The byte-mode maximum, 2953 bytes, still fits (version 40, ECC low). Run time only:
// at compile time a version 40 exceeds MSVC's step limit.
bool bytes_max_fits() {
    std::array<std::uint8_t, 2953> data{};
    std::array<std::uint8_t, buffer_len_max> out{}, temp{};
    const auto max = Segment::makeBytes(data);
    const auto ok = QrCode::encodeSegmentsAdvanced({&max, 1}, out, temp, Ecc::low,
                                                   40, 40, Mask::m0, false);
    return ok && ok->size() == 177;
}

// The buffer overlap check (used by the asserts): adjacent ranges pass, ranges that
// overlap by even one byte do not.
bool disjoint_cases() {
    std::array<std::uint8_t, 100> buf{};
    const std::span<std::uint8_t> s{buf};
    return detail::disjoint(s.first(50), s.subspan(50))
        && detail::disjoint(s.subspan(50), s.first(50))
        && !detail::disjoint(s.first(51), s.subspan(50))
        && !detail::disjoint(s.subspan(10, 5), s.subspan(12, 1))
        && detail::disjoint(s.first(0), s);
}
// Text living in the `temp` buffer, at several offsets: numeric and alphanumeric text is
// packed in place, and the QR Code must match the one from an external text.
bool text_in_temp() {
    constexpr auto cap = buffer_len_for_version(4);
    for (std::string_view text : {"12345678", "1234567", "123456", "HELLO WORLD", "HELLO WORLD1", "hello"})
        for (std::size_t offset : {std::size_t{0}, std::size_t{1}, std::size_t{5}, cap - text.size()}) {
            std::array<std::uint8_t, cap> a{}, t{}, b{}, u{};
            b.fill(0xA5); u.fill(0xFF);
            for (std::size_t i = 0; i < text.size(); ++i)
                u[offset + i] = static_cast<std::uint8_t>(text[i]);
            const std::string_view inside{reinterpret_cast<const char*>(u.data()) + offset, text.size()};
            const auto x = QrCode::encodeText(text, a, t, Ecc::low, 1, 4);
            const auto y = QrCode::encodeText(inside, b, u, Ecc::low, 1, 4);
            if (!x || !y || !std::ranges::equal(x->data(), y->data())) return false;
        }
    return true;
}

// version(), ecc() and mask() return the actual values: "1234" fits version 1 even with
// ECC high, so boostEcl raises the level.
constexpr bool accessors() {
    std::array<std::uint8_t, buffer_len_for_version(2)> b{}, t{};
    const auto boosted = QrCode::encodeText("1234", b, t, Ecc::low, 1, 2, Mask::m5, true);
    if (!boosted || boosted->version() != 1 || boosted->ecc() != Ecc::high || boosted->mask() != Mask::m5)
        return false;
    const auto plain = QrCode::encodeText("1234", b, t, Ecc::medium, 2, 2, Mask::m0, false);
    return plain && plain->version() == 2 && plain->ecc() == Ecc::medium && plain->mask() == Mask::m0;
}
static_assert(accessors());
} // namespace

// Penalty of the two variants on purpose-built bitmaps (not real QR Codes): runs and
// finder-like patterns of every size, by row and by column, also across the border and with
// one wrong length. Real QR Codes hardly contain any with unit >= 2.
namespace qrcodegen {
struct QrCodeTestAccess {
    static bool same_penalty() {
        std::mt19937 rng{20261228};
        const auto pick = [&](int lo, int hi) { return lo + static_cast<int>(rng() % static_cast<unsigned>(hi - lo + 1)); };
        std::vector<std::uint8_t> bits(buffer_len_max);
        for (int c = 0; c < 20000; ++c) {
            const int version = c % 4 != 0 ? pick(1, 8) : pick(1, 40), sz = version * 4 + 17;
            const auto used = std::span{bits}.first(buffer_len_for_version(version));
            std::ranges::fill(used, std::uint8_t{0});
            used[0] = static_cast<std::uint8_t>(sz);
            const bool columns = pick(0, 1) != 0;
            const int maxUnit = std::max(1, pick(0, 1) != 0 ? 3 : sz / 9);
            for (int line = 0; line < sz; ++line) {
                int pos = 0;
                const auto run = [&](int length, bool dark) {
                    for (; length > 0 && pos < sz; --length, ++pos) {
                        const auto i = static_cast<std::size_t>(columns ? pos * sz + line : line * sz + pos);
                        if (dark) used[(i >> 3) + 1] |= static_cast<std::uint8_t>(1u << (i & 7u));
                    }
                };
                while (pos < sz) {
                    if (pick(0, 3) == 0) {
                        const int u = pick(1, maxUnit);
                        std::array<int, 7> lengths{u * pick(3, 5), u, u, 3 * u, u, u, u * pick(3, 5)};
                        if (pick(0, 7) == 0) ++lengths[static_cast<std::size_t>(pick(0, 6))];
                        for (std::size_t i = 0; i < lengths.size(); ++i) run(lengths[i], i % 2 != 0);
                    }
                    run(pick(1, 9), true);
                    run(pick(1, 3), false);
                }
            }
            const QrCode qr{used};
            constexpr long none = std::numeric_limits<long>::max();
            const long full = qr.getPenaltyScore(none);
            if (qr.getPenaltyScoreFast(none) != full) return false;
            // With a limit, the two variants must reject the same masks.
            const long limit = 1 + static_cast<long>(rng() % static_cast<unsigned long>(full + 50));
            if ((qr.getPenaltyScore(limit) >= limit) != (qr.getPenaltyScoreFast(limit) >= limit)) return false;
        }
        return true;
    }
};
} // namespace qrcodegen

int main() {
    if (!qrcodegen::QrCodeTestAccess::same_penalty()) {
        std::fputs("The compact and fast variants give different penalties\n", stderr);
        return 1;
    }
    if (!text_in_temp() || !accessors()) {
        std::fputs("Text inside temp, or version/ecc/mask: wrong result\n", stderr);
        return 1;
    }
    if (!factory_cases() || !bytes_too_long() || !bytes_max_fits()) {
        std::fputs("Byte-mode segments at the limit: wrong result\n", stderr);
        return 1;
    }
    if (!disjoint_cases()) {
        std::fputs("Buffer overlap check is wrong\n", stderr);
        return 1;
    }
    constexpr char binary_text[]{'a', '\0', static_cast<char>(0xFF)};
    constexpr std::array<std::string_view, 6> text_cases{
        "", "1234", "AB", "hello", "123456789012345", "HELLO WORLD"
    };
    for (int e = 0; e < 4; ++e)
        for (int m = -1; m < 8; ++m)
            for (bool boost : {false, true}) {
                for (auto text : text_cases)
                    if (!compare_paths(text, static_cast<Ecc>(e), static_cast<Mask>(m), boost)) {
                        std::fputs("encodeText / explicit segments comparison failed\n", stderr);
                        return 1;
                    }
                if (!compare_paths(std::string_view{binary_text, sizeof binary_text},
                                   static_cast<Ecc>(e), static_cast<Mask>(m), boost)) return 1;
            }
    std::puts("Regression tests passed");
}
