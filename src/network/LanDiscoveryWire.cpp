#include "network/LanDiscoveryWire.hpp"
#include "network/LanDiscovery.hpp"

#include <algorithm>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/sha.h>

namespace perlin::lan::wire {
    namespace {
        constexpr size_t kHeaderSize = 20;
        constexpr size_t kMessageHeaderSize = 32;
        constexpr size_t kReliableHeaderSize = 44;
        constexpr size_t kLegacyTextLimit = 1140;

        const uint8_t* Key() {
            static uint8_t key[32];
            static const bool once = [] {
                const uint8_t id[8] = {0xef, 0xbe, 0xad, 0xde, 0, 0, 0, 0};
                SHA256(id, sizeof id, key);
                return true;
            }();
            (void)once;
            return key;
        }

        bool Ecb(bool encrypt, const std::vector<uint8_t>& in, std::vector<uint8_t>& out) {
            EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
            if (!ctx)
                return false;
            out.assign(in.size() + 16, 0);
            int n = 0, m = 0;
            const bool ok =
                EVP_CipherInit_ex(ctx, EVP_aes_256_ecb(), nullptr, Key(), nullptr, encrypt ? 1 : 0) == 1 &&
                EVP_CIPHER_CTX_set_padding(ctx, 0) == 1 &&
                EVP_CipherUpdate(ctx, out.data(), &n, in.data(), static_cast<int>(in.size())) == 1 &&
                EVP_CipherFinal_ex(ctx, out.data() + n, &m) == 1;
            EVP_CIPHER_CTX_free(ctx);
            out.resize(ok ? static_cast<size_t>(n + m) : 0);
            return ok;
        }

        std::vector<uint8_t> Hmac(const std::vector<uint8_t>& data) {
            std::vector<uint8_t> mac(32);
            unsigned len = 0;
            HMAC(EVP_sha256(), Key(), 32, data.data(), data.size(), mac.data(), &len);
            return mac;
        }

        void PutU16(std::vector<uint8_t>& b, uint16_t v) {
            for (int i = 0; i < 2; i++)
                b.push_back(static_cast<uint8_t>(v >> (8 * i)));
        }
        void PutU32(std::vector<uint8_t>& b, uint32_t v) {
            for (int i = 0; i < 4; i++)
                b.push_back(static_cast<uint8_t>(v >> (8 * i)));
        }
        void PutU64(std::vector<uint8_t>& b, uint64_t v) {
            for (int i = 0; i < 8; i++)
                b.push_back(static_cast<uint8_t>(v >> (8 * i)));
        }
        uint64_t GetLe(const uint8_t* p, int n) {
            uint64_t v = 0;
            for (int i = 0; i < n; i++)
                v |= static_cast<uint64_t>(p[i]) << (8 * i);
            return v;
        }

        void PutHeader(std::vector<uint8_t>& out, size_t size, Kind kind, const Packet& packet) {
            PutU16(out, static_cast<uint16_t>(size));
            PutU16(out, kind);
            PutU64(out, packet.sender);
            PutU64(out, packet.version);
        }

        bool ReadMessage(std::span<const uint8_t> message, Packet& packet) {
            if (message.size() < kMessageHeaderSize || GetLe(message.data() + 2, 2) != Message ||
                GetLe(message.data() + 4, 8) != packet.sender ||
                GetLe(message.data() + 12, 8) != packet.version)
                return false;
            const uint64_t recipient = GetLe(message.data() + 20, 8);
            if (!recipient || (packet.recipient && packet.recipient != recipient))
                return false;
            const size_t size = message.size() - kMessageHeaderSize;
            const uint64_t declared = GetLe(message.data() + 28, 4);
            if (GetLe(message.data(), 2) != kMessageHeaderSize + declared ||
                (declared != size && !(declared == kLegacyTextLimit && size > declared)))
                return false;
            packet.recipient = recipient;
            packet.text.assign(message.begin() + kMessageHeaderSize, message.end());
            return true;
        }
    }

    std::vector<uint8_t> Encode(const Packet& packet) {
        if (packet.text.size() > kMaxDatagramSize - kMessageHeaderSize - kReliableHeaderSize - 48 ||
            packet.advertisement.size() > kMaxDatagramSize - kHeaderSize - 48)
            return {};
        std::vector<uint8_t> plain;
        const bool message = packet.kind == Message || packet.kind == ReliableMessage;
        const bool reliable = packet.kind == ReliableMessage || packet.kind == Ack;
        if (reliable) {
            const size_t size = kReliableHeaderSize + (message ? kMessageHeaderSize + packet.text.size() : 0);
            PutHeader(plain, size, packet.kind, packet);
            PutU64(plain, packet.recipient);
            PutU64(plain, packet.stream);
            PutU64(plain, packet.sequence);
        }
        if (message) {
            // Legacy Bedrock caps the declared length but still sends the entire message.
            const size_t declared =
                packet.version == 0 ? std::min(packet.text.size(), kLegacyTextLimit) : packet.text.size();
            PutHeader(plain, kMessageHeaderSize + declared, Message, packet);
            PutU64(plain, packet.recipient);
            PutU32(plain, static_cast<uint32_t>(declared));
            plain.insert(plain.end(), packet.text.begin(), packet.text.end());
        } else if (!reliable) {
            PutHeader(plain, kHeaderSize + packet.advertisement.size(), packet.kind, packet);
            plain.insert(plain.end(), packet.advertisement.begin(), packet.advertisement.end());
        }
        std::vector<uint8_t> out = Hmac(plain);
        const uint8_t pad = static_cast<uint8_t>(16 - plain.size() % 16);
        plain.insert(plain.end(), pad, pad);
        std::vector<uint8_t> cipher;
        if (!Ecb(true, plain, cipher))
            return {};
        out.insert(out.end(), cipher.begin(), cipher.end());
        return out;
    }

