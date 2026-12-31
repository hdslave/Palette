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
    vector<Modulator> modulators;
    bool has(int id) const { return mask & (uint64_t(1) << id); }
    int get(int id, int def = 0) const { return has(id) ? v[id] : def; }
};
// The settings that a note's velocity and key can move here.
bool movable(int target)
{
    return target == 0 || (target >= 4 && target <= 11) || target == 13 || target == 17 ||
           (target >= 21 && target <= 40) || target == 48 || target == 51 || target == 52;
}
// The velocity, the key or no controller at all. Those stay put for as long as the note sounds.
bool settled(unsigned source)
{
    const unsigned index = source & 255;
    return (index == 0 || index == 2 || index == 3) && source >> 10 <= 3;
}
Modulator* find(vector<Modulator>& list, const Modulator& m)
{
    for (auto& x : list)
        if (x.source == m.source && x.scale == m.scale && x.target == m.target && x.absolute == m.absolute)
            return &x;
    return nullptr;
}
struct Layer
{
    Table headers, bags, gens, mods;
    int link;
    // A line replaces the one with the same source and target from the global zone. A line that
    // cannot be read costs no more than itself.
    void modulators(Zone& z, unsigned bag) const
    {
        const unsigned end = std::min<unsigned>(u16(bags[bag + 1] + 2), mods.size());
        for (unsigned i = u16(bags[bag] + 2), n = 0; i < end && n < 128; i++, n++)
        {
            const auto* p = mods[i];
            const unsigned target = u16(p + 2), transform = u16(p + 8);
            Modulator m;
            m.source = uint16_t(u16(p));
            m.scale = uint16_t(u16(p + 6));
            m.target = uint8_t(target);
            m.absolute = transform == 2;
            m.amount = float(s16(p + 4));
            if (target > 60 || !movable(int(target)) || !settled(m.source) || !settled(m.scale) || (transform && transform != 2))
                continue;
            if (auto* old = find(z.modulators, m))
                old->amount = m.amount;
            else if (z.modulators.size() < 32)
                z.modulators.push_back(m);
        }
    }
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
            modulators(z, i);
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
// A range of the file's samples that some region plays.
struct Cut
{
    int first, frames, rate;
    // Where the right channel begins, or -1 for a mono sample.
    int right = -1;
};
// Whether two regions differ in nothing but the sample and the side they play on, all the way out.
bool sides(const Region& a, const Region& b)
{
    if (a.pan * b.pan != -1 || a.sample == b.sample || a.modulators.size() != b.modulators.size())
        return false;
    auto range = [](const Region& r)
    {
        return std::tie(r.lo, r.hi, r.lv, r.hv, r.root, r.fixed, r.velocity, r.offset, r.end, r.loop, r.loopStart,
                        r.loopEnd, r.group, r.offBy, r.keytrack, r.veltrack, r.filter);
    };
    if (range(a) != range(b))
        return false;
    for (size_t i = 0; i < a.modulators.size(); i++)
    {
        const auto &m = a.modulators[i], &n = b.modulators[i];
        // A line that moves the two sides moves them apart.
        if (m.target == 17 || std::tie(m.source, m.scale, m.target, m.absolute, m.amount) !=
                                  std::tie(n.source, n.scale, n.target, n.absolute, n.amount))
            return false;
    }
    Tones x = a, y = b;
    x.pan = y.pan = 0;
    static_assert(sizeof(Tones) % sizeof(float) == 0 && std::is_trivially_copyable_v<Tones>);
    return !memcmp(&x, &y, sizeof(x));
}
// A SoundFont keeps a stereo recording as two mono ones, each with a region of its own. Such a pair becomes
// one region with a stereo sample: the same sound from one voice instead of two.
void joinSides(vector<Region>& regions, vector<Cut>& cuts)
{
    vector<int> mate(regions.size(), -1);
    for (size_t i = 0; i < regions.size(); i++)
        for (size_t j = i + 1; j < regions.size() && mate[i] < 0; j++)
            if (mate[j] < 0 && regions[i].lo == regions[j].lo && sides(regions[i], regions[j]))
            {
                mate[i] = int(j);
                mate[j] = int(i);
            }
    // Only where both samples belong together wherever they play. Another copy could take more memory.
    constexpr int unseen = -2, mixed = -1;
    vector<int> other(cuts.size(), unseen);
    vector<float> side(cuts.size(), 0);
    for (size_t i = 0; i < regions.size(); i++)
    {
        const Region& r = regions[i];
        const int o = mate[i] < 0 ? mixed : regions[mate[i]].sample;
        if (other[r.sample] == unseen)
        {
            other[r.sample] = o;
            side[r.sample] = r.pan;
        }
        else if (other[r.sample] != o || side[r.sample] != r.pan)
            other[r.sample] = mixed;
    }
    auto joined = [&](int c)
    { return other[c] >= 0 && other[other[c]] == c && cuts[c].rate == cuts[other[c]].rate; };
    vector<Region> kept;
    vector<Cut> used;
    vector<int> place(cuts.size(), -1);
    for (const auto& region : regions)
    {
        const int c = region.sample;
        const bool both = joined(c);
        if (both && region.pan > 0)
            continue;
        if (place[c] < 0)
        {
            place[c] = int(used.size());
            used.push_back(cuts[c]);
            if (both)
                used.back().right = cuts[other[c]].first;
        }
        kept.push_back(region);
        kept.back().sample = place[c];
        if (both)
            kept.back().pan = 0;
    }
    regions.swap(kept);
    cuts.swap(used);
}
} // namespace

