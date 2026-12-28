// Differential test of qrcodegen.hpp against Project Nayuki's C library, used as
// the reference: for every combination of data, error correction level, mask,
// boost and allowed versions, both QR Codes must have the same side and the same
// modules, and must fail in the same cases. Before every encoding the header's
// buffers are dirtied, as happens in firmware that reuses them.
// At the end it measures the average time per encoding with automatic mask
// selection (the numbers in the table at the top of qrcodegen.hpp). For timing,
// give NDEBUG to BOTH sides: the C library with asserts enabled is about 30%
// slower and inflates the ratio.
//
// Needs qrcodegen.c and qrcodegen.h from https://github.com/nayuki/QR-Code-generator
// (folder c/), copied into tests/nayuki/. From the repository root, in the
// "x64 Native Tools Command Prompt":
//   cl /nologo /c /O2 /DNDEBUG /TC tests\nayuki\qrcodegen.c /Fo:qrcodegen_c.obj
//   cl /nologo /std:c++23 /permissive- /W4 /WX /O2 /DNDEBUG /EHsc /I. /Itests\nayuki tests\vs_nayuki.cpp qrcodegen_c.obj /Fe:qr-vs-nayuki.exe
// With GCC (C++23):
//   gcc -O2 -DNDEBUG -c tests/nayuki/qrcodegen.c -o qrcodegen_c.o
//   g++ -std=c++23 -O2 -DNDEBUG -Wall -Wextra -I. -Itests/nayuki tests/vs_nayuki.cpp qrcodegen_c.o -o qr-vs-nayuki
// For the module comparison a build without NDEBUG (asserts enabled) is useful too.
// Exits with 0 when every case matches.
#define QRCODEGEN_ENABLE_SELF_TESTS
#include "qrcodegen.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <tuple>
#include <vector>

extern "C" {
#include "qrcodegen.h"
}

namespace {

std::vector<std::uint8_t> cQr(qrcodegen_BUFFER_LEN_MAX), cTmp(qrcodegen_BUFFER_LEN_MAX);
std::vector<std::uint8_t> hQr(qrcodegen::buffer_len_max), hTmp(qrcodegen::buffer_len_max);
long cases = 0, mismatches = 0;

void dirty() {
    for (auto* v : {&hQr, &hTmp})
        for (std::size_t i = 0; i < v->size(); ++i)
            (*v)[i] = static_cast<std::uint8_t>(cases * 131 + static_cast<long>(i) * 7);
}

bool same(const std::expected<qrcodegen::QrCode, qrcodegen::EncodeError>& h, bool cOk) {
    if (!cOk) return !h.has_value();
    if (!h) return false;
    const int sz = qrcodegen_getSize(cQr.data());
    if (h->size() != sz) return false;
    for (int y = 0; y < sz; ++y)
        for (int x = 0; x < sz; ++x)
            if ((*h)[x, y] != qrcodegen_getModule(cQr.data(), x, y)) return false;
    return true;
}

void report(const char* what, std::size_t len, int e, int m, bool boost, int vmin, int vmax) {
    if (++mismatches <= 20)
        std::printf("MISMATCH %s len=%zu ecc=%d mask=%d boost=%d versions=%d..%d\n",
                    what, len, e, m, boost ? 1 : 0, vmin, vmax);
}

void check_text(const std::string& s, int e, int m, bool boost, int vmin, int vmax) {
    ++cases;
    const bool cOk = qrcodegen_encodeText(s.c_str(), cTmp.data(), cQr.data(),
                                          static_cast<qrcodegen_Ecc>(e), vmin, vmax,
                                          static_cast<qrcodegen_Mask>(m), boost);
    const auto run = [&]<qrcodegen::Variant V>() {
        dirty();
        return same(qrcodegen::QrCode::encodeText<V>(s, hQr, hTmp, static_cast<qrcodegen::Ecc>(e),
                                                 vmin, vmax, static_cast<qrcodegen::Mask>(m), boost), cOk);
    };
    if (!run.template operator()<qrcodegen::Variant::compact>()
        || !run.template operator()<qrcodegen::Variant::fast>()) report("text", s.size(), e, m, boost, vmin, vmax);
}

void check_binary(const std::vector<std::uint8_t>& d, int e, int m, bool boost) {
    ++cases;
    std::ranges::copy(d, cTmp.begin());
    const bool cOk = qrcodegen_encodeBinary(cTmp.data(), d.size(), cQr.data(),
                                            static_cast<qrcodegen_Ecc>(e), 1, 40,
                                            static_cast<qrcodegen_Mask>(m), boost);
    const auto run = [&]<qrcodegen::Variant V>() {
        dirty();
        return same(qrcodegen::QrCode::encodeBinary<V>(d, hQr, hTmp, static_cast<qrcodegen::Ecc>(e),
                                                   1, 40, static_cast<qrcodegen::Mask>(m), boost), cOk);
    };
    if (!run.template operator()<qrcodegen::Variant::compact>()
        || !run.template operator()<qrcodegen::Variant::fast>()) report("binary", d.size(), e, m, boost, 1, 40);
}

template <class F>
double ms_per_encoding(F f, int repetitions) {
    f();  // warm-up
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < repetitions; ++i) f();
    const std::chrono::duration<double, std::milli> dt = std::chrono::steady_clock::now() - t0;
    return dt.count() / repetitions;
}

}  // namespace

