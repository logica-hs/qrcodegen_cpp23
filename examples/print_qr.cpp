// Minimal example: encode a text and print the QR Code on the terminal.
// From the repository root:
//   g++ -std=c++23 -O2 -I. examples/print_qr.cpp -o print_qr
//   cl /nologo /std:c++23 /O2 /EHsc /I. examples\print_qr.cpp /Fe:print_qr.exe
#include "qrcodegen.hpp"

#include <array>
#include <cstdio>

int main() {
    using namespace qrcodegen;

    // Buffers sized for the largest version we allow (here 10). They can be static
    // and reused for every encoding: no heap is ever used.
    constexpr int kMaxVersion = 10;
    std::array<std::uint8_t, buffer_len_for_version(kMaxVersion)> out{}, temp{};

    const auto qr = QrCode::encodeText("https://www.nayuki.io/page/qr-code-generator-library",
                                       out, temp, Ecc::medium, version_min, kMaxVersion);
    if (!qr) {
        std::puts("the text does not fit in a version-10 symbol");
        return 1;
    }

    // qr is a view over `out`: keep `out` alive and untouched while using it.
    const int border = 2;
    for (int y = -border; y < qr->size() + border; ++y) {
        for (int x = -border; x < qr->size() + border; ++x)
            std::fputs((*qr)[x, y] ? "##" : "  ", stdout);  // outside the symbol: light
        std::putchar('\n');
    }
}
