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
    check(f && f->totalPCMFrameCount && f->totalPCMFrameCount <= maxPCM / 4 && (f->channels == 1 || f->channels == 2) &&
              f->sampleRate >= 400 && f->sampleRate <= 384000,
          "Invalid or oversized FLAC");
    Sample s;
    s.rate = f->sampleRate;
    int n = int(f->totalPCMFrameCount), nc = f->channels;
    bank.reservePCM(n, nc);
    Level l;
    l.left.resize(n);
    if (nc == 2)
        l.right.resize(n);
    vector<float> buf(4096 * nc);
    for (int i = 0; i < n; i += 4096)
    {
        unsigned count = std::min(4096, n - i);
        check(drflac_read_pcm_frames_f32(f.get(), count, buf.data()) == count, "Short FLAC read");
        for (unsigned j = 0; j < count; j++)
        {
            l.left[i + j] = buf[j * nc];
            if (nc == 2)
                l.right[i + j] = buf[j * nc + 1];
        }
    }
    s.levels.push_back(std::move(l));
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
    check(pcm.len % stride == 0);
    int n = int(pcm.len / stride);
    b.reservePCM(n, nc);
    Sample s;
    s.rate = rate;
    if (smpl.len >= 60)
    {
        uint8_t h[60];
        f.read(smpl.pos, h, 60);
        if (u32(h + 28) > 0 && u32(h + 40) == 0 && u32(h + 44) <= u32(h + 48) && u32(h + 48) < unsigned(n))
        {
            s.begin = int(u32(h + 44));
            s.end = int(u32(h + 48)) + 1;
        }
    }
    Level l;
    l.left.resize(n);
    if (nc == 2)
        l.right.resize(n);
    Bytes bytes(4096 * stride);
    for (int i = 0; i < n; i += 4096)
    {
        int m = std::min(4096, n - i);
        f.read(pcm.pos + i * stride, bytes.data(), m * stride);
        auto p = bytes.data();
        for (int j = 0; j < m; j++)
            for (int c = 0; c < nc; c++, p += bits / 8)
            {
                float x;
                if (code == 3)
                {
                    std::memcpy(&x, p, 4);
                    check(std::isfinite(x) && std::abs(x) <= 16, "Invalid float WAV");
                }
                else if (bits == 8)
                    x = (*p - 128) * (1.f / 128);
                else if (bits == 16)
                    x = s16(p) * (1.f / 32768);
                else if (bits == 24)
                    x = (s16(p + 1) * 256 + p[0]) * (1.f / 8388608);
                else
                    x = int32_t(u32(p)) * (1.f / 2147483648.f);
                (c ? l.right : l.left)[i + j] = x;
            }
    }
    s.levels.push_back(std::move(l));
    return s;
}

