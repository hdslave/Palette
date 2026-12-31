// See docs/LICENSE.txt
#include "plugin.h"
#include "canvas.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
namespace palette
{
extern const uint16_t plate[];
extern const uint8_t title[];
namespace
{
using tpl::Canvas;
using tpl::Rect;
constexpr int W = 780, H = 285;
constexpr int X[] = {503, 412, 414, 494, 582, 622}, Y[] = {222, 198, 97, 52, 67, 142};
const char* const effects[] = {"Natural", "Drive", "Short", "Swell", "Soft", "Reverse"};
const char* const lines[] = {"As recorded",        "Drives the accents", "Quick, short hits",
                             "A slow attack",      "A darker sound",     "Plays backwards"};
constexpr uint32_t colors[] = {0xfffff8db, 0xfffd4321, 0xffffc42a, 0xff237c52, 0xff3756ab, 0xff874790};
// The paints as they look in the painting.
constexpr uint32_t wet[] = {0xfff4ece8, 0xffde1008, 0xfff6b208, 0xff108a20, 0xff0034cd, 0xff8b18ac};
constexpr uint32_t ink = 0xff000000, black = ink, light = 0xffffe398, cream = 0xffffffff, face = 0xffc0c0c0,
                   shadow = 0xff808080, navy = 0xff000080, paper = 0xffffffe1;
// The controls are one Windows 95 window that lies on the painting. Everything right of `side` is the painting itself.
constexpr int side = 352, stepTop = 218, stepEnd = 276;
constexpr Rect frameBox = {8, 8, 332, 269}, titleBox = {12, 12, 324, 26}, helpBox = {307, 14, 27, 22},
               prevBox = {16, 43, 38, 40}, nameBox = {56, 43, 236, 40}, nextBox = {294, 43, 38, 40},
               browseBox = {16, 87, 156, 36}, studyBox = {176, 87, 156, 36}, paintBox = {16, 128, 316, 48},
               checkBox = {19, 186, 23, 23}, knobBox = {180, 180, 152, 34};
constexpr Rect stepBox(int i)
{
    return {16 + 40 * i, 220, 36, 46};
}
Rect tagBox(int i)
{
    const int w = Canvas::textWidth(effects[i], 2) + 14;
    return {X[i] - w / 2, Y[i] + 19, w, 24};
}
bool inside(Rect r, int x, int y)
{
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}
enum Target
{
    Prev,
    Next,
    PatchName,
    Library,
    Gallery,
    Run,
    Cancel,
    Up,
    Host,
    Back,
    Forward,
    Enter,
    Help,
    ReadCard,
    ShowAbout,
    Knobs,
    Color = 20,
    Cell = 30,
    Row = 40
};
uint32_t blend(uint32_t a, uint32_t b, int t)
{
    auto part = [&](int shift)
    { return ((((a >> shift) & 255) * (256 - t) + ((b >> shift) & 255) * t) >> 8) << shift; };
    return 0xff000000 | part(16) | part(8) | part(0);
}
string shortName(string s, int limit)
{
    if (Canvas::textWidth(s.c_str(), 2) <= limit)
        return s;
    while (!s.empty() && Canvas::textWidth(s.c_str(), 2) > limit - 12)
        s.pop_back();
    return s + "...";
}
void label(Canvas& c, Rect rect, string name, uint32_t color, bool bold = false)
{
    auto s = shortName(name, rect.w - 4);
    c.text(rect.x + (rect.w - Canvas::textWidth(s.c_str(), 2)) / 2, rect.y + (rect.h - 17) / 2, s.c_str(), 2, color,
           bold);
}
void bevel(Canvas& c, Rect r, uint32_t hi, uint32_t lo, int w = 2)
{
    c.fill({r.x, r.y, r.w, w}, hi);
    c.fill({r.x, r.y, w, r.h}, hi);
    c.fill({r.x + r.w - w, r.y, w, r.h}, lo);
    c.fill({r.x, r.y + r.h - w, r.w, w}, lo);
}
void raised(Canvas& c, Rect r, bool down = false)
{
    bevel(c, r, down ? shadow : cream, down ? cream : ink, 2);
    bevel(c, {r.x + 2, r.y + 2, r.w - 4, r.h - 4}, down ? ink : 0xffdfdfdf, down ? 0xffdfdfdf : shadow, 2);
}
void dotted(Canvas& c, Rect r, uint32_t color)
{
    for (int x = r.x; x < r.x + r.w; x += 2)
    {
        c.fill({x, r.y, 1, 1}, color);
        c.fill({x, r.y + r.h - 1, 1, 1}, color);
    }
    for (int y = r.y; y < r.y + r.h; y += 2)
    {
        c.fill({r.x, y, 1, 1}, color);
        c.fill({r.x + r.w - 1, y, 1, 1}, color);
    }
}
void button(Canvas& c, Rect r, string s, bool preferred = false)
{
    if (preferred)
    {
        c.outline(r, ink, 2);
        r = {r.x + 2, r.y + 2, r.w - 4, r.h - 4};
    }
    c.fill(r, face);
    raised(c, r);
    label(c, r, s, ink);
}
void folderIcon(Canvas& c, int x, int y)
{
    c.fill({x, y, 14, 7}, ink);
    c.fill({x, y + 4, 29, 19}, ink);
    c.fill({x + 2, y + 2, 10, 4}, 0xfff7bf31);
    c.fill({x + 2, y + 6, 25, 15}, 0xffe28e14);
    for (int i = 0; i < 15; i++)
        c.fill({x + 6 - i / 4, y + 8 + i, 26, 1}, i == 0 ? 0xffffffd6 : i == 14 ? ink : 0xffffd555);
    c.line(x + 32, y + 8, x + 29, y + 22, ink, 2);
}
void disk(Canvas& c, int x, int y)
{
    c.disc(x, y, 13, ink);
    c.disc(x, y, 11, cream);
    for (int i = -10; i <= 10; i++)
        for (int j = -10; j <= 10; j++)
            if (i * i + j * j < 120)
            {
                int k = (3 * i + 4 * j + 58) / 20;
                c.fill({x + i, y + j, 1, 1}, blend(colors[k], cream, 65));
            }
    c.disc(x, y, 4, shadow);
    c.disc(x, y, 2, face);
}
void ring(Canvas& c, int x, int y, int radius)
{
    for (int j = -radius; j <= radius; j++)
        for (int i = -radius; i <= radius; i++)
        {
            int d = i * i + j * j;
            if (d > radius * radius || d < (radius - 6) * (radius - 6))
                continue;
            c.fill({x + i, y + j, 1, 1}, d > (radius - 1) * (radius - 1) || d < (radius - 5) * (radius - 5)
                                             ? ink
                                             : (i + j < 0 ? 0xffffffff : 0xfff7c955));
        }
}
void bar(Canvas& c, Rect r)
{
    c.fill(r, navy);
}
void window(Canvas& c, const char* name, bool close = true)
{
    c.fill({0, 0, W, H}, face);
    raised(c, {0, 0, W, H});
    bar(c, {5, 5, 770, 33});
    disk(c, 24, 21);
    c.text(45, 13, name, 2, cream, true);
    if (close)
    {
        button(c, {735, 8, 36, 27}, "");
        c.line(747, 15, 759, 27, ink, 3);
        c.line(759, 15, 747, 27, ink, 3);
    }
}
uint32_t picture(int x, int y)
{
    const unsigned p = plate[y * W + x];
    return 0xff000000u | ((p & 0xf800) << 8) | ((p & 0x07e0) << 5) | ((p & 31) << 3);
}
void artNote(Canvas& c, int n)
{
    struct Card
    {
        const char *title, *a, *b, *tip;
    };
    static const Card cards[] = {{"Vermeer - Girl with a Pearl Earring",
                                  "Two white marks form the pearl. The lower one", "catches light from the collar.",
                                  "Leave two steps clear with Ivory."},
                                 {"Van Gogh - The Starry Night", "Thick ridges of paint follow the swirls of light",
                                  "in the night sky.", "Add drive to a single accent."},
                                 {"Seurat - La Grande Jatte", "From a distance, the eye blends tiny dots of",
                                  "different colors into one.", "Alternate short hits and held notes."},
                                 {"Leonardo - Mona Lisa", "Thin layers of paint soften the edges of the",
                                  "face like a veil of smoke.", "Hold a chord and let it swell."},
                                 {"Van Eyck - The Arnolfini Portrait", "In the green dress, Van Eyck blotted the glaze",
                                  "to shape the folds.", "Soften a bright hit."},
                                 {"Printmaking - Woodcut", "Lift the paper off the inked block. The print",
                                  "mirrors the carved design.", "Play a short sample from the end."}};
    const auto& note = cards[n];
    window(c, "Palette - Gallery Notes");
    label(c, {597, 5, 131, 33}, std::to_string(n + 1) + " of 6", cream);
    c.fill({13, 48, 754, 175}, paper);
    raised(c, {13, 48, 754, 175}, true);
    raised(c, {25, 62, 150, 149}, true);
    for (int j = 0; j < 141; j++)
        for (int i = 0; i < 142; i++)
            c.fill({29 + i, 66 + j, 1, 1}, picture(X[n] + i * 2 / 3 - 47, Y[n] + j * 2 / 3 - 47));
    c.text(193, 70, note.title, 2, navy, true);
    c.line(193, 96, 743, 96, shadow, 1);
    c.text(193, 112, note.a, 2, ink);
    c.text(193, 137, note.b, 2, ink);
    c.disc(202, 187, 10, ink);
    c.disc(202, 187, 8, wet[n]);
    c.text(222, 181, note.tip, 2, navy);
    button(c, {14, 232, 131, 42}, "Close");
    button(c, {151, 232, 156, 42}, "< Prev");
    button(c, {313, 232, 156, 42}, "Next >");
    button(c, {475, 232, 290, 42}, string("Use ") + pigments[n], true);
}
void hang(uint32_t* px, int from, int to)
{
    for (int y = 0; y < H; y++)
        for (int x = from; x < to; x++)
            px[y * W + x] = picture(x, y);
}
// A piece of the paint itself, straight from the painting.
void daub(Canvas& c, Rect r, int pigment, int dim = 0)
{
    for (int j = 0; j < r.h; j++)
        for (int i = 0; i < r.w; i++)
            c.fill({r.x + i, r.y + j, 1, 1},
                   blend(picture(X[pigment] - r.w / 2 + i, Y[pigment] - r.h / 2 + j), face, dim));
}
void tick(Canvas& c, int x, int y, uint32_t color)
{
    c.line(x, y + 4, x + 4, y + 9, color, 3);
    c.line(x + 4, y + 9, x + 11, y, color, 3);
}
void edged(Canvas& c, int x, int y, const char* s, uint32_t color, uint32_t edge)
{
    for (int j = -2; j <= 2; j += 2)
        for (int i = -2; i <= 2; i += 2)
            if (i || j)
                c.text(x + i, y + j, s, 2, edge);
    c.text(x, y, s, 2, color);
}
void painting(Canvas& c, uint32_t* px, int brush)
{
    hang(px, side, W);
    c.setClip({side, 0, W - side, H});
    ring(c, X[brush], Y[brush], 46);
    for (int i = 0; i < 6; i++)
    {
        const auto r = tagBox(i);
        const bool on = i == brush;
        // A yellow tooltip on every paint. The chosen one has the colors of a selected item.
        c.fill({r.x + 3, r.y + 3, r.w, r.h}, 0xff2a211c);
        c.fill(r, on ? navy : paper);
        c.outline(r, on ? cream : ink, 2);
        c.text(r.x + 7, r.y + 4, effects[i], 2, on ? cream : ink);
    }
    c.setClip({0, 0, W, H});
}
bool near(int x, int y, int i)
{
    int dx = x - X[i], dy = y - Y[i];
    return dx * dx + dy * dy <= 47 * 47;
}
} // namespace
void Palette::files(const string& dir)
{
    string nextDir = dir;
    list.clear();
    folder = nextDir;
    status.clear();
    page = Files;
    focus = 0;
    DIR* dirp = opendir(folder.c_str());
    if (!dirp)
    {
        status = "Folder not found";
        return;
    }
    std::unique_ptr<DIR, int (*)(DIR*)> guard(dirp, closedir);
    while (auto* ent = readdir(dirp))
    {
        string name = ent->d_name;
        if (name.empty() || name[0] == '.')
            continue;
        struct stat st{};
        if (lstat((folder + name).c_str(), &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode))
            list.push_back({name, true});
        else if (S_ISREG(st.st_mode) && (ext(name) == "sf2" || ext(name) == "sfz"))
            list.push_back({name, false});
        if (list.size() >= 4096)
        {
            status = "Only the first 4096 files";
            break;
        }
    }
    std::sort(list.begin(), list.end(),
              [](const Item& a, const Item& b)
              {
                  if (a.folder != b.folder)
                      return a.folder > b.folder;
                  // As a person would: capitals make no difference.
                  int order = strcasecmp(a.name.c_str(), b.name.c_str());
                  return order ? order < 0 : a.name < b.name;
              });
    for (size_t i = 0; i < list.size(); i++)
        if (folder + list[i].name == path)
            focus = int(i);
}
// The file browser of the host, if it has one.
const sixteen_host_sample_menu_t* Palette::hostFiles() const
{
    auto* menu = (const sixteen_host_sample_menu_t*)host_->get_extension(host_, SIXTEEN_EXT_SAMPLE_MENU_HOST);
    return menu && menu->struct_size >= sizeof(*menu) && menu->version && menu->open ? menu : nullptr;
}
int Palette::rows() const
{
    return page == Files ? int(list.size()) : display ? int(display->patches.size()) : 0;
}
int Palette::hit(int x, int y) const
{
    if (x < 0 || y < 0 || x >= width || y >= height)
        return -1;
    x = x * W / width;
    y = y * H / height;
    if (page == About || (page != Main && x >= 726 && y < 41))
        return Cancel;
    if (page == Notes)
        return y < 229 ? -1 : x < 148 ? Cancel : x < 310 ? Prev : x < 472 ? Next : Enter;
    if (page == Guide)
        return y < 227 ? -1 : x < 300 ? ShowAbout : x >= 480 ? ReadCard : Cancel;
    if (page != Main)
    {
        if (y < 49)
            return x < 45 ? Cancel : page == Files && x >= 556 && x < 726 && hostFiles() ? Host : -1;
        if (y >= 232)
            return x < 146 ? Up : x < 315 ? Back : x < 492 ? Forward : Enter;
        int i = (y - 49) / 45;
        return i < 4 && focus / 4 * 4 + i < rows() ? Row + i : -1;
    }
    if (x >= side)
    {
        for (int i = 0; i < 6; i++)
            if (inside(tagBox(i), x, y))
                return Color + i;
        int best = -1, dist = 100000;
        for (int i = 0; i < 6; i++)
            if (near(x, y, i))
            {
                int d = (x - X[i]) * (x - X[i]) + (y - Y[i]) * (y - Y[i]);
                if (d < dist)
                {
                    best = i;
                    dist = d;
                }
            }
        return best < 0 ? (x >= 677 ? ReadCard : -1) : Color + best;
    }
    // Every touch area reaches halfway to the next one, so no tap falls between two controls.
    if (y >= 216)
        return Cell + std::clamp((x - 14) / 40, 0, 7);
    if (y >= 178)
        return x < 176 ? Run : remote ? Knobs : -1;
    if (y >= 126)
        return ReadCard;
    if (y >= 85)
        return x < 174 ? Library : Gallery;
    if (y >= 40)
        return x < 55 ? Prev : x >= 293 ? Next : PatchName;
    return x < 44 ? ShowAbout : x >= 290 ? Help : -1;
}
void Palette::openControls()
{
    remote = static_cast<const clap_host_remote_controls_t*>(host_->get_extension(host_, CLAP_EXT_REMOTE_CONTROLS));
    if (!remote)
        remote = static_cast<const clap_host_remote_controls_t*>(
            host_->get_extension(host_, CLAP_EXT_REMOTE_CONTROLS_COMPAT));
    if (!remote || !remote->suggest_page)
        remote = nullptr;
    wasMain = false;
    if (remote)
        showControls(expression);
}
void Palette::showControls(bool second)
{
    if (!remote)
        return;
    expression = second;
    remote->suggest_page(host_, second ? 1 : 0);
    wasMain = false;
    screenChanged();
}
bool Palette::turn(int delta)
{
    if (page == Guide || page == About)
        return false;
    if (page == Notes)
    {
        card = (card + delta % 6 + 6) % 6;
        screenChanged();
        return true;
    }
    if (page == Main)
    {
        if (!display || display->patches.size() < 2)
            return false;
        page = Programs;
        focus = selected;
    }
    if (rows())
        focus = int(std::clamp<int64_t>(int64_t(focus) + delta, 0, rows() - 1));
    screenChanged();
    return true;
}
bool Palette::action(int id)
{
    if (id < 0)
        return false;
    if (id >= Row)
    {
        focus = focus / 4 * 4 + (id - Row);
        id = Enter;
    }
    if (id >= Cell)
    {
        paint(id - Cell);
        return true;
    }
    if (id >= Color)
    {
        editFromScreen(Brush, id - Color, Gesture::Single);
        return true;
    }
    stale = true;
    switch (id)
    {
    case Knobs:
        showControls(!expression);
        return true;
    case ShowAbout:
        page = About;
        break;
    case Help:
        page = Guide;
        break;
    case ReadCard:
        card = int(value(Brush));
        page = Notes;
        break;
    case Prev:
    case Next:
        if (page == Notes)
            return turn(id == Prev ? -1 : 1);
        if (display && rows() > 1)
        {
            const int step = id == Prev ? -1 : 1;
            choose(path, (selected + rows() + step) % rows(), false, step);
        }
        break;
    case PatchName:
        if (display && rows() > 1)
        {
            page = Programs;
            focus = selected;
        }
        else if (!display)
            choose(path, selected);
        else
            files(directory(path));
        break;
    case Library:
        files(path.compare(0, root.size() + 8, root + "Samples/") == 0 ? directory(path) : root + "Samples/");
        break;
    case Gallery:
        // The list of Studies. Coming from a file, or from a Study that this version does not have, the first one
        // plays until another is chosen.
        if (!path.empty() || !display)
            choose("", 0);
        if (path.empty() && display)
        {
            page = Programs;
            focus = selected;
        }
        break;
    case Run:
        editFromScreen(Seq, !value(Seq), Gesture::Single);
        break;
    case Host:
    {
        auto* menu = hostFiles();
        sixteen_sample_request_t req{sizeof(req), 1, 1, "Palette", path.empty() ? nullptr : path.c_str(), "sf2;sfz"};
        if (!menu || !menu->open(host_, &req))
            status = "Browser unavailable";
        break;
    }
    case Cancel:
        page = Main;
        status = remark();
        break;
    case Up:
        if (page == Files && folder.size() > (root + "Samples/").size() && folder.find(root + "Samples/") == 0)
            files(directory(folder.substr(0, folder.size() - 1)));
        else
            page = Main;
        break;
    case Forward:
    case Back:
        return turn(id == Forward ? 4 : -4);
    case Enter:
        if (page == Notes)
        {
            editFromScreen(Brush, card, Gesture::Single);
            return action(Cancel);
        }
        if (page == Guide || page == About)
            return action(Cancel);
        if (page == Main)
            return action(PatchName);
        if (focus < 0 || focus >= rows())
            break;
        if (page == Programs)
            choose(path, focus);
        else if (list[focus].folder)
            files(folder + list[focus].name + "/");
        else
            choose(folder + list[focus].name, 0, false, 1);
        break;
    }
    screenChanged();
    return true;
}
uint32_t Palette::draw(const sixteen_screen_surface_t& s, bool force, sixteen_screen_rect_t* dirty)
{
    screenRendered();
    if (!s.pixels || !s.width || !s.height || s.stride < s.width)
        return 0;
    if (pixels.empty())
    {
        pixels.resize(W * H);
        force = true;
    }
    auto* p = pixels.data();
    Canvas c(p, W, H, W);
    int brush = int(value(Brush)), steps = int(value(Length)), lit = highlight.load();
    bool running = value(Seq) != 0;
    unsigned seq = pattern.load();
    const int before = savedLit;
    bool partial = page == Main && wasMain && !force;
    bool stepOnly =
        partial && !stale && lastBrush == brush && savedSeq == seq && savedSteps == steps && savedRun == running;
    if (stepOnly && lit == savedLit)
        return 0;
    stale = false;
    savedSeq = seq;
    savedSteps = steps;
    savedRun = running;
    savedLit = lit;
    if (!partial && page == Main)
        hang(p, 0, side);
    if (page == Main)
    {
        if (!stepOnly)
        {
            if (!partial || lastBrush != brush)
                painting(c, p, brush);
            lastBrush = brush;
            const int n = rows();
            c.fill(frameBox, face);
            raised(c, frameBox);
            bar(c, titleBox);
            disk(c, 27, 25);
            char caption[96];
            if (!status.empty())
                snprintf(caption, sizeof caption, "%s", status.c_str());
            else if (path.empty())
                snprintf(caption, sizeof caption, "Palette - Study %d of %d", selected + 1, n);
            else if (!display)
                snprintf(caption, sizeof caption, "Missing file");
            else if (ext(path) == "sf2")
            {
                const auto& patch = display->patches[selected];
                snprintf(caption, sizeof caption, "Palette - SF2 %03d.%03d", patch.bank, patch.number);
            }
            else
                snprintf(caption, sizeof caption, "Palette - SFZ");
            c.text(46, 17, shortName(caption, 252).c_str(), 2, cream, true);
            c.fill(helpBox, face);
            raised(c, helpBox, down == Help);
            label(c, {helpBox.x + 1, helpBox.y + 1, helpBox.w, helpBox.h}, "?", ink, true);

            for (int dir : {-1, 1})
            {
                const auto r = dir < 0 ? prevBox : nextBox;
                button(c, r, "");
                if (down == (dir < 0 ? Prev : Next) && n > 1)
                    raised(c, r, true);
                const int x = r.x + r.w / 2;
                for (int i = -8; i <= 8; i++)
                {
                    if (n < 2)
                        c.fill({(dir > 0 ? x - 4 : x - 5 + abs(i)) + 2, r.y + 22 + i, 10 - abs(i), 1}, cream);
                    c.fill({dir > 0 ? x - 4 : x - 5 + abs(i), r.y + 20 + i, 10 - abs(i), 1}, n < 2 ? shadow : ink);
                }
            }
            c.fill(nameBox, cream);
            raised(c, nameBox, true);
            const Rect drop = {nameBox.x + nameBox.w - 38, nameBox.y + 4, 34, 32};
            button(c, drop, "");
            if (down == PatchName)
                raised(c, drop, true);
            for (int j = 0; j < 7; j++)
                c.fill({drop.x + 10 + j, drop.y + 13 + j, 14 - 2 * j, 1}, ink);
            const auto patch = shortName(display ? display->patches[selected].name : leaf(path), nameBox.w - 56);
            c.text(nameBox.x + 11, nameBox.y + 12, patch.c_str(), 2, ink);

            button(c, browseBox, "");
            button(c, studyBox, "");
            if (down == Library)
                raised(c, browseBox, true);
            if (down == Gallery)
                raised(c, studyBox, true);
            folderIcon(c, 27, 94);
            label(c, {62, 87, 108, 36}, "Browse...", ink);
            disk(c, 197, 105);
            label(c, {214, 87, 112, 36}, "Studies", ink);

            // The chosen paint: its own name, and in plain words what it does.
            c.fill(paintBox, down == ReadCard ? 0xffe8e8c8 : paper);
            raised(c, paintBox, true);
            daub(c, {22, 134, 36, 36}, brush);
            c.outline({22, 134, 36, 36}, ink, 2);
            c.text(69, 133, pigments[brush], 2, navy, true);
            c.text(69, 152, lines[brush], 2, ink);

            c.fill(checkBox, down == Run ? face : cream);
            raised(c, checkBox, true);
            if (running)
            {
                tick(c, 25, 192, ink);
            }
            c.text(51, 190, "Sequence", 2, ink);
            if (remote)
            {
                // Stays pressed in while DriftOS's knobs show the second page.
                button(c, knobBox, "Parameters");
                if (expression || down == Knobs)
                    raised(c, knobBox, true);
            }
        }
        for (int i = 0; i < 8; i++)
        {
            // A playing sequence only moves the pressed key from one step to the next.
            if (stepOnly && i != lit && i != before)
                continue;
            const auto r = stepBox(i);
            const int pigment = (seq >> (3 * i)) & 7;
            const bool hot = running && lit == i, used = i < steps, on = used && running;
            if (used)
                daub(c, r, pigment, on ? 0 : 176);
            else
                c.fill(r, face);
            raised(c, r, hot || down == Cell + i);
            if (hot)
                c.outline({r.x + 4, r.y + 4, r.w - 8, r.h - 8}, cream, 3);
            const auto digit = std::to_string(i + 1);
            const int x = r.x + (r.w - Canvas::textWidth(digit.c_str(), 2)) / 2 + 2 * hot, y = r.y + 15 + 2 * hot;
            if (!on)
            {
                // Grayed out, as Windows does it: a step does nothing while Sequence is off.
                c.text(x + 2, y + 2, digit.c_str(), 2, cream);
                c.text(x, y, digit.c_str(), 2, used ? 0xff606060 : shadow);
            }
            else if (pigment == 0 || pigment == 2)
                edged(c, x, y, digit.c_str(), ink, pigment ? 0xffffe07a : cream);
            else
                edged(c, x, y, digit.c_str(), cream, ink);
        }
    }
    else if (page == Notes)
    {
        artNote(c, card);
    }
    else if (page == About)
    {
        window(c, "About Palette");
        raised(c, {15, 49, 359, 181}, true);
        for (int j = 0; j < 173; j++)
            for (int i = 0; i < 351; i++)
            {
                int v = (i + 2 * j + ((i ^ j) & 7) + i * j / 257 % 12) % 87;
                int grain = (i * 251 + j * 39 + i * j * 97) % 29;
                p[(j + 53) * W + i + 19] = blend(0xff082320, 0xff84bca4, grain + (v < 3 ? 55 : v < 7 ? 16 : 0));
            }
        bevel(c, {25, 59, 339, 161}, 0xfff6d186, 0xff865925);
        for (int d = 2; d >= 0; --d)
            for (int j = 0; j < 56; j++)
                for (int i = 0; i < 348; i++)
                {
                    auto& pixel = p[(j + 88 + d) * W + i + 20 + d];
                    pixel = blend(pixel, d ? black : blend(0xffffffec, 0xffe2ac50, 4 * j), title[j * 348 + i]);
                }
        label(c, {31, 147, 328, 45}, "Sound Gallery", light, true);
        c.text(399, 65, "Palette", 2, ink, true);
        c.text(399, 96, "Version 0.1.0", 2, ink);
        c.text(399, 127, "SoundFont 2 and SFZ player", 2, ink);
        c.line(399, 161, 751, 161, shadow, 1);
        c.line(399, 162, 751, 162, cream, 1);
        c.text(399, 181, "hdslave", 2, ink);
        c.text(399, 208, "DriftOS for SP-16", 2, ink);
        button(c, {588, 236, 165, 38}, "OK", true);
    }
    else if (page == Guide)
    {
        window(c, "Palette - Field Guide");
        c.fill({13, 48, 754, 175}, paper);
        raised(c, {13, 48, 754, 175}, true);
        for (int j = 0; j < 6; j++)
        {
            int x = 38 + j / 3 * 364, y = 66 + 31 * (j % 3);
            daub(c, {x - 10, y - 3, 24, 24}, j);
            raised(c, {x - 10, y - 3, 24, 24}, true);
            c.text(x + 26, y, pigments[j], 2, navy, true);
            c.text(x + 140, y, lines[j], 2, ink);
        }
        c.line(27, 158, 749, 158, shadow, 1);
        c.text(30, 171, "Choose a paint, then touch the steps you want to color.", 2, ink);
        c.text(30, 195, "Check Sequence. Each new hit or chord advances one step.", 2, ink);
        button(c, {15, 233, 273, 40}, "About Palette...");
        button(c, {305, 233, 162, 40}, "OK", true);
        button(c, {484, 233, 280, 40}, "Gallery Notes...");
    }
    else
    {
        string text =
            page == Programs ? (path.empty() ? "Studies" : leaf(path)) : leaf(folder.substr(0, folder.size() - 1));
        text = status.empty() ? string(page == Files ? "Open - " : "Instruments - ") + text : status;
        const bool browser = page == Files && hostFiles();
        window(c, shortName(text, browser ? 486 : 666).c_str());
        if (browser)
            button(c, {562, 8, 157, 27}, string(host_->name && *host_->name ? host_->name : "Host") + " files...");
        raised(c, {10, 45, 759, 187}, true);
        c.fill({14, 49, 751, 179}, cream);
        int count = rows();
        if (!count)
            label(c, {15, 49, 750, 175},
                  folder == root + "Samples/" ? "Put SF2 or SFZ files in the Samples folder" : "No SF2 or SFZ files in this folder",
                  ink);
        for (int j = 0; j < 4; j++)
        {
            int i = focus / 4 * 4 + j;
            if (i >= count)
                break;
            bool dir = page == Files && list[i].folder;
            string name = page == Files ? list[i].name : display->patches[i].name;
            int y = 50 + 44 * j;
            c.fill({14, y, 751, 42}, i == focus ? navy : cream);
            if (i == focus)
                dotted(c, {16, y + 2, 746, 38}, cream);
            char id[40];
            if (page == Files)
                snprintf(id, sizeof id, "%s", dir ? "Folder" : ext(name) == "sf2" ? "SF2" : "SFZ");
            else if (path.empty())
                snprintf(id, sizeof id, "%02d", i + 1);
            else
                snprintf(id, sizeof id, "%03d.%03d", display->patches[i].bank, display->patches[i].number);
            c.text(29, y + 14, id, 2, i == focus ? cream : navy);
            if (page == Files ? folder + name == path : i == selected)
                tick(c, 119, y + 15, i == focus ? cream : ink);
            c.text(142, y + 14, shortName(name, 600).c_str(), 2, i == focus ? cream : ink);
        }
        button(c, {14, 233, 127, 39}, page == Files ? "Up" : "Back");
        button(c, {150, 233, 160, 39}, "< Page");
        button(c, {320, 233, 160, 39}, "Page >");
        button(c, {495, 233, 267, 39}, "Open  " + std::to_string(count ? focus + 1 : 0) + " / " + std::to_string(count),
               true);
    }
    wasMain = page == Main;
    int first = 0, last = s.height;
    if (partial && cachedBrush == brush && s.width == W && s.height == H)
    {
        first = stepOnly ? stepTop : 8;
        last = stepEnd;
    }
    cachedBrush = brush;
    int width = first ? side : int(s.width);
    for (int j = first; j < last; j++)
    {
        auto row = s.pixels + j * s.stride;
        if (s.width == W)
            std::copy_n(p + (j * H / s.height) * W, width, row);
        else
            for (int i = 0; i < width; i++)
                row[i] = p[(j * H / s.height) * W + i * W / s.width];
    }
    *dirty = {0, int16_t(first), uint16_t(width), uint16_t(last - first)};
    return 1;
}
const sixteen_plugin_screen_t screen = {
    sizeof(screen),
    2,
    nullptr,
    [](const void* p, uint16_t w, uint16_t h)
    {
        auto& s = Palette::self(p);
        s.width = w;
        s.height = h;
        s.down = -1;
        s.openControls();
        s.open = true;
        s.screenRendered();
    },
    [](const void* p)
    {
        auto& s = Palette::self(p);
        s.open = false;
        s.remote = nullptr;
        s.down = -1;
    },
    [](const void* p, const sixteen_screen_surface_t* s, bool f, sixteen_screen_rect_t* d, uint32_t n) -> uint32_t
    {
        if (!s || !d || !n)
            return 0;
        try
        {
            return Palette::self(p).draw(*s, f, d);
        }
        catch (...)
        {
            return 0;
        }
    },
    [](const void* p, int32_t phase, int32_t x, int32_t y)
    {
        auto& s = Palette::self(p);
        int t = s.hit(x, y);
        if (phase == SIXTEEN_TOUCH_DOWN)
        {
            s.down = t;
            if (t >= 0 && s.page == Palette::Main)
            {
                s.stale = true;
                s.screenChanged();
            }
            s.downX = x;
            s.downY = y;
            return t >= 0;
        }
        if (s.down < 0)
            return false;
        if (phase == SIXTEEN_TOUCH_UP)
        {
            int target = s.down;
            if (s.page == Palette::Main)
            {
                s.stale = true;
                s.screenChanged();
            }
            s.down = -1;
            if (t == target || (std::abs(int64_t(x) - s.downX) <= 25 && std::abs(int64_t(y) - s.downY) <= 25))
            {
                try
                {
                    return s.action(target);
                }
                catch (...)
                {
                    return false;
                }
            }
        }
        return true;
    },
    [](const void* p, int32_t d) { return Palette::self(p).turn(d); },
    [](const void* p)
    {
        try
        {
            return Palette::self(p).action(Enter);
        }
        catch (...)
        {
            return false;
        }
    }};
} // namespace palette