int main() {
    std::vector<std::string> texts = {
        "", "0", "12345678", "HELLO WORLD", "hello", "A", "AB", "a\x01\x7f",
        "http://192.168.0.193/setup?t=ABCDEF0123456789", "https://logica-hs.com",
        "WIFI:T:WPA;S:LG62-AP;P:password123;;", "$%*+-./: ABCXYZ0123",
        "Lorem ipsum dolor sit amet, consectetur adipiscing",
        "3141592653589793238462643383279502884197", "\xc3\xa8\xc3\xa0 UTF-8 \xe2\x82\xac",
    };
    // Long inputs: high versions, version boundaries 9/10 and 26/27, maximum
    // capacity and just beyond (7089 digits, 4296 alphanumerics, 2953 bytes at ECC LOW).
    std::string digits, alnum, bytes;
    for (int i = 0; i < 7090; ++i) digits += static_cast<char>('0' + (i * 7) % 10);
    for (int i = 0; i < 4297; ++i) alnum += "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:"[(i * 11) % 45];
    for (int i = 0; i < 2954; ++i) bytes += static_cast<char>('a' + (i * 13) % 26);
    for (std::size_t n : {41u, 42u, 300u, 652u, 1000u, 2000u, 4000u, 7089u, 7090u}) texts.push_back(digits.substr(0, n));
    for (std::size_t n : {25u, 26u, 200u, 500u, 1500u, 4296u, 4297u}) texts.push_back(alnum.substr(0, n));
    for (std::size_t n : {17u, 18u, 100u, 230u, 271u, 1000u, 2953u, 2954u}) texts.push_back(bytes.substr(0, n));

    for (const auto& s : texts)
        for (int e = 0; e < 4; ++e)
            for (int m = -1; m < 8; ++m)
                for (bool boost : {false, true})
                    check_text(s, e, m, boost, 1, 40);

    // Every version forced (minimum = maximum), on three different modes.
    for (const std::string s : {"HELLO WORLD", "12345", "hello"})
        for (int v = 1; v <= 40; ++v)
            for (int e = 0; e < 4; ++e)
                for (int m = -1; m < 8; m += 3)
                    check_text(s, e, m, true, v, v);

    // Binary data, with bytes 00/80/FF and a version-40 block.
    std::vector<std::vector<std::uint8_t>> data = {{}, {0}, {0x80}, {0xFF}, {0, 0x80, 0xFF, 1, 2, 3}};
    std::vector<std::uint8_t> big(2953);
    for (std::size_t i = 0; i < big.size(); ++i) big[i] = static_cast<std::uint8_t>(i * 37);
    data.push_back(big);
    for (const auto& d : data)
        for (int e = 0; e < 4; ++e)
            for (int m = -1; m < 8; ++m)
                for (bool boost : {false, true})
                    check_binary(d, e, m, boost);

    std::printf("cases: %ld, mismatches: %ld\n", cases, mismatches);

    // Timing with automatic mask: a typical URL and a full version-40 symbol.
    const std::string url = "http://192.168.0.193/setup?t=ABCDEF0123456789";
    const std::string v40 = bytes.substr(0, 2953);
    for (const auto& [name, s, reps] : {std::tuple{"setup URL", &url, 5000}, std::tuple{"version 40", &v40, 100}}) {
        const double tc = ms_per_encoding([&] {
            qrcodegen_encodeText(s->c_str(), cTmp.data(), cQr.data(), qrcodegen_Ecc_LOW, 1, 40,
                                 qrcodegen_Mask_AUTO, true);
        }, reps);
        const double th = ms_per_encoding([&] {
            (void)qrcodegen::QrCode::encodeText<qrcodegen::Variant::compact>(*s, hQr, hTmp, qrcodegen::Ecc::low, 1, 40,
                                                qrcodegen::Mask::auto_, true);
        }, reps);
        const double tf = ms_per_encoding([&] {
            (void)qrcodegen::QrCode::encodeText<qrcodegen::Variant::fast>(*s, hQr, hTmp, qrcodegen::Ecc::low, 1, 40,
                                                qrcodegen::Mask::auto_, true);
        }, reps * 3);
        std::printf("%-11s C library %.3f ms, compact %.3f ms (%.1fx), fast %.3f ms (%.1fx)\n",
                    name, tc, th, tc / th, tf, tc / tf);
    }
    return mismatches == 0 ? 0 : 1;
}
