// See docs/LICENSE.txt
#include "plugin.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <stdexcept>
namespace palette
{
const char* const pigments[] = {"Ivory", "Impasto", "Stipple", "Sfumato", "Glaze", "Reverse"};
namespace
{
string shared;
constexpr auto Auto = CLAP_PARAM_IS_AUTOMATABLE, Step = CLAP_PARAM_IS_STEPPED;
constexpr auto Enum = Auto | Step | CLAP_PARAM_IS_ENUM;
void brushText(double v, char* s, unsigned n)
{
    snprintf(s, n, "%s", pigments[int(std::clamp(v, 0., 5.) + .5)]);
}
bool parseBrush(const char* s, double* v)
{
    for (int i = 0; i < 6; i++)
        if (!strcasecmp(s, pigments[i]))
        {
            *v = i;
            return true;
        }
    return false;
}
void switchText(double v, char* s, unsigned n)
{
    snprintf(s, n, "%s", v >= .5 ? "On" : "Off");
}
bool parseSwitch(const char* s, double* v)
{
    if (strcasecmp(s, "on") && strcasecmp(s, "off"))
        return false;
    *v = !strcasecmp(s, "on");
    return true;
}
void pct(double v, char* s, unsigned n)
{
    snprintf(s, n, "%.1f%%", v);
}
void dbText(double v, char* s, unsigned n)
{
    snprintf(s, n, "%.1f dB", v);
}
void ms(double v, char* s, unsigned n)
{
    snprintf(s, n, "%.1f ms", v);
}
const tpl::ParamInfo params[Count] = {{1, "Paint", 0, 5, 0, Enum, brushText, parseBrush},
                                      {2, "Depth", 0, 100, 82, Auto, pct, nullptr},
                                      {3, "Sequence", 0, 1, 0, Enum, switchText, parseSwitch},
                                      {4, "Steps", 1, 8, 8, Auto | Step, nullptr, nullptr},
                                      {5, "Start", 0, 150, 0, Auto, ms, nullptr},
                                      {6, "Level", -48, 6, -10, Auto, dbText, nullptr},
                                      {7, "Attack", 0, 800, 0, Auto, ms, nullptr},
                                      {8, "Release", 5, 500, 100, Auto, pct, nullptr},
                                      {9, "Tone", 0, 100, 100, Auto, pct, nullptr},
                                      {10, "Vel color", 0, 100, 0, Auto, pct, nullptr},
                                      {11, "Pressure", 0, 100, 60, Auto, pct, nullptr},
                                      {12, "Shift", -36, 36, 0, Auto | Step, nullptr, nullptr}};
constexpr auto N = CLAP_INVALID_ID;
const tpl::RemotePage pages[] = {{"Palette", {1, 2, 3, 4, 5, 6, N, N}}, {"Expression", {7, 8, 9, 10, 11, 12, N, N}}};
const char* const features[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SAMPLER, CLAP_PLUGIN_FEATURE_STEREO,
                                nullptr};
const clap_plugin_descriptor_t desc = {CLAP_VERSION_INIT,
                                       "io.github.hdslave.palette",
                                       "Palette",
                                       "hdslave",
                                       "",
                                       "",
                                       "",
                                       "0.1.1",
                                       "SoundFont and SFZ player with a paintable articulation sequence",
                                       features};
const tpl::PluginDef def = {&desc, params, Count, pages, 2, false, 1};
const clap_plugin_note_ports_t notes = {[](const clap_plugin_t*, bool in) -> uint32_t { return in ? 1 : 0; },
                                        [](const clap_plugin_t*, uint32_t i, bool in, clap_note_port_info_t* p)
                                        {
                                            if (!in || i || !p)
                                                return false;
                                            *p = {};
                                            p->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
                                            // The pedal and the wheel have no other way in.
                                            p->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
                                            strcpy(p->name, "Keys");
                                            return true;
                                        }};
const sixteen_plugin_sample_menu_t menu = {
    sizeof(menu), 1,
    [](const clap_plugin_t* p, uint32_t id, const char* path, char* why, uint32_t n)
    {
        if (id != 1 || !path || *path != '/')
            return false;
        try
        {
            auto& s = Palette::self(p);
            if (s.choose(path, 0, false, 1))
                return true;
            if (why && n)
                snprintf(why, n, "%s", s.status.c_str());
        }
        catch (...)
        {
        }
        return false;
    },
    nullptr};
} // namespace
Palette::Palette(const clap_host_t* h) : PluginBase(h, def), root(shared)
{
}
const void* Palette::onExtension(const char* id)
{
    static const clap_plugin_preset_load_t presets = {
        [](const clap_plugin_t* p, uint32_t kind, const char* where, const char* key)
        { return kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN && !where && key && self(p).preset(key); }};
    if (!strcmp(id, CLAP_EXT_PRESET_LOAD) || !strcmp(id, CLAP_EXT_PRESET_LOAD_COMPAT))
        return &presets;
    if (!strcmp(id, CLAP_EXT_NOTE_PORTS))
        return &notes;
    if (!strcmp(id, SIXTEEN_EXT_SCREEN))
        return &screen;
    if (!strcmp(id, SIXTEEN_EXT_SAMPLE_MENU))
        return &menu;
    return nullptr;
}
void Palette::mark()
{
    auto st = (const clap_host_state_t*)host_->get_extension(host_, CLAP_EXT_STATE);
    if (st && st->mark_dirty)
        st->mark_dirty(host_);
    screenChanged();
}
void Palette::paint(int i)
{
    unsigned shift = i * 3;
    pattern.store((pattern.load() & ~(7u << shift)) | (unsigned(value(Brush)) << shift));
    mark();
}
void Palette::collect()
{
    // Only the main thread can publish more work. If the mailbox is empty,
    // audio has returned the retired slot and cannot claim it again yet.
    auto m = mailbox.load(std::memory_order_acquire);
    if (!(m & 4u))
        slots[m].reset();
}
bool Palette::preset(const char* key)
{
    for (int i = 0; i < 6; i++)
        if (!strcmp(studies[i].key, key))
        {
            if (!choose("", i, true) || !display)
                return false;
            double values[Count];
            for (int j = 0; j < Count; j++)
                values[j] = params[j].def;
            pattern.store(original);
            setAllFromMain(values);
            if (hostParams_ && hostParams_->rescan)
                hostParams_->rescan(host_, CLAP_PARAM_RESCAN_VALUES);
            if (hostPresetLoad_ && hostPresetLoad_->loaded)
                hostPresetLoad_->loaded(host_, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key);
            return true;
        }
    if (hostPresetLoad_ && hostPresetLoad_->on_error)
        hostPresetLoad_->on_error(host_, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key, 0, "Unknown study");
    return false;
}
// What the title bar adds about the loaded instrument.
const char* Palette::remark() const
{
    return !display ? "Missing file" : !display->lost ? "" : ext(path) == "sf2" ? "Partial SF2" : "Partial SFZ";
}
bool Palette::choose(string name, int index, bool recall, int step)
{
    std::unique_ptr<Bank> bank;
    collect();
    stale = true;
    status.clear();
    try
    {
        if (!name.empty() && (name[0] != '/' || !validPath(name)))
            throw std::runtime_error("Invalid location");
        bank = load(name, index, sampleRate_, step);
        index = bank->selected;
    }
    catch (const std::exception& e)
    {
        status = e.what();
        screenChanged();
        if (!recall)
            return false;
    }
    catch (...)
    {
        if (!recall)
            return false;
    }
    selected = index;
    path = std::move(name);
    page = Main;
    display = bank.get();
    prepared = sampleRate_;
    if (display)
        status = remark();
    slots[back] = std::move(bank);
    back = int(mailbox.exchange(unsigned(back) | 4u, std::memory_order_acq_rel) & 3u);
    slots[back].reset();
    if (!recall)
        mark();
    if (active_ && host_->request_process)
        host_->request_process(host_);
    screenChanged();
    return true;
}
bool Palette::saveExtra(const clap_ostream_t* st) const
{
    string rel = path.compare(0, root.size(), root) == 0 ? path.substr(root.size()) : path;
    uint8_t bytes[1032] = {'P', 'L', uint8_t(selected), uint8_t(selected >> 8)};
    unsigned colors = pattern.load();
    for (int i = 0; i < 3; i++)
        bytes[4 + i] = uint8_t(colors >> (8 * i));
    bytes[7] = uint8_t(rel.size());
    bytes[8] = uint8_t(rel.size() >> 8);
    memcpy(bytes + 9, rel.data(), rel.size());
    size_t size = 9 + rel.size(), p = 0;
    while (p < size)
    {
        auto n = st->write(st, bytes + p, size - p);
        if (n <= 0 || uint64_t(n) > size - p)
            return false;
        p += n;
    }
    return true;
}
bool Palette::loadExtra(const uint8_t* p, size_t n)
{
    try
    {
        if (n < 9 || n > 1032 || (memcmp(p, "PL", 2) && memcmp(p, "MP", 2)) || n != 9u + p[7] + (p[8] << 8))
            return false;
        int index = p[2] + 256 * p[3];
        if (index > 4095)
            return false;
        unsigned bits = p[4] | p[5] << 8 | p[6] << 16;
        for (int i = 0; i < 8; i++)
            if (((bits >> (3 * i)) & 7) > 5)
                return false;
        string name((const char*)p + 9, n - 9);
        if (!name.empty())
        {
            if (!validPath(name))
                return false;
            if (name[0] != '/')
                name = root + name;
            if (!validPath(name) || (ext(name) != "sf2" && ext(name) != "sfz"))
                return false;
        }
        if (active_)
            choose(std::move(name), index, true);
        else
        {
            path = std::move(name);
            selected = index;
            display = nullptr;
        }
        pattern.store(bits);
        return true;
    }
    catch (...)
    {
        return false;
    }
}
bool Palette::onActivate(double rate)
{
    if (!std::isfinite(rate) || rate < 8000 || rate > 384000)
        return false;
    engine.rate = rate;
    for (int i = 0; i < Count; i++)
        engine.param[i] = float(value(i));
    onReset();
    // Stopping and starting again at the same rate needs no second reading of the file.
    return (display && prepared == rate) || choose(path, selected, true);
}
void Palette::onReset()
{
    engine.reset();
    if (highlight.exchange(-1) != -1 && open.load(std::memory_order_relaxed))
        screenChanged();
}
void Palette::onParamChanged(uint32_t i, double x)
{
    engine.control(i, float(x));
    if ((i == Brush || i == Seq || i == Length) && open.load(std::memory_order_relaxed))
        screenChanged();
}
clap_process_status Palette::onProcess(const clap_process_t* p)
{
    if (!p->audio_outputs_count || !p->audio_outputs || !p->audio_outputs[0].data32 ||
        p->audio_outputs[0].channel_count < 2)
        return CLAP_PROCESS_ERROR;
    if (mailbox.load(std::memory_order_acquire) & 4)
    {
        front = int(mailbox.exchange(unsigned(front), std::memory_order_acq_rel) & 3u);
        engine.adopt(slots[front].get());
        if (host_->request_callback)
            host_->request_callback(host_);
    }
    engine.pattern = pattern.load(std::memory_order_relaxed);
    engine.transport(p->transport);
    auto& out = p->audio_outputs[0];
    out.constant_mask = 0;
    // Equal automation values still supersede pending UI edits. They need
    // no slice boundary, and a per-frame lane can otherwise split every voice.
    uint32_t at = 0;
    auto render = [&](uint32_t until)
    {
        if (until > at)
            engine.render(out.data32[0] + at, out.data32[1] + at, until - at);
        at = until;
    };
    auto events = p->in_events;
    const uint32_t count = events ? events->size(events) : 0;
    for (uint32_t i = 0; i < count; i++)
    {
        auto e = events->get(events, i);
        if (!e || e->space_id != CLAP_CORE_EVENT_SPACE_ID)
            continue;
#ifndef PALETTE_REFERENCE
        if (e->type == CLAP_EVENT_PARAM_VALUE && e->size >= sizeof(clap_event_param_value_t))
        {
            auto a = reinterpret_cast<const clap_event_param_value_t*>(e);
            int index = indexOf(a->param_id);
            if (index >= 0 && a->value == engine.param[index])
            {
                paramEvent(e);
                continue;
            }
        }
#endif
        render(std::clamp(e->time, at, p->frames_count));
        if (!paramEvent(e))
            engine.event(e);
    }
    render(p->frames_count);
    int lit = engine.param[Seq] ? engine.cursor - 1 : -1;
    if (highlight.load(std::memory_order_relaxed) != lit)
    {
        highlight.store(lit, std::memory_order_relaxed);
        if (open.load(std::memory_order_relaxed))
            screenChanged();
    }
    return engine.awake() ? CLAP_PROCESS_CONTINUE : CLAP_PROCESS_SLEEP;
}
namespace
{
const clap_plugin_factory_t factory = {
    [](const clap_plugin_factory_t*) -> uint32_t { return 1; },
    [](const clap_plugin_factory_t*, uint32_t i) -> const clap_plugin_descriptor_t* { return i ? nullptr : &desc; },
    [](const clap_plugin_factory_t*, const clap_host_t* h, const char* id) -> const clap_plugin_t*
    {
        if (!h || !id || !clap_version_is_compatible(h->clap_version) || strcmp(id, desc.id))
            return nullptr;
        try
        {
            return (new Palette(h))->clapPlugin();
        }
        catch (...)
        {
            return nullptr;
        }
    }};
unsigned users = 0;
bool entry(const char* path)
{
    if (!users++)
    {
        string p = path ? path : "";
        size_t folder = p.rfind("/Plugins/");
        const char* env = getenv("BOOTMENU_STICK");
        shared = folder != string::npos && p.front() == '/' ? p.substr(0, folder) : (env && *env ? env : "/root/data");
        if (shared.empty() || shared.back() != '/')
            shared += '/';
    }
    return true;
}
void finish()
{
    if (users)
        --users;
}
const void* get(const char* id)
{
    if (!id)
        return nullptr;
    if (!strcmp(id, CLAP_PRESET_DISCOVERY_FACTORY_ID) || !strcmp(id, CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT))
        return &discovery;
    return !strcmp(id, CLAP_PLUGIN_FACTORY_ID) ? &factory : nullptr;
}
} // namespace
} // namespace palette
extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry = {CLAP_VERSION_INIT, palette::entry, palette::finish,
                                                               palette::get};
