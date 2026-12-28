// Differential test of qrcodegen.hpp against Project Nayuki's original C++ library. It
// completes vs_nayuki.cpp (C library, one segment per symbol) with random symbols made of
// 0 to 5 segments of every mode (numeric, alphanumeric, byte, kanji, ECI): same outcome,
// same version, error correction level, mask and same modules, outer border included.
// At the end it measures the average time per encoding with automatic mask selection.
//
// Needs qrcodegen.hpp and qrcodegen.cpp from https://github.com/nayuki/QR-Code-generator
// (folder cpp/), copied into tests/nayuki_cpp/. The two libraries use the same namespace:
// here the original is compiled with its name changed to `nayuki`. From the repository
// root, in the "x64 Native Tools Command Prompt":
//   cl /nologo /c /std:c++23 /O2 /DNDEBUG /EHsc /Dqrcodegen=nayuki tests\nayuki_cpp\qrcodegen.cpp /Fo:qrcodegen_cpp.obj
//   cl /nologo /std:c++23 /permissive- /W4 /WX /O2 /DNDEBUG /EHsc /I. tests\vs_nayuki_cpp.cpp qrcodegen_cpp.obj /Fe:qr-vs-nayuki-cpp.exe
// With GCC (C++23):
//   g++ -std=c++23 -O2 -DNDEBUG -Dqrcodegen=nayuki -c tests/nayuki_cpp/qrcodegen.cpp -o qrcodegen_cpp.o
//   g++ -std=c++23 -O2 -DNDEBUG -Wall -Wextra -I. tests/vs_nayuki_cpp.cpp qrcodegen_cpp.o -o qr-vs-nayuki-cpp
// For the module comparison a build without NDEBUG (asserts enabled) is useful too.
// Exits with 0 when every case matches.
#include "qrcodegen.hpp"

#define qrcodegen nayuki
#include "nayuki_cpp/qrcodegen.hpp"
#undef qrcodegen

#include <chrono>
#include <cstdio>
#include <optional>
#include <random>
#include <string>
#include <tuple>
#include <vector>

namespace {
namespace ours = qrcodegen;

std::vector<std::uint8_t> out(ours::buffer_len_max), temp(ours::buffer_len_max);
// Fixed seed and no std::uniform_int_distribution: the same cases with every compiler.
std::mt19937 rng{20261228};
int pick(int lo, int hi) { return lo + static_cast<int>(rng() % static_cast<unsigned>(hi - lo + 1)); }

struct Segments {
    std::vector<nayuki::QrSegment> theirs;
    std::vector<ours::Segment> mine;
    std::vector<std::vector<std::uint8_t>> storage;
};

Segments random_segments() {
    using NMode = nayuki::QrSegment::Mode;
    static const std::string charset = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
    const int count = pick(0, 9) == 0 ? 0 : pick(1, 5);
    const int scale = std::array{25, 25, 200, 1200}[static_cast<std::size_t>(pick(0, 3))];
    Segments s;
    s.storage.resize(static_cast<std::size_t>(count));
    for (auto& buf : s.storage) {
        int len = pick(0, scale);
        std::string text;
        switch (pick(0, 4)) {
            case 0:
                for (int i = 0; i < len; ++i) text += static_cast<char>('0' + pick(0, 9));
                buf.assign(*ours::Segment::calcBufferSize(ours::Mode::numeric, text.size()), 0xA5);
                s.theirs.push_back(nayuki::QrSegment::makeNumeric(text.c_str()));
                s.mine.push_back(ours::Segment::makeNumericInto(text, buf));
                break;
            case 1:
                for (int i = 0; i < len; ++i) text += charset[static_cast<std::size_t>(pick(0, 44))];
                buf.assign(*ours::Segment::calcBufferSize(ours::Mode::alphanumeric, text.size()), 0x5A);
                s.theirs.push_back(nayuki::QrSegment::makeAlphanumeric(text.c_str()));
                s.mine.push_back(ours::Segment::makeAlphanumericInto(text, buf));
                break;
            case 2:
                for (int i = 0; i < len; ++i) buf.push_back(static_cast<std::uint8_t>(pick(0, 255)));
                s.theirs.push_back(nayuki::QrSegment::makeBytes(buf));
                s.mine.push_back(ours::Segment::makeBytes(std::span<const std::uint8_t>{buf}));
                break;
            case 3: {
                // Neither library has a kanji factory: 13 random bits per character.
                len /= 2;
                std::vector<bool> bits(static_cast<std::size_t>(len) * 13);
                buf.assign((bits.size() + 7) / 8, 0);
                for (std::size_t i = 0; i < bits.size(); ++i) {
                    const int bit = pick(0, 1);
                    bits[i] = bit != 0;
                    buf[i / 8] = static_cast<std::uint8_t>(buf[i / 8] | bit << (7 - i % 8));
                }
                s.theirs.emplace_back(NMode::KANJI, len, bits);
                s.mine.push_back(ours::Segment{ours::Mode::kanji, len, len * 13, buf});
                break;
            }
            default: {
                const long value = pick(0, std::array{127, 16383, 999999}[static_cast<std::size_t>(pick(0, 2))]);
                buf.assign(3, 0xFF);
                s.theirs.push_back(nayuki::QrSegment::makeEci(value));
                s.mine.push_back(ours::Segment::makeEciInto(value, buf));
            }
        }
    }
    return s;
}

bool same(const std::optional<nayuki::QrCode>& n,
          const std::expected<ours::QrCode, ours::EncodeError>& h) {
    if (!n || !h) return !n && !h;
    if (h->size() != n->getSize() || h->version() != n->getVersion()
        || static_cast<int>(h->ecc()) != static_cast<int>(n->getErrorCorrectionLevel())
        || static_cast<int>(h->mask()) != n->getMask()) return false;
    for (int y = -1; y <= h->size(); ++y)
        for (int x = -1; x <= h->size(); ++x)
            if ((*h)[x, y] != n->getModule(x, y)) return false;
    return true;
}

template <class F>
double ms_per_encoding(F f, int repetitions) {
    f();
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < repetitions; ++i) f();
    const std::chrono::duration<double, std::milli> dt = std::chrono::steady_clock::now() - t0;
    return dt.count() / repetitions;
}

}  // namespace

