#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include "obf_key.h"

// Key load is out-of-line so the optimizer cannot fold encrypted literals back to plaintext.
__attribute__((noinline)) static inline void md_key(uint8_t* out) {
    for (size_t i = 0; i < sizeof(OBF_KEY); ++i) out[i] = OBF_KEY[i];
}

namespace md {
template <size_t N>
struct Obf {
    char enc[N];
    constexpr Obf(const char (&s)[N]) : enc{} {
        for (size_t i = 0; i < N; ++i)
            enc[i] = char(uint8_t(s[i]) ^ OBF_KEY[i % sizeof(OBF_KEY)]);
    }
    std::string str() const {
        uint8_t k[sizeof(OBF_KEY)];
        md_key(k);
        std::string r(N - 1, '\0');
        for (size_t i = 0; i < N - 1; ++i)
            r[i] = char(uint8_t(enc[i]) ^ k[i % sizeof(k)]);
        return r;
    }
};
}  // namespace md

#define OBF(s) md::Obf<sizeof(s)>(s)

namespace md {
template <size_t N>
struct ObfW {
    wchar_t enc[N];
    constexpr ObfW(const wchar_t (&s)[N]) : enc{} {
        for (size_t i = 0; i < N; ++i)
            enc[i] = wchar_t(uint16_t(s[i]) ^ uint16_t(OBF_KEY[i % sizeof(OBF_KEY)]));
    }
    std::wstring str() const {
        uint8_t k[sizeof(OBF_KEY)];
        md_key(k);
        std::wstring r(N - 1, L'\0');
        for (size_t i = 0; i < N - 1; ++i)
            r[i] = wchar_t(uint16_t(enc[i]) ^ uint16_t(k[i % sizeof(k)]));
        return r;
    }
};
}  // namespace md

#define OBFW(s) md::ObfW<sizeof(s) / sizeof(wchar_t)>(s)
