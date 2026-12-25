#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace obf {

template <std::size_t N, uint32_t Seed>
struct ObfStr {
    std::array<uint8_t, N> data{};

    constexpr ObfStr(const char (&s)[N]) {
        uint8_t k = static_cast<uint8_t>((Seed ^ 0xA5u) & 0xFFu);
        for (std::size_t i = 0; i < N; ++i) {
            uint8_t mask = static_cast<uint8_t>(
                k ^ static_cast<uint8_t>(i * 31u + 0x5Au) ^
                static_cast<uint8_t>((Seed >> ((i & 3u) * 8u)) & 0xFFu));
            uint8_t enc = static_cast<uint8_t>(static_cast<uint8_t>(s[i]) ^ mask);
            data[i] = enc;
            k = static_cast<uint8_t>(k * 131u + enc + 17u);
        }
    }

    std::string decode() const {
        if (N <= 1) return {};
        std::string out(N - 1, '\0');
        volatile uint8_t k = static_cast<uint8_t>((Seed ^ 0xA5u) & 0xFFu);
        const volatile uint8_t* p = data.data();
        for (std::size_t i = 0; i < N - 1; ++i) {
            uint8_t enc = p[i];
            uint8_t cur_k = k;
            uint8_t mask = static_cast<uint8_t>(
                cur_k ^ static_cast<uint8_t>(i * 31u + 0x5Au) ^
                static_cast<uint8_t>((Seed >> ((i & 3u) * 8u)) & 0xFFu));
            out[i] = static_cast<char>(enc ^ mask);
            k = static_cast<uint8_t>(cur_k * 131u + enc + 17u);
        }
        return out;
    }
};

template <std::size_t N, uint32_t Seed>
struct ObfWStr {
    std::array<uint16_t, N> data{};

    constexpr ObfWStr(const wchar_t (&s)[N]) {
        uint16_t k = static_cast<uint16_t>((Seed ^ 0xA55Au) & 0xFFFFu);
        for (std::size_t i = 0; i < N; ++i) {
            uint16_t mask = static_cast<uint16_t>(
                k ^ static_cast<uint16_t>(i * 257u + 0x5A3Cu) ^
                static_cast<uint16_t>((Seed >> ((i & 1u) * 16u)) & 0xFFFFu));
            uint16_t enc = static_cast<uint16_t>(static_cast<uint16_t>(s[i]) ^ mask);
            data[i] = enc;
            k = static_cast<uint16_t>(k * 131u + enc + 17u);
        }
    }

    std::wstring decode() const {
        if (N <= 1) return {};
        std::wstring out(N - 1, L'\0');
        volatile uint16_t k = static_cast<uint16_t>((Seed ^ 0xA55Au) & 0xFFFFu);
        const volatile uint16_t* p = data.data();
        for (std::size_t i = 0; i < N - 1; ++i) {
            uint16_t enc = p[i];
            uint16_t cur_k = k;
            uint16_t mask = static_cast<uint16_t>(
                cur_k ^ static_cast<uint16_t>(i * 257u + 0x5A3Cu) ^
                static_cast<uint16_t>((Seed >> ((i & 1u) * 16u)) & 0xFFFFu));
            out[i] = static_cast<wchar_t>(enc ^ mask);
            k = static_cast<uint16_t>(cur_k * 131u + enc + 17u);
        }
        return out;
    }
};

constexpr uint32_t fnv1a_seed(const char* s, uint32_t salt) {
    uint32_t h = 2166136261u ^ (salt * 2654435761u);
    while (*s) {
        h ^= static_cast<uint8_t>(*s++);
        h *= 16777619u;
    }
    return h;
}

constexpr uint32_t fnv1a_wseed(const wchar_t* s, uint32_t salt) {
    uint32_t h = 2166136261u ^ (salt * 2654435761u);
    while (*s) {
        uint16_t v = static_cast<uint16_t>(*s++);
        h ^= static_cast<uint8_t>(v & 0xFFu);
        h *= 16777619u;
        h ^= static_cast<uint8_t>((v >> 8) & 0xFFu);
        h *= 16777619u;
    }
    return h;
}

} // namespace obf

#define OBF(str)                                                                                  \
    ([]() -> std::string {                                                                        \
        static constexpr ::obf::ObfStr<sizeof(str),                                               \
            ::obf::fnv1a_seed(str, static_cast<uint32_t>(__LINE__) ^ (static_cast<uint32_t>(__COUNTER__) * 0x9E3779B1u))> \
            _o(str);                                                                              \
        return _o.decode();                                                                       \
    }())

#define OBFW(wstr)                                                                                \
    ([]() -> std::wstring {                                                                       \
        static constexpr ::obf::ObfWStr<sizeof(wstr) / sizeof(wchar_t),                           \
            ::obf::fnv1a_wseed(wstr, static_cast<uint32_t>(__LINE__) ^ (static_cast<uint32_t>(__COUNTER__) * 0x9E3779B1u))> \
            _o(wstr);                                                                             \
        return _o.decode();                                                                       \
    }())