int main() {
    int mismatches = 0, multi = 0, rejected = 0;
    constexpr int kCases = 3000;
    for (int c = 0; c < kCases; ++c) {
        const Segments s = random_segments();
        multi += s.mine.size() > 1;
        const bool all = pick(0, 1) != 0;
        const int vmin = all ? 1 : pick(1, 40), vmax = all ? 40 : pick(vmin, 40);
        const int e = pick(0, 3), m = pick(0, 1) != 0 ? -1 : pick(0, 7);
        const bool boost = pick(0, 1) != 0;
        std::optional<nayuki::QrCode> n;
        try {
            n = nayuki::QrCode::encodeSegments(s.theirs, static_cast<nayuki::QrCode::Ecc>(e), vmin, vmax, m, boost);
        } catch (const nayuki::data_too_long&) {
            ++rejected;
        }
        const auto run = [&]<ours::Variant V>() {
            for (auto* v : {&out, &temp})
                for (auto& b : *v) b = static_cast<std::uint8_t>(rng());
            return same(n, ours::QrCode::encodeSegmentsAdvanced<V>(s.mine, out, temp, static_cast<ours::Ecc>(e),
                                                                   vmin, vmax, static_cast<ours::Mask>(m), boost));
        };
        const bool ok = run.template operator()<ours::Variant::compact>()
                        && run.template operator()<ours::Variant::fast>();
        if (!ok && ++mismatches <= 20)
            std::printf("MISMATCH %d: segments=%zu ecc=%d mask=%d boost=%d versions=%d..%d\n",
                        c, s.mine.size(), e, m, boost ? 1 : 0, vmin, vmax);
    }
    std::printf("cases: %d (multi-segment %d, too long %d), mismatches: %d\n", kCases, multi, rejected, mismatches);

    const std::string url = "http://192.168.0.193/setup?t=ABCDEF0123456789";
    const std::string v40 = [] {
        std::string t;
        for (int i = 0; i < 2953; ++i) t += static_cast<char>('a' + (i * 13) % 26);
        return t;
    }();
    for (const auto& [name, s, reps] : {std::tuple{"setup URL", &url, 3000}, std::tuple{"version 40", &v40, 80}}) {
        const double tn = ms_per_encoding([&] {
            (void)nayuki::QrCode::encodeText(s->c_str(), nayuki::QrCode::Ecc::LOW);
        }, reps);
        const double th = ms_per_encoding([&] {
            (void)ours::QrCode::encodeText<ours::Variant::compact>(*s, out, temp, ours::Ecc::low);
        }, reps);
        const double tf = ms_per_encoding([&] {
            (void)ours::QrCode::encodeText<ours::Variant::fast>(*s, out, temp, ours::Ecc::low);
        }, reps * 3);
        std::printf("%-12s C++ library %.3f ms, compact %.3f ms (%.1fx), fast %.3f ms (%.1fx)\n",
                    name, tn, th, tn / th, tf, tn / tf);
    }
    return mismatches == 0 ? 0 : 1;
}
