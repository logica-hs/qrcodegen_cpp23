# QR Code generator — C++23 header-only port

A single-header, allocation-free C++23 port of the
[QR Code generator library](https://www.nayuki.io/page/qr-code-generator-library)
by Project Nayuki, written for embedded firmware and usable anywhere.

- **One file**: `qrcodegen.hpp`. No dependencies beyond the C++ standard library.
- **No heap, no I/O, no exceptions**: you pass the buffers, the symbol is written
  into them. Buffers can be static and reused for every encoding.
- **Type-safe API**: `enum class`, `std::span`, `std::expected` for errors.
- **Fully `constexpr`**: a QR Code can be computed by the compiler and stored in
  read-only data — including text in byte mode.
- **Same output as the C library**: checked module by module against Nayuki's C
  implementation on 4,680 cases (see [Verification](#verification)).
- **About 2.5–3.3× faster** than the C library built with the same compiler and
  options (see [Performance](#performance)).

We use it in two places: the firmware of an ESP32-S3 industrial bridge, which
shows a setup QR Code on a small LCD, and DWeb, the companion application
that provisions those bridges, built with GCC on Linux and with MSVC on Windows.

## Requirements

A C++23 compiler with `std::expected`, multidimensional `operator[]` and
`if consteval`. Checked with:

| Compiler | Flags | Result |
|---|---|---|
| GCC 15.2, Linux x86-64 | `-std=c++23 -Wall -Wextra -Wpedantic -Werror`, at `-O1`, `-O2`, `-O3`, `-Os`, with and without `-DNDEBUG` | clean, all tests run and pass |
| GCC 15.2, Linux x86-64 | `-fsanitize=address,undefined` | no reports |
| GCC 15.2, ESP32-S3 (Xtensa) | `-std=gnu++26 -Wall -Wextra -Wpedantic -Werror`, ESP-IDF 6.1 | clean, builds the bridge firmware; compile-time tests pass |
| MSVC 2026 (cl 19.52), x64 | `/std:c++23 /permissive- /W4 /WX`, with and without `/DNDEBUG` | clean, all tests run and pass |

Clang has not been tried yet. A compiler without the required features stops with
a clear `#error`.

## Quick start

```cpp
#include "qrcodegen.hpp"
#include <array>
#include <cstdio>

int main() {
    using namespace qrcodegen;

    // Buffers sized for the largest version you allow (here 10).
    constexpr int kMaxVersion = 10;
    std::array<std::uint8_t, buffer_len_for_version(kMaxVersion)> out{}, temp{};

    const auto qr = QrCode::encodeText("https://www.nayuki.io/page/qr-code-generator-library",
                                       out, temp, Ecc::medium, version_min, kMaxVersion);
    if (!qr) return 1;  // qr.error() == EncodeError::DataCapacityExceeded

    for (int y = -2; y < qr->size() + 2; ++y) {
        for (int x = -2; x < qr->size() + 2; ++x)
            std::fputs((*qr)[x, y] ? "##" : "  ", stdout);  // outside the symbol: light
        std::putchar('\n');
    }
}
```

The same program is in [`examples/print_qr.cpp`](examples/print_qr.cpp).

### At compile time

```cpp
constexpr auto kHelloQr = [] {
    using namespace qrcodegen;
    std::array<std::uint8_t, buffer_len_for_version(1)> out{}, temp{};
    const auto qr = QrCode::encodeText("HELLO WORLD", out, temp, Ecc::low, 1, 1, Mask::m0, false);
    if (!qr) throw "does not fit";  // becomes a compile error
    return out;                     // byte 0 = side, then the modules
}();
static_assert(kHelloQr[0] == 21);
```

Automatic mask selection over large versions may exceed the compiler's default
constexpr step limit; a fixed mask and small versions stay well within it.

## API overview

Everything is in `namespace qrcodegen`.

### Buffers

| Name | Meaning |
|---|---|
| `buffer_len_for_version(n)` | bytes needed for a symbol of version `n` (1..40) |
| `buffer_len_max` | bytes needed for version 40 (3,918) |
| `version_min`, `version_max` | 1 and 40 |

Every encoding function takes two buffers, `out` and `temp`, each at least
`buffer_len_for_version(maxVersion)` bytes, and they must not overlap.
The returned `QrCode` is a lightweight **view over `out`**: keep `out` alive and
do not overwrite it while you use the `QrCode`.

The layout of `out` is the same as the C library's `qrcode[]` buffer: byte 0 holds
the side length (21..177), followed by side × side modules, one bit each, row by
row, least significant bit first.

### Encoding

| Function | Use |
|---|---|
| `QrCode::encodeText(text, out, temp, ecl, minVersion = 1, maxVersion = 40, mask = Mask::auto_, boostEcl = true)` | picks numeric, alphanumeric or byte mode from the content |
| `QrCode::encodeBinary(data, out, temp, ecl, ...)` | raw bytes (`std::span<const std::uint8_t>`) |
| `QrCode::encodeSegments(segs, out, temp, ecl)` | your own list of segments |
| `QrCode::encodeSegmentsAdvanced(segs, out, temp, ecl, minVersion, maxVersion, mask, boostEcl)` | the same, with every option |

All of them return `std::expected<QrCode, EncodeError>`; the only error is
`EncodeError::DataCapacityExceeded`. The smallest version that fits is chosen;
with `boostEcl` the error correction level is raised as long as it still fits.

| Enum | Values |
|---|---|
| `Ecc` | `low` (~7%), `medium` (~15%), `quartile` (~25%), `high` (~30%) |
| `Mask` | `auto_` (choose by penalty score), `m0` … `m7` |
| `Mode` | `numeric`, `alphanumeric`, `byte`, `kanji`, `eci` |

### Reading the symbol

| Member | Returns |
|---|---|
| `qr.size()` | side length in modules (21..177) |
| `qr[x, y]` | `true` for a dark module; `false` outside the symbol |
| `qr.data()` | the bytes of `out` used by this version (layout above) |

### Segments

`Segment` holds `mode`, `numChars`, `bitLength` and a `std::span` over its data.
The factories:

| Factory | Notes |
|---|---|
| `Segment::makeBytes(span)` / `makeBytes(string_view)` | a view over your data, no copy; beyond 4,095 bytes the encoding returns `DataCapacityExceeded` |
| `Segment::makeNumericInto(digits, buf)` | packs the digits into `buf` |
| `Segment::makeAlphanumericInto(text, buf)` | packs the text into `buf` |
| `Segment::makeEciInto(value, buf)` | ECI designator (0..999,999), 3-byte `buf` |
| `Segment::calcBufferSize(mode, chars)` | bytes a `make*Into` buffer needs |
| `Segment::isNumeric(text)`, `isAlphanumeric(text)` | mode checks |

## Contract and limitations

- **Preconditions are checked with `assert`**, not at run time: buffer sizes,
  `1 <= minVersion <= maxVersion <= 40`, ECC and mask in range, `out` and `temp`
  not overlapping, segment data not inside `out` and at least as long as its
  `bitLength`. With `NDEBUG` a violated precondition is undefined behavior.
  `makeNumericInto`, `makeAlphanumericInto` and `makeEciInto` are unchecked in the
  same way (content and buffer size).
- **Lengths are checked even with `NDEBUG`**: `makeBytes` with more than 4,095
  bytes, or a hand-built `Segment` whose `numChars` or `bitLength` is out of range,
  makes the encoding return `DataCapacityExceeded`.
- `encodeText` produces **one segment**, it does not split the text into an
  optimal mix of modes.
- No ECI is added automatically. Text with non-ASCII characters goes out as its
  bytes (UTF-8 in practice, which most readers accept); add an explicit ECI
  segment with `makeEciInto` if you need one.
- `Mode::kanji` exists, but there is no Shift JIS factory.

## Performance

Average time per encoding with automatic mask selection, against Nayuki's C library
built with the same compiler and options — `NDEBUG` on **both** sides — on the
same x64 PC:

| Compiler | Case | C library | This header | Ratio |
|---|---|---|---|---|
| MSVC 2026 `/O2 /DNDEBUG` | setup URL (45 bytes, version 3) | 0.24 ms | 0.09 ms | 2.5–2.7× |
| MSVC 2026 `/O2 /DNDEBUG` | 2953 bytes, version 40 | 9.3 ms | 3.25 ms | 2.8–2.9× |
| GCC 15.2 `-O2 -DNDEBUG` (Linux) | setup URL (45 bytes, version 3) | 0.15 ms | 0.045 ms | 3.2–3.3× |
| GCC 15.2 `-O2 -DNDEBUG` (Linux) | 2953 bytes, version 40 | 6.2 ms | 1.9 ms | 3.2–3.3× |

Times are from one run; the ratio is the range seen over several runs. Building the
C library without `NDEBUG` makes it about 30% slower and inflates the ratio, so
measure both sides with the same flags. Nothing here was measured on a
microcontroller; on other processors the absolute times differ — run
`tests/vs_nayuki.cpp` to measure yours.

Where the gain comes from:

- **mask selection**: the bitmap goes from one mask to the next with a single XOR
  pass (at most 9 passes instead of 17 for apply-and-undo). The pass works on whole
  bytes: the eight masks repeat every 6 columns and 12 rows, so each mask row is a
  24-bit pattern from a 384-byte table, rotated into place, and rows where two
  masks agree are skipped. The penalty score stops as soon as it exceeds the best
  one so far;
- **penalty score**: linear indexing, a 2×2 sliding window for rule N2, the
  finder-pattern run history kept in a ring (no shifting), `popcount` over 4 bytes
  at a time for the dark-module count;
- **Reed–Solomon**: a doubled `exp` table removes `% 255`, the divisor is kept as
  the logarithms of its coefficients (all nonzero, checked at compile time), and
  `log(factor)` is looked up once per data byte;
- **bit packing**: up to 16 bits written with at most 3 byte operations, segments
  copied a byte at a time;
- **no reloads**: loops that write the bitmap keep their spans in local variables,
  so the compiler does not reload them after every byte store;
- **clearing** limited to the chosen version, not the whole buffer.

On targets without a `popcount` instruction (such as the Xtensa ESP32-S3) the ring
history and the 4-byte `popcount` also remove a `memmove` call at every color change
and three out of four `__popcountsi2` calls.

## Verification

`tests/vs_nayuki.cpp` encodes the same inputs with this header and with Nayuki's C
library and compares **every module**. It covers numeric, alphanumeric, byte and
empty texts up to and just past maximum capacity, version boundaries 9/10 and
26/27, all four ECC levels, all eight masks plus automatic selection, boost on and
off, every version forced on its own, and binary data with bytes 00/80/FF. The
header's buffers are filled with garbage before each encoding, to catch any
dependency on zeroed memory. Result: **4,680 cases, 0 mismatches**, with GCC and
MSVC, with and without `NDEBUG`, and under AddressSanitizer + UBSan. A deliberately broken mask formula is caught at once.

`tests/regression.cpp` checks the segment factories bit by bit (numeric,
alphanumeric, ECI at 127/128/16383/16384/999999) and that `encodeText` gives the
same bytes as the equivalent explicit segments.

The header also contains compile-time self-tests (GF(2⁸) tables, Reed–Solomon
divisors without zero coefficients, the mask table against the formulas of the
standard on all 177×177 modules, full encodings, reused buffers). They are off by default; enable them in **one** translation unit:

```cpp
#define QRCODEGEN_ENABLE_SELF_TESTS
#include "qrcodegen.hpp"
```

### Running the tests

The differential test needs `qrcodegen.c` and `qrcodegen.h` from
[nayuki/QR-Code-generator](https://github.com/nayuki/QR-Code-generator) (folder
`c/`), copied into `tests/nayuki/`.

GCC:

```sh
g++ -std=c++23 -O2 -Wall -Wextra -I. tests/regression.cpp -o qr-regression && ./qr-regression
gcc -O2 -DNDEBUG -c tests/nayuki/qrcodegen.c -o qrcodegen_c.o
g++ -std=c++23 -O2 -DNDEBUG -Wall -Wextra -I. -Itests/nayuki tests/vs_nayuki.cpp qrcodegen_c.o -o qr-vs-nayuki && ./qr-vs-nayuki
```

MSVC (x64 Native Tools Command Prompt):

```bat
cl /nologo /std:c++23 /permissive- /W4 /WX /O2 /EHsc /I. tests\regression.cpp /Fe:qr-regression.exe
cl /nologo /c /O2 /DNDEBUG /TC tests\nayuki\qrcodegen.c /Fo:qrcodegen_c.obj
cl /nologo /std:c++23 /permissive- /W4 /WX /O2 /DNDEBUG /EHsc /I. /Itests\nayuki tests\vs_nayuki.cpp qrcodegen_c.obj /Fe:qr-vs-nayuki.exe
qr-regression.exe && qr-vs-nayuki.exe
```

The `NDEBUG` builds above are the ones for timing; for the module comparison, build
`vs_nayuki.cpp` without `NDEBUG` as well, so the asserts run.

## License and credits

MIT License — see [LICENSE](LICENSE).

The QR Code encoding logic comes from the
[QR Code generator library](https://www.nayuki.io/page/qr-code-generator-library),
Copyright (c) Project Nayuki, MIT License. Thanks to Nayuki for a clear, carefully
documented reference implementation.

C++23 port and later revisions: Copyright (c) 2026
[LOGICA H&S](http://www.logica-hs.com).

"QR Code" is a registered trademark of DENSO WAVE INCORPORATED.
