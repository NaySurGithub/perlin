#pragma once
#include "network/java/JavaProtocol.hpp"
#include "util/JsonValue.hpp"
#include <cmath>

namespace perlin::java {
    inline std::string NbtString(Reader& in) {
        auto bytes = in.Raw(in.U16());
        return std::string(bytes.begin(), bytes.end());
    }
    // Java 1.8 NBT uses big-endian fields and an uncompressed compound on the wire.
    inline bool ReadNbtValue(Reader& in, uint8_t type, json::Value& out, unsigned depth, size_t& budget) {
        if (!in.ok || depth > 32 || !budget)
            return false;
        --budget;
        switch (type) {
        case 1:
            out = json::Value(int(static_cast<int8_t>(in.U8())));
            break;
        case 2:
            out = json::Value(int(static_cast<int16_t>(in.U16())));
            break;
        case 3:
            out = json::Value(int(static_cast<int32_t>(in.U32())));
            break;
        case 4:
            out = json::Value(double(static_cast<int64_t>(in.U64())));
            break;
        case 5: {
            auto v = in.F32();
            if (std::isfinite(v))
                out = json::Value(double(v));
            break;
        }
        case 6: {
            auto v = in.F64();
            if (std::isfinite(v))
                out = json::Value(v);
            break;
        }
        case 8:
            out = json::Value(NbtString(in));
            break;
        case 7:
        case 11:
        case 12: {
            const auto count = in.U32();
            const unsigned width = type == 7 ? 1 : type == 11 ? 4 : 8;
            if (!in.ok || count > budget || count > in.Remaining() / width)
                return false;
            out = json::Value::MakeArray();
            budget -= count;
            for (uint32_t i = 0; i < count; i++) {
                double v = type == 7    ? double(static_cast<int8_t>(in.U8()))
                           : type == 11 ? double(static_cast<int32_t>(in.U32()))
                                        : double(static_cast<int64_t>(in.U64()));
                out.Push(json::Value(v));
            }
            break;
        }
        case 9: {
            const auto element = in.U8();
            const auto count = in.U32();
            if (!in.ok || count > budget || element > 12 || (!element && count))
                return false;
            out = json::Value::MakeArray();
            for (uint32_t i = 0; i < count; i++) {
                json::Value v;
                if (!ReadNbtValue(in, element, v, depth + 1, budget))
                    return false;
                out.Push(std::move(v));
            }
            break;
        }
        case 10: {
            out = json::Value::MakeObject();
            for (unsigned fields = 0;; ++fields) {
                const auto t = in.U8();
                if (!in.ok)
                    return false;
                if (!t)
                    break;
                if (fields >= 2048)
                    return false;
                auto name = NbtString(in);
                json::Value v;
                if (!ReadNbtValue(in, t, v, depth + 1, budget))
                    return false;
                out.Set(name, std::move(v));
            }
            break;
        }
        default:
            return false;
        }
        return in.ok;
    }
    inline bool ReadJavaNbt(Reader& in, json::Value& out) {
        const auto type = in.U8();
        if (!type) {
            out = {};
            return in.ok;
        }
        if (type != 10)
            return false;
        NbtString(in);
        size_t budget = 16384;
        return ReadNbtValue(in, type, out, 0, budget);
    }
}
