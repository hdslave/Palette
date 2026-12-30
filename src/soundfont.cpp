// See docs/LICENSE.txt
#include "reader.h"
#include <tuple>

namespace palette
{
namespace
{
struct Table
{
    Bytes data;
    unsigned width = 0;
    unsigned size() const { return data.size() / width; }
    const uint8_t* operator[](unsigned i) const
    {
        check(i < size(), "Bad SF2 index");
        return data.data() + i * width;
    }
};
struct Zone
{
    std::array<int, 61> v{};
    uint64_t mask = 0;
    bool has(int id) const { return mask & (uint64_t(1) << id); }
    int get(int id, int def = 0) const { return has(id) ? v[id] : def; }
};
struct Layer
{
    Table headers, bags, gens;
    int link;
    // Each global generator is inherited unless overridden by a local one.
    template <class Visit> void zones(unsigned index, Visit visit, int& budget) const
    {
        int off = link == 41 ? 24 : 20;
        check(index + 1 < headers.size());
        unsigned first = u16(headers[index] + off), stop = u16(headers[index + 1] + off);
        check(first <= stop && stop < bags.size());
        Zone global;
        for (unsigned i = first; i < stop; i++)
        {
            unsigned start = u16(bags[i]), end = u16(bags[i + 1]);
            check(start <= end && end <= gens.size() && end - start <= 128 && --budget >= 0, "Invalid SF2 zones");
            Zone z = global;
            for (unsigned j = start; j < end; j++)
            {
                const auto* g = gens[j];
                unsigned id = u16(g);
                if (id >= z.v.size())
                    continue;
                z.mask |= uint64_t(1) << id;
                z.v[id] = (id == 43 || id == 44 || id == 41 || id == 53) ? int(u16(g + 2)) : s16(g + 2);
            }
            if (z.has(link))
                visit(z);
            else if (i == first)
                global = z;
        }
    }
};
float seconds(int tc)
{
    return tc <= -32768 ? 0.f : std::exp2(std::clamp(tc, -12000, 8000) / 1200.f);
}
} // namespace

void soundFont(Bank& b, File& file, int index)
{
    std::map<string, Chunk> table;
    file.walk(file.riff("sfbk"),
              [&](const string& id, Chunk c)
              {
                  if (id != "LIST")
                      return;
                  string type;
                  auto list = file.form(c, type);
                  if (type != "sdta" && type != "pdta")
                      return;
                  file.walk(list, [&](const string& name, Chunk x)
                            { check(table.emplace(name, x).second, "Duplicate SF2 chunk"); });
              });
    auto read = [&](const char* name, unsigned width)
    {
        Chunk c = table[name];
        check(c.len % width == 0 && c.len / width <= 65536, "Bad SF2 table");
        return Table{file.bytes(c), width};
    };
    const Layer presets{read("phdr", 38), read("pbag", 4), read("pgen", 4), 41};
    const Layer instruments{read("inst", 22), read("ibag", 4), read("igen", 4), 53};
    const Table sh = read("shdr", 46);
    Chunk hi = table["smpl"], low = table["sm24"];
    check(hi.len && !(hi.len & 1) && (!low.len || low.len >= hi.len / 2), "Invalid SF2 samples");
    check(presets.headers.size() <= 4097, "Over 4096 presets");
    for (unsigned i = 0; i + 1 < presets.headers.size(); i++)
    {
        auto p = presets.headers[i];
        string name((const char*)p, strnlen((const char*)p, 20));
        while (!name.empty() && name.back() == ' ')
            name.pop_back();
        b.patches.push_back({name.empty() ? "Unnamed" : name, int(u16(p + 22)), int(u16(p + 20))});
    }
    check(index >= 0 && size_t(index) < b.patches.size(), "Preset missing");
    // Keep only PCM ranges referenced by this preset. Shared samples are read once.
    std::map<std::pair<int, int>, int> decoded;
    int budget = 32768;
    presets.zones(
        index,
        [&](const Zone& p)
        {
            instruments.zones(
                p.get(41),
                [&](const Zone& z)
                {
                    auto sum = [&](int op, int base = 0) { return z.get(op, base) + p.get(op); };
                    Region r;
                    
                    auto intersect = [&](int op, int& a, int& b)
                    {
                        int x = p.get(op, 0x7f00), y = z.get(op, 0x7f00);
                        a = std::max(x & 255, y & 255);
                        b = std::min(x >> 8, y >> 8);
                    };
                    intersect(43, r.lo, r.hi);
                    intersect(44, r.lv, r.hv);
                    if (r.lo > r.hi || r.lv > r.hv)
                        return;
                    unsigned sid = z.get(53);
                    check(sid + 1 < sh.size());
                    const uint8_t* h = sh[sid];
                    int type = u16(h + 44);
                    check(type == 1 || type == 2 || type == 4 || type == 8, "ROM or compressed SF2");
                    auto point = [&](int k, int coarse)
                    { return int64_t(u32(h + 20 + k * 4)) + z.get(k) + int64_t(32768) * z.get(coarse); };
                    int64_t first = point(0, 4), end = point(1, 12);
                    check(first >= 0 && end > first && end <= hi.len / 2, "Invalid SF2 range");
                    int n = int(end - first), rate = int(u32(h + 36));
                    check(rate >= 400 && rate <= 384000, "Invalid sample rate");
                    auto entry = decoded.emplace(std::make_pair(int(first), int(end)), int(b.samples.size()));
                    r.sample = entry.first->second;
                    if (entry.second)
                    {
                        b.reservePCM(n, 1);
                        Sample s;
                        s.rate = rate;
                        Level l;
                        l.left.resize(n);
                        Bytes words(16384), extra(8192);
                        for (int i = 0; i < n; i += 8192)
                        {
                            int m = std::min(8192, n - i);
                            file.read(hi.pos + 2 * (first + i), words.data(), 2 * m);
                            if (low.len)
                                file.read(low.pos + first + i, extra.data(), m);
                            for (int j = 0; j < m; j++)
                                l.left[i + j] = (s16(&words[2 * j]) * 256 + extra[j]) * (1.f / 8388608);
                        }
                        s.levels.push_back(std::move(l));
                        b.samples.push_back(std::move(s));
                    }
                    check(b.samples[r.sample].rate == rate, "Conflicting SF2 rates");
                    r.root = z.get(58, -1);
                    if (r.root < 0 || r.root > 127)
                        r.root = h[40] < 128 ? h[40] : 60;
                    r.fixed = z.get(46, -1);
                    r.velocity = z.get(47, -1);
                    r.tune = std::clamp(sum(51), -120, 120) * 100 + std::clamp(sum(52), -99, 99) + int8_t(h[41]);
                    r.keytrack = std::clamp(sum(56, 100), 0, 1200);
                    r.gain = gain(-.1f * std::clamp(sum(48), 0, 1440));
                    r.pan = std::clamp(sum(17) / 500.f, -1.f, 1.f);
                    if (!z.has(17) && !p.has(17))
                        r.pan = type == 2 ? 1.f : type == 4 ? -1.f : 0.f;
                    r.group = r.offBy = z.get(57);
                    int mode = z.get(54) & 3;
                    if (mode == 1 || mode == 3)
                    {
                        int64_t a = point(2, 45) - first, d = point(3, 50) - first;
                        check(a >= 0 && d > a && d <= n, "Bad SF2 loop");
                        r.loopStart = int(a);
                        r.loopEnd = int(d);
                        r.loop = mode == 1 ? Continuous : Sustain;
                    }
                    int fc = std::clamp(sum(8, 13500), 1500, 13500);
                    if (fc < 13500)
                        r.cutoff = 8.176f * std::exp2(fc / 1200.f);
                    r.delay = seconds(sum(33, -12000));
                    r.attack = seconds(sum(34, -12000));
                    r.hold = seconds(sum(35, -12000));
                    r.decay = seconds(sum(36, -12000));
                    r.sustain = gain(-.1f * std::clamp(sum(37), 0, 1440));
                    r.release = seconds(sum(38, -12000));
                    r.holdTrack = std::clamp(sum(39), -1200, 1200);
                    r.decayTrack = std::clamp(sum(40), -1200, 1200);
                    check(b.regions.size() < 4096, "Over 4096 regions");
                    b.regions.push_back(r);
                },
                budget);
        },
        budget);
}
} // namespace palette