void soundFont(Bank& b, File& file, int index, int step, double rate)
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
                            { table.emplace(name, x); });
              });
    auto read = [&](const char* name, unsigned width)
    {
        Chunk c = table[name];
        check(c.len % width == 0 && c.len / width <= 65536, "Bad SF2 table");
        return Table{file.bytes(c), width};
    };
    // Files without modulators, or with a damaged table of them, play all the same.
    auto lines = [&](const char* name)
    {
        Chunk c = table[name];
        c.len = std::min<uint32_t>(c.len / 10, 65536) * 10;
        return Table{c.len ? file.bytes(c) : Bytes(), 10};
    };
    const Layer presets{read("phdr", 38), read("pbag", 4), read("pgen", 4), lines("pmod"), 41};
    const Layer instruments{read("inst", 22), read("ibag", 4), read("igen", 4), lines("imod"), 53};
    const Table sh = read("shdr", 46);
    Chunk hi = table["smpl"], low = table["sm24"];
    check(hi.len > 1, "Invalid SF2 samples");
    if (low.len < hi.len / 2)
        low = {};
    check(presets.headers.size() <= 4097, "Over 4096 presets");
    for (unsigned i = 0; i + 1 < presets.headers.size(); i++)
    {
        auto p = presets.headers[i];
        string name((const char*)p, strnlen((const char*)p, 20));
        while (!name.empty() && name.back() == ' ')
            name.pop_back();
        b.patches.push_back({name.empty() ? "Unnamed" : name, int(u16(p + 22)), int(u16(p + 20))});
    }
    const int count = int(b.patches.size());
    check(index >= 0 && index < count, "Preset missing");
    auto program = [&]
    {
        // Keep only PCM ranges referenced by this preset. Shared samples are read once.
        vector<Cut> cuts;
        std::map<std::tuple<int, int, int>, int> known;
        const int plane = int(hi.len / 2);
        int budget = 32768;
        string why;
        auto play = [&](const Zone& p, const Zone& z)
        {
            auto sum = [&](int op, int base = 0) { return z.get(op, base) + p.get(op); };
            Region r;
            auto intersect = [&](int op, int& a, int& b)
            {
                int x = p.get(op, 0x7f00), y = z.get(op, 0x7f00);
                a = std::max(x & 255, y & 255);
                b = std::min({x >> 8, y >> 8, 127});
            };
            intersect(43, r.lo, r.hi);
            intersect(44, r.lv, r.hv);
            if (r.lo > r.hi || r.lv > r.hv)
                return;
            unsigned sid = z.get(53);
            need(sid + 1 < sh.size(), "Missing SF2 sample");
            const uint8_t* h = sh[sid];
            int type = u16(h + 44);
            need(!(type & 0x8010), "ROM or compressed SF2");
            auto point = [&](int k, int coarse)
            { return int64_t(u32(h + 20 + k * 4)) + z.get(k) + int64_t(32768) * z.get(coarse); };
            int64_t start = point(0, 4), end = std::min<int64_t>(point(1, 12), plane);
            need(start >= 0 && end > start, "Invalid SF2 range");
            // A loop may begin before the zone's own start, or end a little past the sample.
            int64_t first = start, last = end;
            int mode = z.get(54) & 3;
            if (mode == 1 || mode == 3)
            {
                int64_t a = point(2, 45), d = std::min<int64_t>(point(3, 50), plane);
                if (a >= 0 && d > a && d > start)
                {
                    first = std::min(start, a);
                    last = std::max(end, d);
                    r.loopStart = int(a - first);
                    r.loopEnd = int(d - first);
                    r.loop = mode == 1 ? Continuous : Sustain;
                }
            }
            r.offset = int(start - first);
            r.end = int(last - first);
            int rate = int(std::min<uint32_t>(u32(h + 36), 384000));
            rate = rate ? std::max(rate, 400) : 44100;
            auto entry = known.emplace(std::make_tuple(int(first), int(last), rate), int(cuts.size()));
            r.sample = entry.first->second;
            if (entry.second)
                cuts.push_back({int(first), r.end, rate});
            r.root = z.get(58, -1);
            if (r.root < 0 || r.root > 127)
                r.root = h[40] < 128 ? h[40] : 60;
            r.fixed = std::min(z.get(46, -1), 127);
            r.velocity = z.get(47, -1);
            r.tune = std::clamp(sum(51), -120, 120) * 100 + std::clamp(sum(52), -99, 99) + int8_t(h[41]);
            r.keytrack = std::clamp(sum(56, 100), 0, 1200);
            // The hardware these banks are made for turns a zone down by 0.4 dB for each dB written in
            // it. Banks are balanced by ear on that, so the written figure would be far too quiet.
            r.gain = gain(-.04f * std::clamp(sum(48), 0, 1440));
            r.pan = std::clamp(sum(17) / 500.f, -1.f, 1.f);
            if (!z.has(17) && !p.has(17))
                r.pan = type == 2 ? 1.f : type == 4 ? -1.f : 0.f;
            r.group = r.offBy = z.get(57);
            auto& env = r.env[0];
            env.delay = seconds(sum(25, -12000));
            env.attack = seconds(sum(26, -12000));
            env.hold = seconds(sum(27, -12000));
            env.decay = seconds(sum(28, -12000));
            env.sustain = 1 - .001f * std::clamp(sum(29), 0, 1000);
            env.release = seconds(sum(30, -12000));
            env.holdTrack = std::clamp(sum(31), -1200, 1200);
            env.decayTrack = std::clamp(sum(32), -1200, 1200);
            env.toPitch = std::clamp(sum(7), -12000, 12000);
            env.toFilter = std::clamp(sum(11), -12000, 12000);
            for (int i = 0; i < 2; i++)
            {
                auto& lfo = r.lfo[i];
                lfo.delay = seconds(sum(21 + 2 * i, -12000));
                lfo.rate = 8.176f * std::exp2(std::clamp(sum(22 + 2 * i), -16000, 4500) / 1200.f);
                lfo.toPitch = std::clamp(sum(5 + i), -12000, 12000);
            }
            r.lfo[0].toFilter = std::clamp(sum(10), -12000, 12000);
            r.lfo[0].toVolume = .1f * std::clamp(sum(13), -960, 960);
            r.cutoff = std::clamp(sum(8, 13500), 1500, 13500);
            r.resonance = .1f * std::clamp(sum(9), 0, 960);
            // Half of the peak is taken off the whole, so a resonant sound is not a louder one.
            r.filterGain = gain(-.5f * r.resonance);
            if (r.cutoff < 13500 || r.resonance > 0 || env.toFilter < 0 || r.lfo[0].toFilter != 0)
                r.filter = LowPass;
            r.decibels = true;
            r.delay = seconds(sum(33, -12000));
            r.attack = seconds(sum(34, -12000));
            r.hold = seconds(sum(35, -12000));
            r.decay = seconds(sum(36, -12000));
            r.sustain = gain(-.1f * std::clamp(sum(37), 0, 1440));
            r.release = seconds(sum(38, -12000));
            r.holdTrack = std::clamp(sum(39), -1200, 1200);
            r.decayTrack = std::clamp(sum(40), -1200, 1200);
            // The instrument's own lines count in full and the program's are added to them. Every
            // instrument starts out with 96 dB of velocity, and most say what they want instead.
            Modulator velocity;
            velocity.source = 0x502;
            velocity.target = 48;
            velocity.amount = 960;
            r.modulators = {velocity};
            for (const auto& m : z.modulators)
                if (auto* old = find(r.modulators, m))
                    old->amount = m.amount;
                else
                    r.modulators.push_back(m);
            for (const auto& m : p.modulators)
                if (auto* old = find(r.modulators, m))
                    old->amount += m.amount;
                else
                    r.modulators.push_back(m);
            // Those 96 dB are the square that every other sound here follows.
            r.veltrack = r.modulators.front().amount == 960 ? 1 : 0;
            if (r.veltrack)
                r.modulators.erase(r.modulators.begin());
            r.modulators.erase(std::remove_if(r.modulators.begin(), r.modulators.end(),
                                              [](const Modulator& m) { return m.amount == 0; }),
                               r.modulators.end());
            r.modulators.shrink_to_fit();
            for (const auto& m : r.modulators)
                if (m.target >= 8 && m.target <= 11)
                    r.filter = LowPass;
            check(b.regions.size() < maxRegions, "Over 4096 regions");
            b.regions.push_back(r);
        };
        auto attempt = [&](auto&& part)
        {
            try
            {
                part();
            }
            catch (const Skip& e)
            {
                if (!b.lost++)
                    why = e.what();
            }
        };
        presets.zones(
            index,
            [&](const Zone& p)
            {
                attempt(
                    [&]
                    {
                        unsigned instrument = p.get(41);
                        need(instrument + 1 < instruments.headers.size(), "Missing SF2 instrument");
                        instruments.zones(instrument, [&](const Zone& z) { attempt([&] { play(p, z); }); }, budget);
                    });
            },
            budget);
        check(!b.regions.empty() || why.empty(), why.c_str());
        joinSides(b.regions, cuts);
        // Better to know now that a program is too big than after reading most of it.
        size_t all = 0;
        for (const auto& cut : cuts)
            all += size_t(cut.frames) * (cut.right < 0 ? 1 : 2);
        if (all > maxPCM / sizeof(int16_t))
            throw Full();
        b.tight = low.len && all > maxPCM / sizeof(float);
        Bytes words(16384), extra(8192);
        for (const auto& cut : cuts)
        {
            Sample s;
            s.rate = cut.rate;
            Level l = b.room(cut.frames, cut.right < 0 ? 1 : 2, low.len);
            auto pieces = [&](int channel, int i, int n)
            {
                const int first = channel ? cut.right : cut.first;
                file.read(hi.pos + 2 * (first + i), words.data(), 2 * n);
                if (low.len)
                    file.read(low.pos + first + i, extra.data(), n);
            };
            if (low.len)
                l.fill(
                    [&](int i, int n, float** to)
                    {
                        for (int channel = 0; channel < l.channels; channel++)
                        {
                            pieces(channel, i, n);
                            for (int j = 0; j < n; j++)
                                to[channel][j] = (s16(&words[2 * j]) * 256 + extra[j]) * (1.f / 8388608);
                        }
                    });
            else
                for (int channel = 0; channel < l.channels; channel++)
                    for (int i = 0; i < cut.frames; i += 8192)
                    {
                        const int n = std::min(8192, cut.frames - i);
                        pieces(channel, i, n);
                        for (int j = 0; j < n; j++)
                            l.word(channel)[i + j] = int16_t(s16(&words[2 * j]));
                    }
            b.keep(s.levels, std::move(l));
            b.samples.push_back(std::move(s));
        }
    };
    string problem;
    size_t spent = 0;
    for (int tries = 1;; tries++)
    {
        try
        {
            program();
            b.prepare(rate);
            b.selected = index;
            return;
        }
        catch (const std::runtime_error& e)
        {
            if (problem.empty())
                problem = e.what();
        }
        spent += b.samples.empty() ? 0 : b.bytes;
        check(step && tries < std::min(count, 64) && spent < maxPCM, problem.c_str());
        b.samples.clear();
        b.regions.clear();
        b.laps.clear();
        for (auto& key : b.keys)
            key.clear();
        b.bytes = 0;
        b.tight = false;
        b.lost = 0;
        index = (index + step + count) % count;
    }
}
} // namespace palette
