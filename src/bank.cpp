// See docs/LICENSE.txt
#include "reader.h"
#include <tuple>
namespace palette
{
string leaf(const string& p)
{
    return p.substr(p.rfind('/') + 1);
}
string directory(const string& p)
{
    return p.substr(0, p.rfind('/') + 1);
}
string ext(const string& p)
{
    auto i = p.rfind('.');
    if (i == string::npos)
        return {};
    auto s = p.substr(i + 1);
    for (char& c : s)
        if (c >= 'A' && c <= 'Z')
            c += 32;
    return s;
}
bool validPath(const string& path)
{
    if (path.empty() || path.size() > 1023 || path.find('\0') != string::npos || path.find('\\') != string::npos)
        return false;
    size_t at = path.front() == '/';
    for (;;)
    {
        size_t next = path.find('/', at);
        auto part = path.substr(at, next - at);
        if (part.empty() || part == "." || part == "..")
            return false;
        if (next == string::npos)
            return true;
        at = next + 1;
    }
}
void Bank::reservePCM(int frames, int channels)
{
    if (frames <= 0 || size_t(frames) > (maxPCM - bytes) / sizeof(float) / channels)
        throw Full();
    bytes += size_t(frames) * channels * sizeof(float);
}
// A half-band stage before the final polyphase interpolator. Only prepare octaves
// reached by this mapping. The same PCM belongs to every region referencing it.
static void octave(const float* x, int n, float* y)
{
    // 63-tap Blackman half-band. Symmetry and alternate zeros leave sixteen pairs.
    static constexpr float h[] = {0.317054212815f,    -0.102388378895f,    0.0576399521295f,   -0.0373837887382f,
                                  0.0255210049978f,   -0.0176879812008f,   0.012209014898f,    -0.00828763816735f,
                                  0.00547733810164f,  -0.00349035321556f,  0.00211988340775f,  -0.0012067561262f,
                                  0.000625186069541f, -0.000276870495165f, 8.83299080682e-05f, -8.93792696214e-06f};
    float scale = .5f;
    for (float c : h)
        scale += 2 * c;
    for (int i = 0; i < n; i += 2)
    {
        float v = .5f * x[i];
        for (int k = 0; k < 16; k++)
        {
            int d = 2 * k + 1;
            int lo = i - d, hi = i + d;
            v += h[k] * (x[std::max(lo, 0)] + x[std::min(hi, n - 1)]);
        }
        y[i / 2] = v / scale;
    }
}
void Bank::octaves(vector<Level>& levels, size_t count)
{
    while (levels.size() < count)
    {
        const auto& old = levels.back();
        const int n = old.frames(), channels = old.right.empty() ? 1 : 2;
        reservePCM((n + 1) / 2 + 2 * Level::pad, channels);
        Level next;
        next.resize((n + 1) / 2, channels == 2);
        for (int c = 0; c < channels; c++)
            octave(old.data(c), n, next.data(c));
        levels.push_back(std::move(next));
    }
}
// Lays out the frames around a loop's seam, or a short loop over and over.
void Bank::lay(Lap& lap)
{
    const auto& all = samples[lap.sample].levels;
    const int deep = int(all.size()) - 1, length = lap.end - lap.start;
    // At any octave a window reaches 12 frames and the filters behind it 31 more.
    const int reach = 64 << deep, least = std::max(512, 128 << deep);
    lap.whole = length < least;
    lap.back = lap.whole ? length * ((least + length - 1) / length) : length;
    lap.enter = (lap.whole ? lap.start : lap.end) - reach;
    lap.leave = lap.whole ? lap.start + reach + lap.back : lap.end + reach;
    lap.base = ((lap.enter - reach) >> deep) * (1 << deep);
    const int n = lap.leave + reach - lap.base, channels = all[0].right.empty() ? 1 : 2;
    reservePCM(n + 2 * Level::pad, channels);
    Level level;
    level.resize(n, channels == 2);
    for (int c = 0; c < channels; c++)
    {
        const float* from = all[0].data(c);
        float* to = level.data(c);
        for (int i = std::max(0, -lap.base); i < n; i++)
        {
            const int t = lap.base + i;
            to[i] = from[t < lap.end ? t : lap.start + (t - lap.start) % length];
        }
    }
    lap.levels.push_back(std::move(level));
    octaves(lap.levels, all.size());
}
// Regions that can answer the same note count their notes together. A melody then moves through the
// takes of an instrument from key to key, and a kick and a snare each go through their own.
void Bank::takeTurns()
{
    vector<int> up(regions.size()), number(regions.size(), -1);
    for (size_t i = 0; i < up.size(); i++)
        up[i] = int(i);
    auto root = [&](int i)
    {
        while (up[i] != i)
            i = up[i] = up[up[i]];
        return i;
    };
    for (size_t i = 0; i < regions.size(); i++)
    {
        const auto& a = regions[i];
        if (a.round < 2)
            continue;
        // Two overlapping ranges always share the lowest key of one of them.
        for (int j : keys[a.lo])
        {
            const auto& b = regions[j];
            if (b.round > 1 && a.lv <= b.hv && b.lv <= a.hv && a.randLo < b.randHi && b.randLo < a.randHi &&
                (a.switches < 0 || a.switches != b.switches || a.switchKey == b.switchKey))
                up[root(j)] = root(int(i));
        }
    }
    for (size_t i = 0; i < regions.size(); i++)
        if (regions[i].round > 1)
        {
            int& n = number[root(int(i))];
            if (n < 0)
                n = sets++;
            regions[i].set = n;
        }
}
void Bank::prepare(double rate)
{
    check(!regions.empty(), "No playable regions");
    check(regions.size() <= maxRegions, "Over 4096 regions");
    vector<double> speeds(samples.size(), 0);
    for (size_t i = 0; i < regions.size(); i++)
    {
        auto& r = regions[i];
        auto& s = samples.at(r.sample);
        int n = s.levels[0].frames();
        if (!r.end)
            r.end = n;
        check(r.offset >= 0 && r.offset < r.end && r.end <= n, "Invalid sample range");
        if (r.loop >= Sustain)
            check(r.loopStart >= 0 && r.loopEnd > r.loopStart && r.loopEnd <= r.end && r.offset < r.loopEnd,
                  "Invalid loop");
        r.filterWidth = 1.4142136f * gain(-r.resonance);
        check(r.lo >= 0 && r.hi <= 127 && r.hi >= r.lo && r.lv >= 0 && r.hv <= 127 && r.hv >= r.lv, "Invalid mapping");
        for (int k = r.lo; k <= r.hi; k++)
        {
            check(keys[k].size() < 256, "Over 256 zones on a key");
            keys[k].push_back((unsigned short)i);
        }
        int top = r.fixed >= 0 ? r.fixed : (r.keytrack >= 0 ? r.hi : r.lo);
        float up = 300;
        for (const auto& env : r.env)
            up += std::max(0.f, env.toPitch);
        for (const auto& lfo : r.lfo)
            up += std::abs(lfo.toPitch);
        float more = 0;
        for (const auto& m : r.modulators)
            if (m.target == 51 || m.target == 52 || (m.target >= 5 && m.target <= 7))
                more += std::abs(m.amount) * (m.target == 51 ? 100 : 1);
        up += std::min(more, 24000.f);
        double ratio = s.rate / rate * std::exp2(((top - r.root) * r.keytrack + r.tune + up) / 1200.);
        speeds[r.sample] = std::max(speeds[r.sample], ratio);
    }
    takeTurns();
    for (size_t i = 0; i < samples.size(); i++)
    {
        size_t count = 1;
        for (double ratio = speeds[i]; ratio > 2 && count < 9; ratio *= .5)
            count++;
        octaves(samples[i].levels, count);
    }
    std::map<std::tuple<int, int, int>, int> known;
    for (auto& r : regions)
        if (r.loop >= Sustain)
        {
            auto entry = known.emplace(std::make_tuple(r.sample, r.loopStart, r.loopEnd), int(laps.size()));
            r.lap = entry.first->second;
            if (!entry.second)
                continue;
            laps.emplace_back();
            laps.back().sample = r.sample;
            laps.back().start = r.loopStart;
            laps.back().end = r.loopEnd;
            lay(laps.back());
        }
}
std::unique_ptr<Bank> load(const string& path, int index, double rate, int step)
{
    auto b = std::make_unique<Bank>();
    if (path.empty())
        builtIn(*b, index);
    else
    {
        check(validPath(path), "Invalid path");
        File f(path);
        if (ext(path) == "sf2")
        {
            soundFont(*b, f, index, step, rate);
            return b;
        }
        if (ext(path) == "sfz")
        {
            check(index == 0);
            sfz(*b, f, path);
        }
        else
            check(false, "Choose SF2 or SFZ");
    }
    b->selected = index;
    b->prepare(rate);
    return b;
}

// Short, original harmonic samples with an integral number of cycles per
// loop. The same voice, envelope and pitch paths play these and user banks.
void builtIn(Bank& b, int index)
{
    for (const auto& study : studies)
        b.patches.push_back({study.name});
    check(index >= 0 && index < int(b.patches.size()), "Unknown study");
    static constexpr float partials[][9] = {
        {1, .33f, .24f, .07f, .08f, .03f, .06f, .03f, .02f},   {1, .04f, .28f, .002f, .25f, 0, .11f, 0, .14f},
        {1, .65f, .44f, .39f, .24f, .2f, .16f, .1f, .07f},     {1, .18f, .39f, .29f, .08f, .17f, .04f, .13f, .08f},
        {1, .04f, .55f, .04f, .24f, .025f, .17f, .015f, .11f}, {1, .25f, .32f, .065f, .033f, .13f, .12f, .15f, .026f}};
    static constexpr float env[][4] = {{.002f, 2.6f, .10f, .52f}, {.008f, 4, .02f, 1.6f},   {.14f, 1, .79f, .58f},
                                       {.001f, 1.35f, 0, .14f},   {.021f, .6f, .65f, .16f}, {.32f, 1.8f, .64f, 1.2f}};
    for (int key = 24; key <= 120; key += 12)
    {
        double hz = 440 * std::exp2((key - 69) / 12.);
        int count = std::max(1, int(hz * .09)), n = int(std::round(count * 44100 / hz));
        Sample s;
        Level l;
        b.reservePCM(n, 1);
        l.resize(n, false);
        for (int h = 1; h <= 9 && h * hz < 15500; h++)
        {
            double phase = h * h * .61;
            for (int i = 0; i < n; i++)
                l.data()[i] += .465f * partials[index][h - 1] * std::sin(phase + 6.283185307179586 * i * count * h / n);
        }
        s.levels.push_back(std::move(l));
        Region r;
        r.root = key;
        r.lo = key == 24 ? 0 : key - 6;
        r.hi = key == 120 ? 127 : key + 5;
        r.tune = 1200 * std::log2(hz * n / (44100. * count));
        r.loop = Continuous;
        r.loopEnd = n;
        r.sample = int(b.samples.size());
        r.attack = env[index][0];
        r.decay = env[index][1];
        r.sustain = env[index][2];
        r.release = env[index][3];
        b.regions.push_back(r);
        b.samples.push_back(std::move(s));
    }
}
} // namespace palette
