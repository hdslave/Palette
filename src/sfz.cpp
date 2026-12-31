// See docs/LICENSE.txt
#include "reader.h"
#include "../external/dr_flac.h"
#include <climits>
#include <cstdlib>
#include <cctype>
#include <cerrno>
namespace palette
{
namespace
{
Sample flac(Bank& bank, const string& path)
{
    struct stat st{};
    check(!stat(path.c_str(), &st) && S_ISREG(st.st_mode), "Missing FLAC");
    std::unique_ptr<drflac, decltype(&drflac_close)> f(drflac_open_file(path.c_str(), nullptr), drflac_close);
    check(f && f->totalPCMFrameCount && f->totalPCMFrameCount <= maxPCM / sizeof(int16_t) &&
              (f->channels == 1 || f->channels == 2) && f->sampleRate >= 400 && f->sampleRate <= 384000,
          "Invalid or oversized FLAC");
    Sample s;
    s.rate = f->sampleRate;
    int n = int(f->totalPCMFrameCount), nc = f->channels;
    const bool fine = f->bitsPerSample > 16;
    Level l = bank.room(n, nc, fine);
    if (fine)
    {
        vector<float> all(4096 * nc);
        l.fill(
            [&](int i, int m, float** to)
            {
                check(i || drflac_seek_to_pcm_frame(f.get(), 0), "Short FLAC read");
                check(drflac_read_pcm_frames_f32(f.get(), m, all.data()) == unsigned(m), "Short FLAC read");
                for (int c = 0; c < nc; c++)
                    for (int j = 0; j < m; j++)
                        to[c][j] = all[j * nc + c];
            });
    }
    else
    {
        vector<int16_t> all(4096 * nc);
        for (int i = 0; i < n; i += 4096)
        {
            const int m = std::min(4096, n - i);
            check(drflac_read_pcm_frames_s16(f.get(), m, all.data()) == unsigned(m), "Short FLAC read");
            for (int c = 0; c < nc; c++)
                for (int j = 0; j < m; j++)
                    l.word(c)[i + j] = all[j * nc + c];
        }
    }
    bank.keep(s.levels, std::move(l));
    return s;
}
Sample wave(Bank& b, const string& path)
{
    File f(path);
    Chunk fmt, pcm, smpl;
    f.walk(f.riff("WAVE"),
           [&](const string& name, Chunk c)
           {
               if (name == "fmt ")
                   fmt = c;
               if (name == "data")
                   pcm = c;
               if (name == "smpl")
                   smpl = c;
           });
    auto v = f.bytes(fmt, 1024);
    check(v.size() >= 16);
    int code = u16(&v[0]), nc = u16(&v[2]), rate = int(u32(&v[4])), stride = u16(&v[12]), bits = u16(&v[14]);
    if (code == 65534 && v.size() >= 40)
        code = u16(&v[24]);
    check(((code == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) || (code == 3 && bits == 32)) &&
              (nc == 1 || nc == 2) && stride == nc * bits / 8 && rate >= 400 && rate <= 384000,
          "Unsupported WAV");
    int n = int(pcm.len / stride);
    check(n > 0, "Empty WAV");
    Level l = b.room(n, nc, bits > 16);
    Sample s;
    s.rate = rate;
    if (smpl.len >= 36)
    {
        uint8_t h[60];
        f.read(smpl.pos, h, std::min(smpl.len, 60u));
        if (u32(h + 12) < 128)
        {
            // The pitch fraction is unsigned: the part of a semitone that lies above the note.
            s.root = int(u32(h + 12));
            s.fine = float(-100. / 4294967296. * u32(h + 16));
        }
        if (smpl.len >= 60 && u32(h + 28) > 0 && u32(h + 40) == 0 && u32(h + 44) < u32(h + 48) &&
            u32(h + 48) <= unsigned(n))
        {
            s.begin = int(u32(h + 44));
            s.end = std::min(int(u32(h + 48)) + 1, n);
        }
    }
    Bytes bytes(4096 * stride);
    if (bits > 16)
        l.fill(
            [&](int i, int m, float** to)
            {
                f.read(pcm.pos + i * stride, bytes.data(), m * stride);
                for (int c = 0; c < nc; c++)
                {
                    auto p = bytes.data() + c * bits / 8;
                    for (int j = 0; j < m; j++, p += stride)
                        if (bits == 24)
                            to[c][j] = (s16(p + 1) * 256 + p[0]) * (1.f / 8388608);
                        else if (code == 1)
                            to[c][j] = int32_t(u32(p)) * (1.f / 2147483648.f);
                        else
                        {
                            float x;
                            std::memcpy(&x, p, 4);
                            check(std::isfinite(x) && std::abs(x) <= 16, "Invalid float WAV");
                            to[c][j] = x;
                        }
                }
            });
    else
        for (int i = 0; i < n; i += 4096)
        {
            const int m = std::min(4096, n - i);
            f.read(pcm.pos + i * stride, bytes.data(), m * stride);
            for (int c = 0; c < nc; c++)
            {
                auto p = bytes.data() + c * bits / 8;
                for (int j = i; j < i + m; j++, p += stride)
                    l.word(c)[j] = bits == 8 ? int16_t((*p - 128) * 256) : int16_t(s16(p));
            }
        }
    b.keep(s.levels, std::move(l));
    return s;
}

string fullPath(const string& path)
{
    char out[PATH_MAX];
    need(path.size() < PATH_MAX && realpath(path.c_str(), out), "Missing SFZ file or sample");
    return out;
}
string lower(string s)
{
    for (char& c : s)
        if (c >= 'A' && c <= 'Z')
            c += 32;
    return s;
}
bool blank(char c)
{
    return std::isspace((unsigned char)c);
}
bool ident(char c)
{
    return c == '_' || std::isalnum((unsigned char)c);
}
string trim(const string& s)
{
    auto a = s.find_first_not_of(" \t\r\n");
    if (a == string::npos)
        return {};
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}
// The number a value starts with, kept in range. Text behind it, such as a unit, is left alone.
double number(const string& s, double lo, double hi)
{
    char* p = nullptr;
    double x = strtod(s.c_str(), &p);
    need(p != s.c_str() && std::isfinite(x), "Bad SFZ value");
    return std::clamp(x, lo, hi);
}
// A note by number or name. -1 stands for "no key": such a region waits for something else than a note.
int key(const string& text)
{
    string s = lower(text);
    size_t i = string("c d ef g a b").find(s[0]);
    if (i == string::npos)
        return int(number(s, -1, 127));
    int k = int(i);
    size_t p = 1;
    if (s[p] == '#')
    {
        k++;
        p++;
    }
    else if (s[p] == 'b')
    {
        k--;
        p++;
    }
    return std::clamp(k + (int(number(s.substr(p), -2, 10)) + 1) * 12, 0, 127);
}
// "locc64" with "locc" gives 64. -1 when the name is not that opcode.
int controller(const string& name, const char* prefix)
{
    size_t n = strlen(prefix);
    if (name.compare(0, n, prefix) || name.size() == n || name.size() > n + 3 ||
        name.find_first_not_of("0123456789", n) != string::npos)
        return -1;
    return atoi(name.c_str() + n);
}
enum Origin
{
    Global,
    Master,
    Group,
    Origins
};
struct Zone
{
    Region r;
    string sample;
    int mode = -1, swLo = 0, swHi = 127, swFirst = -1;
    // Levels and tunings that the enclosing headers add to the region's own.
    float volume = 0, amplitude = 1, transpose = 0, fine = 0, wait = 0, cross = 0, offTime = -1;
    enum
    {
        Unsaid,
        Fast,
        Normal,
        Time
    } off = Unsaid;
    std::array<float, Origins> moreVolume{}, moreAmplitude{{1, 1, 1}}, moreFine{};
    std::map<int, std::pair<float, float>> conditions;
    std::map<int, float> curve;
    float cutoff = 0;
    Filter filter = LowPass;
    bool rootFromSample = false, everyKey = true;
    const char* never = nullptr;
};
struct Parser
{
    Bank& b;
    string base, root, prefix, why;
    std::map<string, int> ids;
    std::map<string, string> places;
    std::map<string, bool> houses;
    vector<string> reading;
    int tries = 0;
    std::map<string, string> defines;
    std::map<int, float> controllers{{7, 100}, {10, 64}, {11, 127}};
    size_t total = 0, opcodes = 0;
    int shift[2]{};
    Zone global, master, group, z;
    string section;
    Parser(Bank& bank, const string& path) : b(bank), base(directory(fullPath(path))), root(base)
    {
        // A kit can share ../Samples within the player's Samples tree.
        auto i = base.find("/Samples/");
        if (i != string::npos)
            root = base.substr(0, i + 9);
        reading.push_back(fullPath(path));
    }
    // `path` without the folders that it goes into and out of again: "Keys/Old/../A4.wav" is "Keys/A4.wav", also
    // when there is no Old.
    static string direct(const string& path)
    {
        string out;
        for (size_t at = 0; at < path.size();)
        {
            const size_t next = std::min(path.find('/', at), path.size());
            const string part = path.substr(at, next - at);
            if (part == "..")
                out.erase(std::min(out.rfind('/'), out.size()));
            else if (!part.empty() && part != ".")
                out += '/' + part;
            at = next + 1;
        }
        return out;
    }
    // Where a file that this one names is. Kits get moved, and some name their samples by a folder on the
    // computer they were made on. So a file that is not there is looked for by the last parts of its path,
    // as many as possible, in this folder and then in the ones around it. A bare name only counts here.
    // The text that comes before the name is a folder, but its last stroke is often left out.
    string search(const string& before, const string& name)
    {
        vector<string> names{before + name};
        if (!before.empty() && !strchr("/\\", before.back()))
            names.push_back(before + '/' + name);
        const char* why = "Missing SFZ file or sample";
        string path;
        auto found = [&](const string& place)
        {
            struct stat st{};
            if (place.size() >= PATH_MAX || stat(place.c_str(), &st) || !S_ISREG(st.st_mode))
                return false;
            path = fullPath(place);
            if (path.compare(0, root.size(), root) == 0)
                return true;
            why = "Sample outside library";
            return false;
        };
        const auto below = [](const string& text)
        { return !text.empty() && text[0] != '/' && text.find(':') == string::npos; };
        for (auto& text : names)
        {
            std::replace(text.begin(), text.end(), '\\', '/');
            if (below(text) && found(base + text))
                return path;
        }
        // Only now, since a path that works is the right one. With the stroke first: "Drums../" is no folder.
        for (auto text = names.rbegin(); text != names.rend(); ++text)
            if (below(*text) && text->find("../") != string::npos && found(direct(base + *text)))
                return path;
        for (const auto& text : names)
        {
            vector<string> parts;
            for (size_t at = 0; at < text.size();)
            {
                const size_t next = std::min(text.find('/', at), text.size());
                const string part = text.substr(at, next - at);
                if (!part.empty() && part != "." && part != ".." && part.find(':') == string::npos)
                    parts.push_back(part);
                at = next + 1;
            }
            for (size_t first = parts.size() - std::min<size_t>(parts.size(), 6); first < parts.size(); first++)
            {
                string tail = parts[first];
                for (size_t i = first + 1; i < parts.size(); i++)
                    tail += '/' + parts[i];
                for (string folder = base;; folder = directory(folder.substr(0, folder.size() - 1)))
                {
                    // Thousands of lost files share a few folders. A file that nobody could want stops the search.
                    const string place = folder + tail;
                    const auto house = place.size() < 1024 && tries < 16384 ? houses.emplace(directory(place), false)
                                                                            : std::make_pair(houses.end(), false);
                    if (house.second)
                    {
                        struct stat st{};
                        tries++;
                        house.first->second = !stat(house.first->first.c_str(), &st) && S_ISDIR(st.st_mode);
                    }
                    if (house.first != houses.end() && house.first->second)
                    {
                        tries++;
                        // An include is not in a file that is still being read.
                        if (found(place) && std::find(reading.begin(), reading.end(), path) == reading.end())
                            return path;
                    }
                    if (folder.size() <= root.size() || first + 1 == parts.size())
                        break;
                }
            }
        }
        throw Skip(why);
    }
    int sample(const string& name)
    {
        const auto known = places.emplace(prefix + '\n' + name, "");
        auto& file = known.first->second;
        if (known.second)
            file = search(prefix, name);
        need(!file.empty(), "Missing SFZ file or sample");
        auto it = ids.find(file);
        if (it == ids.end())
        {
            int id = -1;
            try
            {
                b.samples.push_back(ext(file) == "flac" ? flac(b, file) : wave(b, file));
                id = int(b.samples.size()) - 1;
            }
            catch (const Full&)
            {
                throw;
            }
            catch (const std::runtime_error& e)
            {
                if (why.empty())
                    why = e.what();
            }
            it = ids.emplace(file, id).first;
        }
        need(it->second >= 0, "Damaged sample");
        return it->second;
    }
    void emit()
    {
        if (section != "region")
            return;
        try
        {
            region();
        }
        catch (const Skip& e)
        {
            b.lost++;
            if (why.empty())
                why = e.what();
        }
    }
    void region()
    {
        auto r = z.r;
        need(!z.never, z.never);
        need(!z.sample.empty(), "Region without sample");
        for (const auto& c : z.conditions)
        {
            auto it = controllers.find(c.first);
            float now = it == controllers.end() ? 0 : it->second;
            if (now < c.second.first || now > c.second.second)
                return;
        }
        // Generated waves are not played. Silence is not missed.
        if (z.sample == "*silence" || r.end < 0)
            return;
        need(z.sample[0] != '*', "Generated SFZ waves");
        need(r.lo >= 0 && r.hi >= 0, "Regions without a key");
        if (r.lo > r.hi || r.lv > r.hv || r.position > r.round)
            return;
        r.sample = sample(z.sample);
        const auto& s = b.samples[r.sample];
        const int n = s.levels[0].frames(), move = 12 * shift[0] + shift[1];
        r.end = r.end ? std::min(r.end, n) : n;
        need(r.offset < r.end, "Offset past the sample");
        r.loop = z.mode < 0 ? (s.end ? Continuous : Dry) : Loop(z.mode);
        if (r.loop >= Sustain)
        {
            if (r.loopStart < 0)
                r.loopStart = s.begin;
            r.loopEnd = std::min(r.loopEnd ? r.loopEnd : s.end ? s.end : r.end, r.end);
            if (r.loopEnd <= r.loopStart || r.loopEnd <= r.offset)
                r.loop = Dry;
        }
        if (r.loop < Sustain)
            r.loopStart = r.loopEnd = 0;
        r.cross = std::min({int(z.cross * s.rate), r.loopStart, r.loopEnd - r.loopStart});
        float fine = 0, volume = z.volume, amplitude = z.amplitude;
        if (z.rootFromSample && s.root >= 0)
        {
            r.root = s.root;
            fine = s.fine;
        }
        else
            r.root += move;
        if (!z.everyKey)
        {
            r.lo += move;
            r.hi = std::min(r.hi + move, 127);
            if (r.hi < std::max(r.lo, 0))
                return;
            r.lo = std::max(r.lo, 0);
        }
        for (int i = 0; i < Origins; i++)
        {
            fine += z.moreFine[i];
            volume += z.moreVolume[i];
            amplitude *= z.moreAmplitude[i];
        }
        r.tune = 100 * z.transpose + z.fine + fine;
        r.gain = gain(volume) * amplitude;
        r.delay += z.wait;
        if (z.off == Zone::Normal)
            r.offTime = -1;
        else if (z.off == Zone::Time || (z.off == Zone::Unsaid && z.offTime >= 0))
            r.offTime = z.offTime < 0 ? .006f : z.offTime;
        if (!z.curve.empty())
        {
            // Straight lines from one stated velocity to the next, from silence at 0 up to 1 at 127.
            auto points = z.curve;
            points.emplace(0, 0.f);
            points.emplace(127, 1.f);
            std::array<float, 128> curve{};
            for (auto to = std::next(points.begin()), from = points.begin(); to != points.end(); from = to++)
                for (int v = from->first; v <= to->first; v++)
                    curve[v] = from->second + (to->second - from->second) * (v - from->first) / (to->first - from->first);
            if (b.curves.empty() || b.curves.back() != curve)
                b.curves.push_back(curve);
            r.curve = int(b.curves.size()) - 1;
        }
        r.filter = z.cutoff > 0 ? z.filter : Open;
        r.cutoff = 1200 * std::log2(std::max(z.cutoff, 1.f) / 8.176f);
        if (r.switchKey >= 0)
        {
            int lo = std::clamp(z.swLo + move, 0, 127), hi = std::clamp(z.swHi + move, 0, 127);
            r.switchKey = std::clamp(r.switchKey + move, 0, 127);
            size_t i = 0;
            while (i < b.switches.size() && (b.switches[i].lo != lo || b.switches[i].hi != hi))
                i++;
            need(i < 8, "Over 8 sets of key switches");
            if (i == b.switches.size())
            {
                b.switches.push_back({lo, hi, -1, {}});
                // Without a stated choice the first articulation is on: pads that stay silent look broken.
                b.switches[i].first = r.switchKey;
            }
            if (z.swFirst >= 0)
                b.switches[i].first = std::clamp(z.swFirst + move, 0, 127);
            b.switches[i].used[r.switchKey] = true;
            r.switches = int(i);
        }
        check(b.regions.size() < maxRegions, "Over 4096 regions");
        b.regions.push_back(r);
    }
    void header(const string& name)
    {
        emit();
        if (section == "global")
            global = master = group = z;
        if (section == "master")
            master = group = z;
        if (section == "group")
            group = z;
        section = name;
        if (name == "global")
        {
            z = {};
            z.r.loopStart = -1;
        }
        else if (name == "master")
            z = global;
        else if (name == "group")
            z = master;
        else if (name == "region")
            z = group;
        else if (name == "control")
            prefix.clear();
        else
            b.skipped++;
    }
    void op(const string& k, const string& x)
    {
        try
        {
            if (section == "control")
                setting(k, x);
            else if (section == "global" || section == "master" || section == "group" || section == "region")
                zone(k, x);
        }
        catch (const Skip&)
        {
            b.skipped++;
        }
    }
    void setting(const string& k, const string& x)
    {
        int cc = controller(k, "set_cc"), fine = controller(k, "set_hdcc");
        if (k == "default_path")
            prefix = x;
        else if (k == "octave_offset")
            shift[0] = int(number(x, -10, 10));
        else if (k == "note_offset")
            shift[1] = int(number(x, -127, 127));
        else if (cc >= 0)
            controllers[cc] = float(number(x, 0, 127));
        else if (fine >= 0)
            controllers[fine] = float(number(x, 0, 1) * 127);
        else if (k.rfind("label_", 0) != 0)
            b.skipped++;
    }
    // Opcodes that keep a region quiet until something this player does not follow, by what it is.
    static const char* waiting(const string& k, const string& x)
    {
        if (k == "trigger")
            return x == "attack" || x == "first" ? nullptr : "Only attack triggers";
        if (k == "sw_down" || k == "sw_previous")
            return "Held key switches";
        for (auto prefix : {"on_locc", "on_hicc", "start_locc", "start_hicc", "on_lohdcc", "on_hihdcc", "start_lohdcc",
                            "start_hihdcc"})
            if (controller(k, prefix) >= 0)
                return "Controller triggers";
        return nullptr;
    }
    bool condition(const string& k, const string& x)
    {
        int lo = controller(k, "locc"), hi = controller(k, "hicc");
        float scale = 1;
        if (lo < 0 && hi < 0)
        {
            lo = controller(k, "lohdcc");
            hi = controller(k, "hihdcc");
            scale = 127;
        }
        // Bend and pressure rest at zero, like a controller nobody has moved.
        static const char* const resting[][2] = {
            {"lobend", "hibend"}, {"lochanaft", "hichanaft"}, {"lopolyaft", "hipolyaft"}};
        for (int i = 0; i < 3; i++)
        {
            if (k == resting[i][0])
                lo = 1000 + i;
            if (k == resting[i][1])
                hi = 1000 + i;
        }
        if (lo < 0 && hi < 0)
            return false;
        float v = float(number(x, -8192, 8192)) * scale;
        auto& c = z.conditions.emplace(std::max(lo, hi), std::make_pair(-8192.f, 8192.f)).first->second;
        (lo >= 0 ? c.first : c.second) = v;
        return true;
    }
    // fileg_, pitcheg_, pitchlfo_, fillfo_ and amplfo_.
    bool movement(const string& k, const string& x)
    {
        static const char* const envs[] = {"fileg_", "pitcheg_"};
        static const char* const waves[] = {"pitchlfo_", "fillfo_", "amplfo_"};
        auto val = [&](double lo, double hi) { return float(number(x, lo, hi)); };
        for (int i = 0; i < 2; i++)
        {
            size_t n = strlen(envs[i]);
            if (k.compare(0, n, envs[i]))
                continue;
            auto& e = z.r.env[i];
            string rest = k.substr(n);
            if (rest == "delay")
                e.delay = val(0, 100);
            else if (rest == "attack")
                e.attack = val(0, 100);
            else if (rest == "hold")
                e.hold = val(0, 100);
            else if (rest == "decay")
                e.decay = val(0, 100);
            else if (rest == "sustain")
                e.sustain = val(0, 100) * .01f;
            else if (rest == "release")
                e.release = val(0, 100);
            else if (rest == "depth")
                (i ? e.toPitch : e.toFilter) = val(-12000, 12000);
            else
                return false;
            return true;
        }
        for (int i = 0; i < 3; i++)
        {
            size_t n = strlen(waves[i]);
            if (k.compare(0, n, waves[i]))
                continue;
            auto& w = z.r.lfo[i];
            string rest = k.substr(n);
            if (rest == "delay")
                w.delay = val(0, 100);
            else if (rest == "fade")
                w.fade = val(0, 100);
            else if (rest == "freq")
                w.rate = val(0, 20);
            else if (rest == "depth" && i == 2)
                w.toVolume = val(-10, 10);
            else if (rest == "depth")
                (i ? w.toFilter : w.toPitch) = val(-12000, 12000);
            else
                return false;
            return true;
        }
        return false;
    }
    // group_volume and the like: a level or tuning that belongs to one enclosing header.
    bool enclosing(const string& k, const string& x)
    {
        static const char* const names[] = {"global_", "master_", "group_"};
        for (int i = 0; i < Origins; i++)
        {
            size_t n = strlen(names[i]);
            if (k.compare(0, n, names[i]))
                continue;
            string rest = k.substr(n);
            if (rest == "volume")
                z.moreVolume[i] = float(number(x, -144, 24));
            else if (rest == "amplitude")
                z.moreAmplitude[i] = float(number(x, 0, 1000)) * .01f;
            else if (rest == "tune")
                z.moreFine[i] = float(number(x, -9600, 9600));
            else
                return false;
            return true;
        }
        return false;
    }
    void zone(const string& k, const string& x)
    {
        auto& r = z.r;
        auto val = [&](double lo, double hi) { return float(number(x, lo, hi)); };
        auto vel = [&]() { return int(number(x, 0, 127)); };
        auto frame = [&](int lo = 0) { return int(number(x, lo, 2147483646)); };
        if (k == "sample")
            z.sample = x;
        else if (k == "key")
        {
            r.lo = r.hi = r.root = key(x);
            z.rootFromSample = z.everyKey = false;
        }
        else if (k == "lokey")
        {
            r.lo = key(x);
            // -1 to a key above is the bottom of the keyboard. -1 to -1 is no key at all.
            if (r.lo < 0 && r.hi >= 0 && r.hi < 127)
                r.lo = 0;
            z.everyKey = false;
        }
        else if (k == "hikey")
        {
            r.hi = key(x);
            z.everyKey = false;
        }
        else if (k == "pitch_keycenter")
        {
            z.rootFromSample = x == "sample";
            if (!z.rootFromSample)
                r.root = std::max(0, key(x));
        }
        else if (k == "lovel")
            r.lv = vel();
        else if (k == "hivel")
            r.hv = vel();
        else if (k == "xfin_lovel")
            r.fadeInLo = vel();
        else if (k == "xfin_hivel")
            r.fadeInHi = vel();
        else if (k == "xfout_lovel")
            r.fadeOutLo = vel();
        else if (k == "xfout_hivel")
            r.fadeOutHi = vel();
        else if (k == "lorand")
            r.randLo = val(0, 1);
        else if (k == "hirand")
            r.randHi = val(0, 1);
        else if (k == "sw_lokey")
            z.swLo = std::max(0, key(x));
        else if (k == "sw_hikey")
            z.swHi = std::max(0, key(x));
        else if (k == "sw_last")
            r.switchKey = key(x);
        else if (k == "sw_default")
            z.swFirst = key(x);
        else if (k == "sw_label")
            ;
        else if (k == "pitch_keytrack")
            r.keytrack = val(-1200, 1200);
        else if (k == "transpose")
            z.transpose = val(-127, 127);
        else if (k == "tune" || k == "pitch")
            z.fine = val(-9600, 9600);
        else if (k == "volume")
            z.volume = val(-144, 24);
        else if (k == "amplitude")
            z.amplitude = val(0, 1000) * .01f;
        else if (k == "pan")
            r.pan = val(-100, 100) * .01f;
        else if (k == "amp_veltrack")
            r.veltrack = val(-100, 100) * .01f;
        else if (k == "amp_keytrack")
            r.levelKey = val(-96, 12);
        else if (k == "amp_keycenter")
            r.levelCenter = std::max(0, key(x));
        else if (const int point = controller(k, "amp_velcurve_"); point >= 0 && point < 128)
            z.curve[point] = val(0, 1);
        else if (k == "cutoff")
            z.cutoff = val(0, 96000);
        else if (k == "resonance")
            r.resonance = val(0, 40);
        else if (k == "fil_keytrack")
            r.filterKey = val(0, 1200);
        else if (k == "fil_keycenter")
            r.filterCenter = std::max(0, key(x));
        else if (k == "fil_veltrack")
            r.filterVelocity = val(-9600, 9600);
        else if (k == "fil_type")
        {
            // The steeper low-passes play as the 12 dB one. A shape without a match stays open.
            z.filter = x == "lpf_1p"   ? LowPass1
                       : x == "hpf_1p" ? HighPass1
                       : x == "hpf_2p" ? HighPass
                       : x == "bpf_2p" ? BandPass
                       : x.compare(0, 3, "lpf") ? Open
                                                : LowPass;
            if (z.filter == Open)
                b.skipped++;
        }
        else if (k == "delay")
            z.wait = val(0, 100);
        else if (k == "ampeg_delay")
            r.delay = val(0, 100);
        else if (k == "ampeg_attack")
            r.attack = val(0, 100);
        else if (k == "ampeg_hold")
            r.hold = val(0, 100);
        else if (k == "ampeg_decay")
            r.decay = val(0, 100);
        else if (k == "ampeg_sustain")
            r.sustain = val(0, 100) * .01f;
        else if (k == "ampeg_release")
            r.release = val(0, 100);
        else if (k == "offset")
            r.offset = frame();
        else if (k == "end")
        {
            int last = frame(-1);
            r.end = last < 0 ? -1 : last + 1;
        }
        else if (k == "loop_start" || k == "loopstart")
            r.loopStart = frame();
        else if (k == "loop_end" || k == "loopend")
        {
            int last = frame();
            r.loopEnd = last ? last + 1 : 0;
        }
        else if (k == "loop_mode" || k == "loopmode")
        {
            static const char* const modes[] = {"no_loop", "one_shot", "loop_sustain", "loop_continuous"};
            int found = -1;
            for (int i = 0; i < 4; i++)
                if (x == modes[i])
                    found = i;
            need(found >= 0, "Unknown loop mode");
            z.mode = found;
        }
        else if (k == "loop_crossfade" || k == "loopcrossfade")
            z.cross = val(0, 100);
        else if (k == "off_mode")
        {
            need(x == "fast" || x == "normal" || x == "time", "Unknown off mode");
            z.off = x == "fast" ? Zone::Fast : x == "normal" ? Zone::Normal : Zone::Time;
        }
        else if (k == "off_time")
            z.offTime = val(0, 100);
        else if (k == "group" || k == "polyphony_group")
            r.group = frame(-2147483647);
        else if (k == "off_by" || k == "offby")
            r.offBy = frame(-2147483647);
        else if (k == "seq_length")
            r.round = int(number(x, 1, 128));
        else if (k == "seq_position")
            r.position = int(number(x, 1, 128));
        else if (auto what = waiting(k, x))
            z.never = what;
        else if (k == "trigger")
            z.never = nullptr;
        else if (!movement(k, x) && !condition(k, x) && !enclosing(k, x))
            b.skipped++;
    }
    // Every $name, by the longest one that is defined. "$KEYS" with only $KEY defined is its value and an S.
    string expand(const string& text)
    {
        if (text.find('$') == string::npos)
            return text;
        string out;
        for (size_t i = 0; i < text.size();)
        {
            size_t n = 1;
            while (text[i] == '$' && i + n < text.size() && ident(text[i + n]))
                n++;
            auto it = defines.end();
            while (n > 1 && (it = defines.find(text.substr(i, n))) == defines.end())
                n--;
            if (n > 1)
                out += it->second;
            else
                out += text[i];
            i += n;
            check(out.size() < 2048, "SFZ value too long");
        }
        return out;
    }
    void directive(const string& line, size_t& p, int depth)
    {
        if (line.rfind("#include", 0) == 0)
        {
            auto a = line.find('"'), d = line.rfind('"');
            const size_t open = reading.size();
            try
            {
                need(a != string::npos && a < d, "Bad SFZ include");
                reading.push_back(search("", expand(line.substr(a + 1, d - a - 1))));
                File part(reading.back());
                parse(part, depth + 1);
            }
            catch (const Skip& e)
            {
                b.lost++;
                if (why.empty())
                    why = e.what();
            }
            reading.resize(open);
        }
        else if (line.rfind("#define", 0) == 0)
        {
            // Two words. What follows them on the line, a comment or another opcode, is read as usual.
            auto name = line.find_first_not_of(" \t", 7), stop = line.find_first_of(" \t", name);
            auto value = line.find_first_not_of(" \t", stop), end = line.find_first_of(" \t\r", value);
            if (name == string::npos || line[name] != '$' || value == string::npos)
            {
                b.skipped++;
                return;
            }
            end = std::min(end, line.size());
            check(defines.size() < 1024 && end < 1024, "Too many SFZ macros");
            defines[line.substr(name, stop - name)] = expand(line.substr(value, end - value));
            p -= line.size() - end;
        }
        else
            b.skipped++;
    }
    // Paths can include whitespace. A new assignment, not the first space,
    // ends an unquoted sample name. Nested includes share the mapping context.
    void parse(File& f, int depth = 0)
    {
        check(depth <= 6 && (total += f.length) <= 2097152, "SFZ too large or recursive");
        auto bytes = f.bytes({0, f.length});
        string text(bytes.begin(), bytes.end());
        check(text.find('\0') == string::npos, "Bad SFZ encoding");
        if (text.compare(0, 3, "\xef\xbb\xbf") == 0)
            text.erase(0, 3);
        // Old Mac files end a line with a lone CR.
        std::replace(text.begin(), text.end(), '\r', '\n');
        size_t p = 0;
        auto name = [](char c) { return ident(c) || c == '$'; };
        while (p < text.size())
        {
            while (p < text.size() && blank(text[p]))
                p++;
            if (p == text.size())
                break;
            if (text.compare(p, 2, "//") == 0)
            {
                p = std::min(text.find('\n', p), text.size());
                continue;
            }
            if (text.compare(p, 2, "/*") == 0)
            {
                p = text.find("*/", p + 2);
                p = p == string::npos ? text.size() : p + 2;
                continue;
            }
            if (text[p] == '#')
            {
                size_t end = std::min(text.find_first_of("\r\n", p), text.size());
                string line = text.substr(p, end - p);
                p = end;
                directive(line, p, depth);
                continue;
            }
            check(++opcodes < 100000, "Too many SFZ opcodes");
            if (text[p] == '<')
            {
                auto e = text.find('>', p);
                if (e == string::npos || e - p >= 64)
                {
                    b.skipped++;
                    p++;
                    continue;
                }
                header(lower(trim(text.substr(p + 1, e - p - 1))));
                p = e + 1;
                continue;
            }
            size_t start = p;
            while (name(text[p]))
                p++;
            string k = lower(expand(text.substr(start, p - start)));
            while (text[p] == ' ' || text[p] == '\t')
                p++;
            if (k.empty() || text[p] != '=')
            {
                // A stray word or character.
                b.skipped++;
                p += k.empty() && p == start;
                continue;
            }
            p++;
            while (text[p] == ' ' || text[p] == '\t')
                p++;
            start = p;
            bool quoted = text[p] == '"' && text.find('"', p + 1) != string::npos;
            if (quoted)
                p = text.find('"', ++start);
            else
            {
                while (p < text.size() && text[p] != '<' && text[p] != '\n' && text.compare(p, 2, "//") != 0)
                {
                    if (blank(text[p]))
                    {
                        size_t a = p;
                        while (blank(text[a]) && text[a] != '\n')
                            a++;
                        if ((k != "sample" && k != "default_path") || text.compare(a, 2, "/*") == 0)
                            break;
                        size_t t = a;
                        while (name(text[t]))
                            t++;
                        while (blank(text[t]) && text[t] != '\n')
                            t++;
                        if (text[t] == '=')
                            break;
                        p = a;
                        continue;
                    }
                    p++;
                }
            }
            check(p - start <= 2048, "SFZ value too long");
            string value = trim(expand(text.substr(start, p - start)));
            p += quoted;
            if (value.empty() && k != "default_path")
            {
                b.skipped++;
                continue;
            }
            op(k, value);
        }
    }
};
} // namespace
void sfz(Bank& b, File& f, const string& path)
{
    Parser parser(b, path);
    parser.group.r.loopStart = parser.master.r.loopStart = parser.global.r.loopStart = -1;
    parser.parse(f);
    parser.emit();
    for (auto& set : b.switches)
        if (!set.used[set.first])
            set.first = int(std::find(set.used.begin(), set.used.end(), true) - set.used.begin());
    check(!b.regions.empty(), parser.why.empty() ? "No playable regions" : parser.why.c_str());
    string name = leaf(path);
    b.patches.push_back({name.substr(0, name.size() - 4)});
}
} // namespace palette
