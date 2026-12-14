#pragma once
#include "network/Stream.hpp"

#include <random>
#include <string_view>

namespace perlin::net {

    inline std::string FormatUuidV4(std::array<uint8_t, 16> bytes) {
        bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0f) | 0x40);
        bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3f) | 0x80);
        constexpr char hex[] = "0123456789abcdef";
        std::string result;
        result.reserve(36);
        for (size_t i = 0; i < bytes.size(); ++i) {
            if (i == 4 || i == 6 || i == 8 || i == 10)
                result += '-';
            result += hex[bytes[i] >> 4];
            result += hex[bytes[i] & 15];
        }
        return result;
    }

    // Player-list keys already contain the 16 bytes in Bedrock wire order.
    inline std::optional<Uuid> ParseWireUuidKey(std::string_view key) {
        if (key.size() != 32)
            return std::nullopt;
        const auto digit = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        Uuid uuid;
        bool nonzero = false;
        for (size_t i = 0; i < uuid.bytes.size(); ++i) {
            const int hi = digit(key[i * 2]), lo = digit(key[i * 2 + 1]);
            if (hi < 0 || lo < 0) return std::nullopt;
            uuid.bytes[i] = static_cast<uint8_t>((hi << 4) | lo);
            nonzero |= uuid.bytes[i] != 0;
        }
        return nonzero ? std::optional<Uuid>(uuid) : std::nullopt;
    }

    inline Uuid RandomUuidV4() {
        static thread_local std::mt19937_64 rng([] {
            std::random_device device;
            std::seed_seq seed{device(), device(), device(), device(), device(), device(), device(), device()};
            return std::mt19937_64(seed);
        }());
        uint8_t raw[16];
        for (uint8_t& b : raw)
            b = static_cast<uint8_t>(rng());
        raw[6] = static_cast<uint8_t>((raw[6] & 0x0F) | 0x40);
        raw[8] = static_cast<uint8_t>((raw[8] & 0x3F) | 0x80);
        Uuid uuid;
        for (int i = 0; i < 8; i++)
            uuid.bytes[i] = raw[15 - i];
        for (int i = 0; i < 8; i++)
            uuid.bytes[8 + i] = raw[7 - i];
        return uuid;
    }

}