    bool Decode(std::span<const uint8_t> datagram, Packet& packet) {
        if (datagram.size() < 48 || datagram.size() > kMaxDatagramSize || (datagram.size() - 32) % 16 != 0)
            return false;
        std::vector<uint8_t> cipher(datagram.begin() + 32, datagram.end()), plain;
        if (!Ecb(false, cipher, plain) || plain.empty())
            return false;
        const uint8_t pad = plain.back();
        if (pad == 0 || pad > 16 || pad > plain.size())
            return false;
        plain.resize(plain.size() - pad);
        const std::vector<uint8_t> mac = Hmac(plain);
        if (CRYPTO_memcmp(mac.data(), datagram.data(), mac.size()) != 0 || plain.size() < kHeaderSize)
            return false;
        const auto size = GetLe(plain.data(), 2);
        if (size < kHeaderSize || size > plain.size())
            return false;
        packet = {};
        packet.kind = static_cast<Kind>(GetLe(plain.data() + 2, 2));
        packet.sender = GetLe(plain.data() + 4, 8);
        packet.version = GetLe(plain.data() + 12, 8);
        if (!packet.sender || packet.version > kReliableVersion)
            return false;
        if (packet.kind == Request || packet.kind == Response) {
            packet.advertisement.assign(plain.begin() + kHeaderSize, plain.end());
            return true;
        }
        if (packet.kind == Message)
            return ReadMessage(plain, packet);
        if ((packet.kind != ReliableMessage && packet.kind != Ack) || plain.size() < kReliableHeaderSize ||
            packet.version != kReliableVersion || size != plain.size())
            return false;
        packet.recipient = GetLe(plain.data() + 20, 8);
        packet.stream = GetLe(plain.data() + 28, 8);
        packet.sequence = GetLe(plain.data() + 36, 8);
        if (!packet.recipient || !packet.stream || !packet.sequence)
            return false;
        if (packet.kind == Ack)
            return plain.size() == kReliableHeaderSize;
        const auto inner = std::span(plain).subspan(kReliableHeaderSize);
        return ReadMessage(inner, packet);
    }

    namespace {
        bool ReadVaruint(const std::vector<uint8_t>& b, size_t& at, uint32_t& v) {
            v = 0;
            for (unsigned shift = 0; shift < 35; shift += 7) {
                if (at >= b.size())
                    return false;
                const uint8_t c = b[at++];
                v |= static_cast<uint32_t>(c & 0x7f) << shift;
                if (shift == 28 && (c & 0xf0))
                    return false;
                if (!(c & 0x80))
                    return true;
            }
            return false;
        }
        bool ReadVarint(const std::vector<uint8_t>& b, size_t& at, int32_t& v) {
            uint32_t u = 0;
            if (!ReadVaruint(b, at, u))
                return false;
            v = static_cast<int32_t>(u >> 1);
            if (u & 1)
                v = ~v;
            return true;
        }
        bool ReadString(const std::vector<uint8_t>& b, size_t& at, std::string& s) {
            uint32_t n = 0;
            if (!ReadVaruint(b, at, n) || n > b.size() - at)
                return false;
            s.assign(b.begin() + at, b.begin() + at + n);
            at += n;
            return true;
        }

        int HexValue(char c) {
            if (c >= '0' && c <= '9')
                return c - '0';
            if (c >= 'a' && c <= 'f')
                return c - 'a' + 10;
            if (c >= 'A' && c <= 'F')
                return c - 'A' + 10;
            return -1;
        }

    }

    bool ParseServerData(const std::vector<uint8_t>& body, Host& host) {
        if (body.size() < 4)
            return false;
        const uint32_t n = static_cast<uint32_t>(GetLe(body.data(), 4));
        if (n > body.size() - 4 || n % 2 != 0)
            return false;
        std::vector<uint8_t> data;
        for (uint32_t i = 0; i < n; i += 2) {
            const int hi = HexValue(static_cast<char>(body[4 + i])),
                      lo = HexValue(static_cast<char>(body[5 + i]));
            if (hi < 0 || lo < 0)
                return false;
            data.push_back(static_cast<uint8_t>(hi * 16 + lo));
        }
        size_t at = 0;
        if (data.empty() || data[at++] != 7)
            return false;
        int32_t protocol = 0, players = 0, maxPlayers = 0, gameType = 0;
        std::string name, version, level;
        if (!ReadString(data, at, name) || !ReadVarint(data, at, protocol) ||
            !ReadString(data, at, version) || !ReadString(data, at, level) ||
            !ReadVarint(data, at, players) || !ReadVarint(data, at, maxPlayers) ||
            !ReadVarint(data, at, gameType) || at + 4 > data.size())
            return false;
        host.name = name;
        host.protocol = protocol;
        host.version = version;
        host.level = level;
        host.players = players;
        host.maxPlayers = maxPlayers;
        host.gameType = gameType;
        // The first two flags describe editor mode and hardcore mode.
        host.onlineAuth = data[at + 2] != 0;
        host.selfSignedAuth = data[at + 3] != 0;
        at += 4;
        host.nonce.clear();
        return at == data.size() || ReadString(data, at, host.nonce);
    }
}
