// See docs/LICENSE.txt
#pragma once
#include "bank.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <sys/stat.h>

namespace palette
{
using Bytes = vector<uint8_t>;
inline void check(bool ok, const char* why = "Damaged file")
{
    if (!ok)
        throw std::runtime_error(why);
}
inline unsigned u16(const uint8_t* p)
{
    return p[0] | (unsigned(p[1]) << 8);
}
inline uint32_t u32(const uint8_t* p)
{
    return u16(p) | (u16(p + 2) << 16);
}
inline int s16(const uint8_t* p)
{
    return int16_t(u16(p));
}
inline float gain(float db)
{
    return std::pow(10.f, std::clamp(db, -144.f, 24.f) * .05f);
}
struct Chunk
{
    uint32_t pos = 0, len = 0;
};
struct File
{
    std::unique_ptr<FILE, decltype(&fclose)> fp{nullptr, fclose};
    uint32_t length = 0;
    int chunks = 0;
    explicit File(const string& path)
    {
        struct stat st{};
        check(!stat(path.c_str(), &st) && S_ISREG(st.st_mode), "File missing");
        check(st.st_size > 0 && st.st_size <= 2147483647, "Empty or over 2 GB");
        length = uint32_t(st.st_size);
        fp.reset(fopen(path.c_str(), "rb"));
        check(bool(fp), "Cannot open file");
    }
    void read(uint32_t at, void* dest, size_t n)
    {
        check(at <= length && n <= length - at && fseek(fp.get(), at, SEEK_SET) == 0 &&
                  fread(dest, 1, n, fp.get()) == n,
              "Short read");
    }
    Bytes bytes(Chunk c, uint32_t limit = 4 << 20)
    {
        check(c.len && c.len <= limit, "Metadata too large or empty");
        Bytes b(c.len);
        read(c.pos, b.data(), b.size());
        return b;
    }
    template <class F> void walk(Chunk list, F visit)
    {
        uint32_t at = list.pos, end = at + list.len;
        while (at < end)
        {
            check(end - at >= 8 && ++chunks <= 16384);
            uint8_t h[8];
            read(at, h, 8);
            at += 8;
            uint32_t n = u32(h + 4);
            check(n <= end - at);
            visit(string((char*)h, 4), Chunk{at, n});
            at += n + (n & 1);
        }
    }
    Chunk form(Chunk c, string& id)
    {
        uint8_t h[4];
        check(c.len >= 4);
        read(c.pos, h, 4);
        id.assign((char*)h, 4);
        return {c.pos + 4, c.len - 4};
    }
    Chunk riff(const char* id)
    {
        uint8_t h[12];
        read(0, h, 12);
        check(!memcmp(h, "RIFF", 4) && !memcmp(h + 8, id, 4) && u32(h + 4) >= 4 && u32(h + 4) <= length - 8,
              "Invalid RIFF");
        return {12, u32(h + 4) - 4};
    }
};
void soundFont(Bank&, File&, int);
void sfz(Bank&, File&, const string&);
void builtIn(Bank&, int);
} // namespace palette