string fullPath(const string& path)
{
    char out[PATH_MAX];
    check(path.size() < PATH_MAX && realpath(path.c_str(), out), "Missing SFZ file or sample");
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
double number(const string& s, double lo, double hi)
{
    char* p = nullptr;
    double x = strtod(s.c_str(), &p);
    check(p != s.c_str() && !*p && std::isfinite(x) && x >= lo && x <= hi, "Bad SFZ value");
    return x;
}
int key(string s)
{
    s = lower(s);
    size_t i = string("c d ef g a b").find(s[0]);
    if (i == string::npos)
        return int(number(s, 0, 127));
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
    k += (int(number(s.substr(p), -2, 10)) + 1) * 12;
    check(k >= 0 && k <= 127, "Bad note name");
    return k;
}
struct Zone
{
    Region r;
    string sample;
    int mode = -1;
    float transpose = 0, fine = 0;
};
struct Parser
{
    Bank& b;
    string base, root, prefix;
    std::map<string, int> ids;
    std::map<string, string> defines;
    size_t total = 0, opcodes = 0;
    Zone global, master, group, z;
    string section;
    Parser(Bank& bank, const string& path) : b(bank), base(directory(fullPath(path))), root(base)
    {
        // A kit can share ../Samples within the player's Samples tree.
        auto i = base.find("/Samples/");
        if (i != string::npos)
            root = base.substr(0, i + 9);
    }
    string resolve(string name)
    {
        std::replace(name.begin(), name.end(), '\\', '/');
        check(!name.empty() && name[0] != '/' && name.find(':') == string::npos, "Use relative SFZ paths");
        auto path = fullPath(base + name);
        check(path.compare(0, root.size(), root) == 0, "Sample outside library");
        return path;
    }
    void emit()
    {
        if (section != "region")
            return;
        check(!z.sample.empty(), "Region without sample");
        auto file = resolve(prefix + z.sample);
        auto it = ids.emplace(file, int(b.samples.size()));
        if (it.second)
            b.samples.push_back(ext(file) == "flac" ? flac(b, file) : wave(b, file));
        auto r = z.r;
        r.sample = it.first->second;
        const auto& s = b.samples[r.sample];
        r.loop = z.mode < 0 ? (s.end ? Continuous : Dry) : Loop(z.mode);
        if (z.r.loopStart < 0)
            r.loopStart = s.begin;
        if (!r.loopEnd)
            r.loopEnd = s.end ? s.end : (r.end ? r.end : int(s.levels[0].left.size()));
        check(r.position <= r.round, "Bad round robin");
        check(b.regions.size() < 4096, "Over 4096 regions");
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
        if (section == "control")
        {
            if (k == "default_path")
                prefix = x;
            else
                b.skipped++;
            return;
        }
        auto& r = z.r;
        auto val = [&](double lo, double hi) { return float(number(x, lo, hi)); };
        auto vel = [&]() { return int(number(x, 0, 127)); };
        auto frame = [&]() { return int(number(x, 0, 2147483646)); };
        if (k == "sample")
            z.sample = x;
        else if (k == "key")
            r.lo = r.hi = r.root = key(x);
        else if (k == "lokey")
            r.lo = key(x);
        else if (k == "hikey")
            r.hi = key(x);
        else if (k == "pitch_keycenter")
            r.root = key(x);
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
        else if (k == "pitch_keytrack")
            r.keytrack = val(-1200, 1200);
        else if (k == "transpose")
            z.transpose = val(-127, 127);
        else if (k == "tune" || k == "pitch")
            z.fine = val(-9600, 9600);
        else if (k == "volume")
            r.gain = gain(val(-144, 24));
        else if (k == "pan")
            r.pan = val(-100, 100) * .01f;
        else if (k == "amp_veltrack")
            r.veltrack = val(-100, 100) * .01f;
        else if (k == "cutoff")
            r.cutoff = val(0, 96000);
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
            r.end = frame() + 1;
        else if (k == "loop_start" || k == "loopstart")
            r.loopStart = frame();
        else if (k == "loop_end" || k == "loopend")
            r.loopEnd = frame() + 1;
        else if (k == "loop_mode" || k == "loopmode")
        {
            if (x == "no_loop")
                z.mode = Dry;
            else if (x == "one_shot")
                z.mode = Once;
            else if (x == "loop_continuous")
                z.mode = Continuous;
            else if (x == "loop_sustain")
                z.mode = Sustain;
            else
                check(false, "Unknown loop mode");
        }
        else if (k == "group")
            r.group = frame();
        else if (k == "off_by" || k == "offby")
            r.offBy = frame();
        else if (k == "seq_length")
            r.round = int(number(x, 1, 128));
        else if (k == "seq_position")
            r.position = int(number(x, 1, 128));
        else if (k == "trigger")
            check(x == "attack", "Only attack triggers");
        else if (k == "lorand" || k == "hirand" || k.rfind("sw_", 0) == 0 || k.rfind("locc", 0) == 0 ||
                 k.rfind("hicc", 0) == 0)
            check(false, "Unsupported region switch");
        else
            b.skipped++;
        r.tune = 100 * z.transpose + z.fine;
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
        size_t p = 0;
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
            if (text[p] == '#')
            {
                size_t end = std::min(text.find('\n', p), text.size());
                string line = trim(text.substr(p, end - p));
                p = end;
                if (line.rfind("#include", 0) == 0)
                {
                    auto a = line.find('"'), d = line.rfind('"');
                    check(a < d && d != string::npos);
                    File part(resolve(line.substr(a + 1, d - a - 1)));
                    parse(part, depth + 1);
                }
                else if (line.rfind("#define", 0) == 0)
                {
                    auto rest = trim(line.substr(7));
                    auto eq = rest.find_first_of(" \t");
                    check(eq != string::npos && defines.size() < 1024 && rest.size() < 1024);
                    defines[rest.substr(0, eq)] = trim(rest.substr(eq + 1));
                }
                else
                    check(false, "Unknown SFZ directive");
                continue;
            }
            check(++opcodes < 100000, "Too many SFZ opcodes");
            if (text[p] == '<')
            {
                auto e = text.find('>', p);
                check(e != string::npos && e - p < 64, "Malformed header");
                header(lower(trim(text.substr(p + 1, e - p - 1))));
                p = e + 1;
                continue;
            }
            size_t start = p;
            while (ident(text[p]))
                p++;
            string k = lower(text.substr(start, p - start));
            while (blank(text[p]))
                p++;
            check(!k.empty() && text[p] == '=', "Bad SFZ opcode");
            p++;
            while (blank(text[p]))
                p++;
            start = p;
            bool quoted = text[p] == '"';
            if (quoted)
            {
                p = text.find('"', ++start);
                check(p != string::npos, "Bad quotation");
            }
            else
            {
                while (p < text.size() && text[p] != '<' && text[p] != '\n' && text.compare(p, 2, "//") != 0)
                {
                    if (blank(text[p]))
                    {
                        size_t a = p;
                        while (blank(text[a]) && text[a] != '\n')
                            a++;
                        if (k != "sample" && k != "default_path")
                            break;
                        size_t t = a;
                        while (ident(text[t]))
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
            string value = trim(text.substr(start, p - start));
            p += quoted;
            if (value.find('$') != string::npos)
            {
                string expanded;
                for (size_t i = 0; i < value.size();)
                {
                    if (value[i] != '$')
                        expanded += value[i++];
                    else
                    {
                        size_t j = i + 1;
                        while (ident(value[j]))
                            j++;
                        auto it = defines.find(value.substr(i, j - i));
                        check(it != defines.end(), "Unknown SFZ macro");
                        expanded += it->second;
                        i = j;
                    }
                    check(expanded.size() < 2048);
                }
                value = expanded;
            }
            check(!value.empty() || k == "default_path", "Empty SFZ value");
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
    string name = leaf(path);
    b.patches.push_back({name.substr(0, name.size() - 4)});
}
} // namespace palette
