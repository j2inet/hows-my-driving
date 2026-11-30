#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace Base64
{
    inline std::string Encode(const uint8_t* data, size_t size)
    {
        static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        out.reserve((size + 2) / 3 * 4);
        size_t i = 0;
        for (; i + 2 < size; i += 3)
        {
            uint32_t v = (data[i] << 16) | (data[i + 1] << 8) | data[i + 2];
            out += table[(v >> 18) & 63];
            out += table[(v >> 12) & 63];
            out += table[(v >> 6) & 63];
            out += table[v & 63];
        }
        if (i < size)
        {
            uint32_t v = data[i] << 16;
            if (i + 1 < size)
                v |= data[i + 1] << 8;
            out += table[(v >> 18) & 63];
            out += table[(v >> 12) & 63];
            out += (i + 1 < size) ? table[(v >> 6) & 63] : '=';
            out += '=';
        }
        return out;
    }

    inline std::vector<uint8_t> Decode(const std::string& s)
    {
        auto val = [](char c) -> int {
            if (c >= 'A' && c <= 'Z') return c - 'A';
            if (c >= 'a' && c <= 'z') return c - 'a' + 26;
            if (c >= '0' && c <= '9') return c - '0' + 52;
            if (c == '+' || c == '-') return 62;
            if (c == '/' || c == '_') return 63;
            return -1;
        };
        std::vector<uint8_t> out;
        out.reserve(s.size() * 3 / 4);
        uint32_t acc = 0;
        int bits = 0;
        for (char c : s)
        {
            int v = val(c);
            if (v < 0)
                continue;
            acc = (acc << 6) | static_cast<uint32_t>(v);
            bits += 6;
            if (bits >= 8)
            {
                bits -= 8;
                out.push_back(static_cast<uint8_t>((acc >> bits) & 0xff));
            }
        }
        return out;
    }
}
