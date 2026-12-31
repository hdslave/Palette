// See docs/LICENSE.txt
#include <clap/clap.h>
#include <sixteen/sample-menu.h>
#include <sixteen/screen.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <dlfcn.h>
#include <unistd.h>
#include <vector>
#include <string>
#include <atomic>
#include <algorithm>
#include <thread>
#include <chrono>

#define CHECK(x)                                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(x))                                                                                                      \
        {                                                                                                              \
            fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x);                                                            \
            abort();                                                                                                   \
        }                                                                                                              \
    } while (0)
extern "C" __attribute__((used, noinline)) void bench_begin()
{
    asm volatile("nop" ::: "memory");
}
extern "C" __attribute__((used, noinline)) void bench_end()
{
    asm volatile("nop\nnop" ::: "memory");
}
using std::string;
using std::vector;
static clap_id suggested = CLAP_INVALID_ID;
static bool offerControls = true, offerFiles = false;
static std::string asked;
static std::atomic<int> redraws{0};
const sixteen_host_screen_t canvas = {sizeof(canvas), 2, [](const void*) { redraws++; }};
const clap_host_remote_controls_t controls = {[](const clap_host_t*) {},
                                              [](const clap_host_t*, clap_id id) { suggested = id; }};
const sixteen_host_sample_menu_t files = {sizeof(files), SIXTEEN_SAMPLE_MENU_VERSION,
                                          [](const clap_host_t*, const sixteen_sample_request_t* r)
                                          {
                                              asked = r->types;
                                              return true;
                                          }};
clap_host_t host = {CLAP_VERSION_INIT,
                    nullptr,
                    "Studio",
                    "Test",
                    "",
                    "1",
                    [](const clap_host_t*, const char* name) -> const void* {
                        if (offerFiles && !strcmp(name, SIXTEEN_EXT_SAMPLE_MENU_HOST))
                            return &files;
                        if (!strcmp(name, SIXTEEN_EXT_SCREEN_HOST))
                            return &canvas;
                        return offerControls && !strcmp(name, CLAP_EXT_REMOTE_CONTROLS) ? &controls : nullptr;
                    },
                    [](const clap_host_t*) {},
                    [](const clap_host_t*) {},
                    [](const clap_host_t*) {}};
int main(int argc, char** argv)
{
    CHECK(argc >= 2);
    auto lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!lib)
        fprintf(stderr, "%s\n", dlerror());
    CHECK(lib);
    auto e = (const clap_plugin_entry_t*)dlsym(lib, "clap_entry");
    CHECK(e);
    char cwd[4096];
    CHECK(getcwd(cwd, sizeof cwd));
    string root = string(cwd) + "/build/stick/";
    CHECK(e->init((root + "Plugins/Palette.clap").c_str()));
    auto f = (const clap_plugin_factory_t*)e->get_factory(CLAP_PLUGIN_FACTORY_ID);
    auto p = f->create_plugin(f, &host, f->get_plugin_descriptor(f, 0)->id);
    CHECK(p && p->init(p) && p->activate(p, 44100, 1, 64));
    auto screen = (const sixteen_plugin_screen_t*)p->get_extension(p, SIXTEEN_EXT_SCREEN);
    vector<uint32_t> frame(782 * 285, 0xdeadbeef);
    auto snap = [&](string name, bool force = true)
    {
        sixteen_screen_surface_t surface{sizeof(surface), 2, frame.data(), 780, 285, 782, 0, 0};
        sixteen_screen_rect_t area;
        CHECK(screen->render(p, &surface, force, &area, 1) == 1);
        if (!force)
        {
            auto partial = frame;
            if (name == "chord" || name == "next")
                CHECK(area.width == 352 && area.height == 58);
            CHECK(screen->render(p, &surface, true, &area, 1) == 1);
            CHECK(frame == partial);
        }
        FILE* file = fopen(("build/" + name + ".raw").c_str(), "wb");
        CHECK(file);
        for (int j = 0; j < 285; j++)
        {
            CHECK(frame[j * 782 + 780] == 0xdeadbeef && frame[j * 782 + 781] == 0xdeadbeef);
            fwrite(&frame[j * 782], 4, 780, file);
        }
        fclose(file);
    };
    CHECK(screen);
    screen->on_open(p, 780, 285);
    snap("studio");
    auto menu = (const sixteen_plugin_sample_menu_t*)p->get_extension(p, SIXTEEN_EXT_SAMPLE_MENU);
    auto state = (const clap_plugin_state_t*)p->get_extension(p, CLAP_EXT_STATE);
    auto param = (const clap_plugin_params_t*)p->get_extension(p, CLAP_EXT_PARAMS);
    char words[64];
    CHECK(param->value_to_text(p, 1, 1.6, words, sizeof words) && !strcmp(words, "Stipple"));
    CHECK(!param->value_to_text(p, 1, NAN, words, sizeof words));
    auto save = [&]()
    {
        string data;
        clap_ostream_t out{&data, [](const clap_ostream_t* s, const void* src, uint64_t n) -> int64_t
                           {
                               n = std::min<uint64_t>(n, 5);
                               ((string*)s->ctx)->append((const char*)src, n);
                               return n;
                           }};
        CHECK(state->save(p, &out));
        return data;
    };
    auto restore = [&](string data)
    {
        clap_istream_t in{&data, [](const clap_istream_t* s, void* dest, uint64_t n) -> int64_t
                          {
                              auto& v = *(string*)s->ctx;
                              n = std::min<uint64_t>({n, 7, v.size()});
                              memcpy(dest, v.data(), n);
                              v.erase(0, n);
                              return n;
                          }};
        return state->load(p, &in);
    };
    auto load = [&](string file, bool good = true)
    {
        char why[160]{};
        bool ok = menu->load(p, 1, (root + "Samples/" + file).c_str(), why, sizeof why);
        if (good != ok)
            fprintf(stderr, "%s %s\n", file.c_str(), why);
        CHECK(good == ok);
        if (!ok)
            CHECK(*why);
    };
    auto tap = [&](int x, int y)
    {
        CHECK(screen->touch(p, SIXTEEN_TOUCH_DOWN, x, y));
        CHECK(screen->touch(p, SIXTEEN_TOUCH_UP, x + 2, y + 3));
    };
    struct Inputs
    {
        union Item
        {
            clap_event_header_t h;
            clap_event_note_t note;
            clap_event_param_value_t par;
            clap_event_note_expression_t exp;
            clap_event_midi_t midi;
        };
        vector<Item> items;
        clap_input_events_t list{this,
                                 [](const clap_input_events_t* e) { return uint32_t(((Inputs*)e->ctx)->items.size()); },
                                 [](const clap_input_events_t* e, uint32_t i) -> const clap_event_header_t*
                                 { return &((Inputs*)e->ctx)->items.at(i).h; }};
        void note(int key = 60, double vel = 1, int id = 1, uint32_t t = 0, int type = CLAP_EVENT_NOTE_ON)
        {
            Item a{};
            a.note = {{sizeof(a.note), t, 0, uint16_t(type), 0}, id, 0, 0, int16_t(key), vel};
            items.push_back(a);
        }
        void set(int id, double value, uint32_t t = 0)
        {
            Item a{};
            a.par = {{sizeof(a.par), t, 0, CLAP_EVENT_PARAM_VALUE, 0}, unsigned(id), nullptr, -1, -1, -1, -1, value};
            items.push_back(a);
        }
        void expression(int what, double value, int id = -1)
        {
            Item a{};
            a.exp = {{sizeof(a.exp), 0, 0, CLAP_EVENT_NOTE_EXPRESSION, 0}, what, id, 0, 0, -1, value};
            items.push_back(a);
        }
        void midi(int status, int a, int b)
        {
            Item x{};
            x.midi = {{sizeof(x.midi), 0, 0, CLAP_EVENT_MIDI, 0}, 0, {uint8_t(status), uint8_t(a), uint8_t(b)}};
            items.push_back(x);
        }
    } in;
    clap_output_events_t results{nullptr, [](const clap_output_events_t*, const clap_event_header_t*) { return true; }};
    float left[64], right[64];
    float* channels[] = {left, right};
    clap_audio_buffer_t output{channels, nullptr, 2, 0, 0};
    clap_process_t process{};
    process.audio_outputs = &output;
    process.audio_outputs_count = 1;
    process.in_events = &in.list;
    process.out_events = &results;
    CHECK(p->start_processing(p));
    vector<double> ns;
    auto run = [&](int n = 64, bool bench = false)
    {
        process.frames_count = n;
        std::fill_n(left, 64, NAN);
        std::fill_n(right, 64, NAN);
        auto t = std::chrono::steady_clock::time_point{};
        if (bench && argc == 4)
            t = std::chrono::steady_clock::now();
        if (bench)
            bench_begin();
        auto code = p->process(p, &process);
        if (bench)
            bench_end();
        if (bench && argc == 4)
            ns.push_back(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t).count());
        CHECK(code != CLAP_PROCESS_ERROR);
        in.items.clear();
        for (int i = 0; i < n; i++)
            CHECK(std::isfinite(left[i]) && std::isfinite(right[i]) && std::abs(left[i]) <= 1 &&
                  std::abs(right[i]) <= 1);
        if (n < 64)
            CHECK(std::isnan(left[n]) && std::isnan(right[n]));
        return code;
    };
    auto render = [&](int n, int block = 64)
    {
        vector<float> result;
        while (n > 0)
        {
            int count = std::min(n, block);
            run(count);
            for (int i = 0; i < count; i++)
            {
                result.push_back(left[i]);
                result.push_back(right[i]);
            }
            n -= count;
        }
        return result;
    };
    auto power = [](const vector<float>& x, int c, int first = 0)
    {
        double sum = 0;
        for (size_t i = 2 * first + c; i < x.size(); i += 2)
            sum += x[i] * x[i];
        return sqrt(sum / (x.size() / 2 - first));
    };
    auto freq = [](const vector<float>& x, int c)
    {
        int crossings = 0;
        for (size_t i = c + 2; i < x.size(); i += 2)
            if (x[i - 2] < 0 && x[i] >= 0)
                crossings++;
        return crossings * 44100. / (x.size() / 2);
    };
    auto strike = [&](int key, int vel, int n = 8820, int k = 64)
    {
        p->reset(p);
        in.note(key, vel / 127.);
        return render(n, k);
    };
    if (argc > 2)
    {
        string scene = argv[2];
        load(scene == "sf2" ? "Acrylic.sf2" : scene == "seam" ? "Edge.sfz" : scene == "filter" ? "Sweep.sfz" : scene == "decay" ? "Decay.sfz" : "Layer.sfz");
        uint32_t hash = 2166136261u;
        int repeats = argc > 3 ? atoi(argv[3]) : 1;
        ns.reserve(repeats * 192);
        for (int j = 0; j < repeats * 192; j++)
        {
            int block = j % 192;
            if (!block)
                p->reset(p);
            int voices = scene == "solo" ? 1 : scene == "octet" ? 8 : 16;
            if (scene == "sweep")
            {
                in.set(1, (block / 8) % 6);
                in.set(2, block * 13 % 101);
                in.set(5, block % 17);
                in.set(9, block % 3 ? 100 : block * 53 % 101);
                in.expression(CLAP_NOTE_EXPRESSION_TUNING, (block * 23 % 289 - 144) / 4.);
                in.expression(CLAP_NOTE_EXPRESSION_PRESSURE, (block % 11) * .1);
                if (!(block % 4))
                    for (int k = 0; k < 5; ++k)
                        in.note((block * 5 + k * 17) % 128, (1 + (block + k * 11) % 127) / 127., 200 + block * 5 + k);
            }
            else if (!block || block == 64 || block == 128)
                for (int i = 0; i < voices; i++)
                    in.note(scene == "unity" ? 60 : 48 + (i * 7) % 29, .57, 17 * block + i, block == 64 ? 7 : 0);
            if (block == 128)
                for (int i = 0; i < voices; i++)
                    in.note(51 + (i * 7) % 29, .6, 3000 + i, 12);
            if (scene.compare(0, 5, "split") == 0)
                for (int i = 0; i < 64; i += std::max(1, atoi(scene.c_str() + 5)))
                    in.set(6, -10, i);
            run(64, true);
            for (auto* c : channels)
                for (int i = 0; i < 64; i++)
                {
                    uint32_t u;
                    memcpy(&u, c + i, 4);
                    hash = (hash ^ u) * 16777619u;
                }
        }
        printf("%s %08x\n", scene.c_str(), hash);
        if (!ns.empty())
        {
            auto metrics = [&](const char* name, vector<double> m)
            {
                std::sort(m.begin(), m.end());
                double mean = 0;
                for (auto v : m)
                    mean += v;
                printf("%s mean %.0f median %.0f p99 %.0f p999 %.0f max %.0f ns\n", name, mean / m.size(),
                       m[m.size() / 2], m[m.size() * 99 / 100], m[m.size() * 999 / 1000], m.back());
            };
            vector<double> chord, steal, pair;
            for (size_t i = 0; i < ns.size(); i++)
            {
                if (i % 192 == 0)
                    chord.push_back(ns[i]);
                if (i % 192 == 128)
                    steal.push_back(ns[i]);
                if (i)
                    pair.push_back(ns[i] + ns[i - 1]);
            }
            metrics("all", ns);
            metrics("start", chord);
            metrics("replace", steal);
            metrics("pair", pair);
        }
    }
    else
    {
        auto init = save();
        auto* pages = static_cast<const clap_plugin_remote_controls_t*>(p->get_extension(p, CLAP_EXT_REMOTE_CONTROLS));
        CHECK(pages && pages->count(p) == 2 && suggested == 0);
        clap_remote_controls_page_t page{};
        CHECK(pages->get(p, 1, &page));
        CHECK(!strcmp(page.page_name, "Expression"));
        for (int i = 0; i < 6; ++i)
            CHECK(page.param_ids[i] == clap_id(7 + i));
        auto firstPage = frame;
        tap(256, 197);
        CHECK(suggested == page.page_id);
        snap("expression", false);
        CHECK(frame != firstPage && save() == init);
        screen->on_close(p);
        suggested = CLAP_INVALID_ID;
        screen->on_open(p, 780, 285);
        CHECK(suggested == 1);
        tap(256, 197);
        CHECK(suggested == 0 && save() == init);
        snap("palette-return", false);
        CHECK(frame == firstPage);
        screen->on_close(p);
        offerControls = false;
        screen->on_open(p, 780, 285);
        CHECK(!screen->touch(p, SIXTEEN_TOUCH_DOWN, 256, 197));
        screen->on_close(p);
        offerControls = true;
        screen->on_open(p, 780, 285);
        // In the synthetic library a folder comes first, then Acrylic.sf2. Enter through
        // the default browser, even when there is no host file picker.
        tap(90, 104);
        tap(100, 70);
        CHECK(save() == init);
        tap(750, 20);
        tap(90, 104);
        CHECK(screen->selector_turn(p, 1) && screen->selector_push(p));
        CHECK(save().find("Samples/Acrylic.sf2") != string::npos);
        CHECK(restore(init));
        for (int i = 0; i < 6; i++)
        {
            auto x = strike(60, 100);
            CHECK(power(x, 0) > .005);
            CHECK(x == strike(60, 100, 8820, 13));
            tap(312, 62);
        }
        tap(26, 24);
        snap("about", false);
        tap(660, 250);
        tap(320, 24);
        snap("guide");
        tap(391, 255);
        tap(734, 131);
        snap("note", false);
        tap(400, 250);
        snap("impasto", false);
        for (int i = 2; i <= 5; i++)
        {
            CHECK(screen->selector_turn(p, 1));
            snap("card" + std::to_string(i + 1), false);
        }
        CHECK(screen->selector_turn(p, 1));
        CHECK(screen->selector_push(p));
        CHECK(save() == init);
        // The host's own browser is offered only by a host that has one, under that host's name.
        tap(90, 104);
        snap("browse-alone");
        auto alone = frame;
        CHECK(!screen->touch(p, SIXTEEN_TOUCH_DOWN, 640, 20));
        offerFiles = true;
        snap("browse");
        CHECK(frame != alone);
        tap(640, 20);
        CHECK(asked == "sf2;sfz" && save() == init);
        offerFiles = false;
        tap(750, 20);
        // Studies opens their list and keeps the one that plays.
        tap(312, 62);
        auto giverny = save();
        CHECK(giverny != init);
        tap(254, 104);
        CHECK(save() == giverny);
        snap("studies");
        CHECK(screen->selector_turn(p, 1) && screen->selector_push(p));
        CHECK(save() != giverny && save() != init);
        load("Acrylic.sf2");
        tap(254, 104);
        CHECK(save() == init);
        CHECK(screen->selector_push(p) && save() == init);
        // A project may ask for a Study that this version does not have. The list of Studies is the way out.
        auto study = strike(60, 127);
        string future = init;
        future[future.find("PL") + 2] = 100;
        CHECK(restore(future) && power(strike(60, 127), 0) == 0);
        tap(254, 104);
        CHECK(screen->selector_push(p) && save() == init && strike(60, 127) == study);
        load("Acrylic.sf2");
        auto sf2 = save();
        CHECK(sf2.find("Samples/Acrylic.sf2") != string::npos && sf2.find(root) == string::npos);
        auto a = strike(60, 50);
        CHECK(std::abs(freq(a, 0) - 440) <= 5 && power(a, 1) == 0);
        auto b = strike(60, 127);
        CHECK(std::abs(freq(b, 0) - 660) <= 5 && power(b, 1) == 0 && power(b, 0) > 4 * power(a, 0));
        tap(312, 62);
        auto c = strike(60, 127);
        CHECK(std::abs(freq(c, 1) - 1320) <= 5 && power(c, 0) == 0);
        CHECK(screen->selector_turn(p, -1));
        snap("bank");
        CHECK(screen->selector_push(p));
        CHECK(save() == sf2);
        CHECK(restore(sf2) && strike(60, 127) == b);
        load("Sixteen.sf2");
        CHECK(std::abs(freq(strike(60, 127), 0) - 660) <= 5);
        load("Layer.sfz");
        auto saved = save();
        auto l = strike(60, 127);
        CHECK(std::abs(freq(l, 0) - 440) <= 5 && std::abs(freq(l, 1) - 660) <= 5);
        CHECK(l == strike(60, 127, 8820, 1));
        auto low = strike(60, 60);
        CHECK(std::abs(freq(low, 1) - 440) <= 5);
        auto pitched = strike(67, 127);
        CHECK(std::abs(freq(pitched, 0) - 659.255) <= 6);
        CHECK(pitched == strike(67, 127, 8820, 37));
        CHECK(std::abs(freq(strike(84, 127), 0) - 1760) <= 5);
        CHECK(std::abs(freq(strike(48, 127), 0) - 220) <= 5);
        for (auto bad : {"Short.sf2", "Cycle.sfz", "Escape.sfz", "Missing.sfz", "Unknown.sfz"})
        {
            load(bad, false);
            CHECK(save() == saved && strike(60, 127) == l);
        }
        // One bad zone or value costs itself, not the instrument.
        load("Range.sf2");
        CHECK(power(strike(60, 50), 0) == 0 && strike(60, 127) == b);
        snap("partial");
        load("Bad.sfz");
        strike(60, 127, 64);
        load("Loop.sfz");
        strike(60, 127, 64);
        // A bank whose first program is damaged opens at the next one, and the arrows step over it.
        load("Broken.sf2");
        CHECK(strike(60, 127) == c);
        tap(312, 62);
        CHECK(strike(60, 127) == c);
        load("Plain.sfz");
        auto plain = strike(60, 127);
        // No paint moves a sound to the side.
        for (int i = 0; i < 6; i++)
        {
            in.set(1, i);
            in.set(2, 100);
            run();
            auto painted = strike(60, 127);
            bool centered = power(painted, 0) > 0;
            for (size_t j = 0; j < painted.size(); j += 2)
                centered &= painted[j] == painted[j + 1];
            CHECK(centered && (i == 0) == (painted == plain));
        }
        in.set(1, 0);
        in.set(2, 82);
        run();
        load("Streamed.sfz");
        CHECK(strike(60, 127) == plain);
        load("Mac.sfz");
        CHECK(strike(60, 127) == plain);
        load("Mixed.sfz");
        CHECK(strike(60, 127) == plain && power(strike(61, 127), 0) > power(plain, 0));
        load("Shift.sfz");
        CHECK(std::abs(freq(strike(72, 127, 4000), 0) - 440) < 14 && power(strike(60, 127), 0) == 0);
        load("Layer.sfz");
        CHECK(!restore(saved.substr(0, saved.size() - 1)) && save() == saved);
        string lost = saved;
        lost.replace(lost.find("Layer"), 5, "never");
        CHECK(restore(lost) && save() == lost && power(strike(60, 127), 0) == 0);
        CHECK(restore(saved) && save() == saved && strike(60, 127) == l);
        for (int i = 0; i < 4; i++)
        {
            p->reset(p);
            in.note(60, 1, 12, 7);
            run(16);
            for (int j = 0; j <= 7; j++)
                CHECK(left[j] == 0);
            CHECK(left[8] != 0);
        }
        p->reset(p);
        in.note();
        in.expression(CLAP_NOTE_EXPRESSION_TUNING, 12);
        CHECK(std::abs(freq(render(8820), 0) - 880) <= 5);
        p->reset(p);
        in.note();
        auto normal = render(4410);
        in.expression(CLAP_NOTE_EXPRESSION_PRESSURE, 1, 1);
        CHECK(power(render(4410), 0) > power(normal, 0) * 1.2);
        in.note(60, 0, 1, 0, CLAP_EVENT_NOTE_CHOKE);
        render(1024);
        CHECK(run() == CLAP_PROCESS_SLEEP);
        // The host's MIDI: bend, pressure, the pedal and the wheel.
        load("Plain.sfz");
        p->reset(p);
        in.midi(0xe0, 0, 0);
        in.note();
        CHECK(std::abs(freq(render(22050), 0) - 392) <= 3);
        load("Plain.sfz");
        in.note();
        auto low2 = render(22050);
        CHECK(std::abs(freq(low2, 0) - 392) <= 3); // the wheel is still down after a change of sound
        in.midi(0xe0, 0, 64);
        run();
        CHECK(std::abs(freq(render(22050), 0) - 440) <= 3);
        p->reset(p);
        in.midi(0xb0, 64, 127);
        in.note();
        run();
        in.note(60, 0, 1, 0, CLAP_EVENT_NOTE_OFF);
        render(8820);
        CHECK(power(render(4410), 0) > .05);
        in.midi(0xb0, 64, 0);
        render(8820);
        CHECK(run() == CLAP_PROCESS_SLEEP);
        in.midi(0xb0, 64, 127);
        in.note();
        run();
        in.note(-1, 0, -1, 0, CLAP_EVENT_NOTE_OFF);
        in.items.back().note.channel = in.items.back().note.port_index = -1;
        render(8820);
        CHECK(run() == CLAP_PROCESS_SLEEP); // the host's stop is stronger than a foot
        p->reset(p);
        in.midi(0xb0, 1, 127);
        run();
        CHECK(strike(60, 127) == plain); // reset lets the wheel go
        in.midi(0xb0, 1, 127);
        in.note();
        CHECK(render(8820) != plain);
        // Cutting a loud low note is a short fade, never a jump.
        auto jump = [](const vector<float>& x)
        {
            float most = 0;
            for (size_t i = 2; i < x.size(); i++)
                most = std::max(most, std::abs(x[i] - x[i - 2]));
            return most;
        };
        for (int how = 0; how < 3; how++)
        {
            strike(36, 127, 4410);
            auto before = render(100);
            if (how == 0)
                in.note(36, 0, 1, 0, CLAP_EVENT_NOTE_CHOKE);
            if (how == 1)
            {
                in.note(-1, 0, -1, 0, CLAP_EVENT_NOTE_CHOKE);
                in.items.back().note.channel = in.items.back().note.port_index = -1;
            }
            if (how == 2)
                load("Plain.sfz");
            auto after = render(1024);
            before.insert(before.end(), after.begin(), after.end());
            CHECK(jump(before) < .02 && run() == CLAP_PROCESS_SLEEP);
        }
        // Two mono halves of a stereo recording sound the same from one voice, and leave room for twice the notes.
        load("Twin.sf2");
        vector<float> halves[2];
        for (int program = 0; program < 2; program++)
        {
            if (program)
                tap(312, 62);
            halves[program] = strike(60, 90, 20000);
            CHECK(std::abs(freq(halves[program], 0) - 440) < 5 && std::abs(freq(halves[program], 1) - 660) < 5);
            CHECK(power(halves[program], 0) > .01);
            for (int key = 61; key < 73; key++)
                in.note(key, .8);
            render(500);
            for (int key = 61; key < 73; key++)
                in.note(key, 0, 1, 0, CLAP_EVENT_NOTE_OFF);
            render(8820);
            CHECK((power(render(441), 0) > .001) == !program);
        }
        for (size_t i = 0; i < halves[0].size(); i++)
            CHECK(std::abs(halves[0][i] - halves[1][i]) < 1.e-6f);
        load("Plain.sfz");
        // A cut note keeps its shape while it fades: the line it draws never bends much more than the tone does.
        auto bend = [](const vector<float>& x)
        {
            float most = 0;
            for (size_t i = 4; i < x.size(); i++)
                most = std::max(most, std::abs(x[i] - 2 * x[i - 2] + x[i - 4]));
            return most;
        };
        strike(60, 127, 4410);
        const float still = bend(render(1000));
        for (int late = 0; late < 100; late += 9)
        {
            auto cut = render(late + 100);
            in.note(60, 0, 1, 0, CLAP_EVENT_NOTE_CHOKE);
            auto after = render(1024);
            cut.insert(cut.end(), after.begin(), after.end());
            CHECK(bend(cut) < 2 * still && run() == CLAP_PROCESS_SLEEP);
            strike(60, 127, 4410);
        }
        // Chords that cut each other off faster than they can fade.
        for (int round = 0; round < 12; round++)
        {
            for (int key = 40; key < 40 + 5 + 3 * round; key++)
                in.note(key, .7);
            if (round % 3 == 1)
                render(20 + round);
            in.note(-1, 0, -1, 0, CLAP_EVENT_NOTE_CHOKE);
            in.items.back().note.channel = in.items.back().note.port_index = -1;
            for (int key = 50; key < 50 + 2 * round; key++)
                in.note(key, .5);
            render(round % 2 ? 9 : 300);
        }
        in.note(-1, 0, -1, 0, CLAP_EVENT_NOTE_CHOKE);
        in.items.back().note.channel = in.items.back().note.port_index = -1;
        render(1024);
        CHECK(run() == CLAP_PROCESS_SLEEP);
        // A loop stays a pure tone far above its own pitch: what is left without the tone is 75 dB down.
        for (int key : {60, 67, 77, 84, 91, 101})
        {
            auto x = strike(key, 127, 44100);
            const double turn = 2 * 3.14159265358979 * 440 * exp2((key - 60) / 12.) / 44100;
            double c = 0, d = 0, all = 0, rest = 0;
            const int from = 4410, count = 35280;
            auto window = [&](int i) { return .5 - .5 * cos(2 * 3.14159265358979 * i / count); };
            for (int i = 0; i < count; i++)
            {
                c += 4. / count * window(i) * x[2 * (from + i)] * cos(turn * i);
                d += 4. / count * window(i) * x[2 * (from + i)] * sin(turn * i);
            }
            for (int i = 0; i < count; i++)
            {
                const double y = x[2 * (from + i)], z = y - c * cos(turn * i) - d * sin(turn * i);
                all += y * y;
                rest += z * z;
            }
            const double noise = 10 * log10(rest / all);
            printf("loop %+d: noise %.1f dB\n", key - 60, noise);
            CHECK(noise < -75);
        }
        // Decibels fall in a straight line: 50 a second, to rest at -20, then 50 a second again.
        load("Fade.sf2");
        auto peak = [](const vector<float>& x, double seconds)
        {
            float most = 0;
            for (size_t i = size_t(seconds * 44100) * 2, n = i + 400; i < n; i++)
                most = std::max(most, std::abs(x[i]));
            return 20 * std::log10(most);
        };
        auto fade = strike(60, 127, 44100);
        const double top = peak(fade, 0.0);
        CHECK(std::abs(top - peak(fade, .2) - 10) < .3 && std::abs(top - peak(fade, .9) - 20) < .3);
        CHECK(fade == strike(60, 127, 44100, 37));
        in.note(60, 0, 1, 0, CLAP_EVENT_NOTE_OFF);
        fade = render(44100);
        CHECK(std::abs(peak(fade, .1) - peak(fade, .5) - 20) < .3);
        render(44100);
        CHECK(run() == CLAP_PROCESS_SLEEP);
        // A 440 Hz tone two octaves above a 12 dB filter loses 24 dB. With an envelope it opens first.
        load("Dull.sfz");
        CHECK(std::abs(20 * std::log10(power(strike(60, 127), 0, 2000) / power(plain, 0, 2000)) + 24) < 1);
        load("Sweep.sfz");
        auto sweep = strike(60, 127, 44100);
        CHECK(peak(sweep, .02) > peak(sweep, .8) + 15);
        for (int block : {1, 13, 37})
            CHECK(sweep == strike(60, 127, 44100, block));
        in.note(60, 0, 1, 0, CLAP_EVENT_NOTE_OFF);
        render(4096);
        CHECK(run() == CLAP_PROCESS_SLEEP);
        // The file's own lines: here the velocity opens the filter, from 23 dB down, and leaves the level alone.
        auto loud = [&](int vel) { return 20 * std::log10(power(strike(60, vel), 0, 2000)); };
        load("Moves.sf2");
        const double full = loud(127);
        CHECK(std::abs(full - loud(64)) < .2 && std::abs(full - loud(1) - 23.3) < .5);
        for (int block : {1, 13, 37})
            CHECK(strike(60, 20) == strike(60, 20, 8820, block));
        // The second program adds the usual 96 dB of velocity to that.
        tap(312, 62);
        CHECK(std::abs(full - loud(127)) < .01 && std::abs(full - loud(64) - 11.9) < .2);
        // Half a table is as good as the lines in it that are whole.
        load("Torn.sf2");
        CHECK(std::abs(loud(127) - loud(1)) < .01 && std::abs(full - loud(127) - 24) < 1);
        // The switches make no sound. The last one pressed chooses.
        load("Switch.sfz");
        CHECK(std::abs(freq(strike(60, 127, 2000), 0) - 880) < 25 && power(strike(24, 127), 0) == 0);
        in.note(60);
        CHECK(std::abs(freq(render(4000), 0) - 440) < 14);
        CHECK(std::abs(freq(strike(60, 127, 2000), 0) - 880) < 25); // reset: the file's own choice
        load("Chance.sfz");
        auto draws = [&]()
        {
            p->reset(p);
            string s;
            for (int i = 0; i < 24; i++)
            {
                in.note(60, 1, i);
                s += freq(render(2000), 0) > 600 ? 'b' : 'a';
                render(3000);
            }
            return s;
        };
        auto drawn = draws();
        CHECK(drawn.find('a') != string::npos && drawn.find('b') != string::npos && drawn == draws());
        // Kits that were moved: the folders that came along are enough, a name alone is not.
        load("Plain.sfz");
        const auto here = strike(60, 100);
        for (const char* file : {"Moved", "Drive", "Folder", "Stroke", "Self", "Above", "Beside", "Works", "Open"})
        {
            load(string("Kit/Keys/") + file + ".sfz");
            CHECK(strike(60, 100) == here);
        }
        load("Kit/Keys/Stray.sfz", false);
        // The sharpest corner in a loop, or in what comes after the key goes up somewhere in it.
        auto corner = [&](const char* file, int key, int held)
        {
            load(file);
            auto x = strike(key, 127, held);
            in.note(key, 0, 1, 0, CLAP_EVENT_NOTE_OFF);
            for (float y : render(1500))
                x.push_back(y);
            float most = 0;
            for (size_t i = 2 * 300; i < x.size(); i += 2)
                most = std::max(most, std::abs(x[i] - 2 * x[i - 2] + x[i - 4]));
            return most;
        };
        const float plainest = corner("Plain.sfz", 60, 20000);
        CHECK(corner("Seam.sfz", 60, 20000) > 20 * plainest);
        for (int held : {3000, 3700, 3820, 3840, 4100, 20000, 20711})
            CHECK(corner("Cross.sfz", 60, held) < 1.2f * plainest);
        // At other octaves the crossfade is there as well, and a loop that is all crossfade still ends without a click.
        for (int key : {48, 72, 84, 91})
        {
            const float plain = corner("Plain.sfz", key, 20000);
            for (const char* file : {"Cross.sfz", "Brief.sfz", "Short.sfz", "Whole.sfz"})
                for (int held : {900, 1717, 20000, 20333})
                    CHECK(corner(file, key, held) < (file[0] == 'B' ? 2.6f : 1.2f) * plain);
            load("Plain.sfz");
            const double loud = power(strike(key, 127, 20000), 0, 10000);
            load("Whole.sfz");
            CHECK(power(strike(key, 127, 20000), 0, 10000) > .7 * loud);
        }
        for (const char* file : {"Brief.sfz", "Short.sfz", "Whole.sfz"})
            CHECK(corner(file, 60, 20000) < (file[0] == 'B' ? 2.6f : 1.2f) * plainest);
        // A velocity curve of the file's own, and a level that falls a decibel a key.
        load("Curve.sfz");
        const double loudest = power(strike(60, 127), 0);
        for (auto point : {std::pair<int, double>{100, 1}, {82, .625}, {64, .25}, {32, .125}})
            CHECK(std::abs(power(strike(60, point.first), 0) / loudest - point.second) < .002);
        CHECK(std::abs(20 * std::log10(power(strike(72, 127), 0) / loudest) + 12) < .1);
        const double middle = power(strike(72, 127), 0);
        load("Under.sfz");
        CHECK(power(strike(60, 127), 0) < 1e-6 && std::abs(power(strike(72, 64), 0) / middle - .75) < .002);
        // Cut off by another group: gone at once, released, or faded over a time of its own. The sharpest corner
        // on the way there is next to nothing.
        float sharpest = 0;
        auto after = [&](const char* file, int wait, int gone = 0)
        {
            load(file);
            auto x = strike(60, 127, 4000);
            if (gone)
            {
                in.note(60, 0, 1, 0, CLAP_EVENT_NOTE_OFF);
                x = render(gone);
            }
            x.erase(x.begin(), x.end() - 8);
            in.note(61, 1, 2);
            for (float y : render(wait))
                x.push_back(y);
            sharpest = 0;
            for (size_t i = 4; i < x.size(); i += 2)
                sharpest = std::max(sharpest, std::abs(x[i] - 2 * x[i - 2] + x[i - 4]));
            return power(render(441), 0);
        };
        for (const char* file : {"Fast.sfz", "Now.sfz"})
            CHECK(after(file, 441) < 1e-5 && sharpest < 1.6f * plainest);
        CHECK(after("Normal.sfz", 8820) > .001 && after("Normal.sfz", 26460) < 1e-5);
        for (const char* file : {"Time.sfz", "Soon.sfz"})
            CHECK(after(file, 4410) > .003 && after(file, 22050) < 1e-5);
        // One that is on its way out already does not take longer for it.
        CHECK(after("Time.sfz", 3000, 441) < 1e-4);
        // Two sides in 16 bits, straight from the recording and between its frames. Then as fast as a host can ask
        // for, where blocks of any size have to hold the same.
        load("Both.sfz");
        for (auto pair : {std::pair<int, double>{60, 1}, {67, 1.498307}})
        {
            const auto x = strike(pair.first, 127, 44100);
            CHECK(std::abs(freq(x, 0) - 440 * pair.second) < 3 && std::abs(freq(x, 1) - 660 * pair.second) < 3);
        }
        for (double up : {60.5, 63., 72., 84.})
        {
            vector<float> first;
            for (int block : {64, 1, 37})
            {
                p->reset(p);
                in.note(60, 1);
                in.expression(CLAP_NOTE_EXPRESSION_TUNING, up);
                const auto x = render(4440, block);
                CHECK(first.empty() || x == first);
                first = x;
            }
        }
        // A fine recording that fills the memory moves to 16 bits. The noise of that is 90 dB below it.
        load("Big.sfz");
        const auto packed = strike(60, 127, 4000);
        double wrong = 0, whole = 0;
        load("Fine.sfz");
        const auto wide = strike(60, 127, 4000);
        for (size_t i = 0; i < wide.size(); i++)
        {
            wrong += (packed[i] - wide[i]) * (packed[i] - wide[i]);
            whole += wide[i] * wide[i];
        }
        printf("Fine recording in 16 bits: noise %.1f dB\n", 10 * std::log10(wrong / whole));
        CHECK(wrong < 1e-9 * whole);
        load("Room.sfz");
        const auto roomy = strike(72, 127, 20000);
        load("Tight.sfz");
        const auto tight = strike(72, 127, 20000);
        wrong = whole = 0;
        for (size_t i = 0; i < roomy.size(); i++)
        {
            wrong += (tight[i] - roomy[i]) * (tight[i] - roomy[i]);
            whole += roomy[i] * roomy[i];
        }
        CHECK(tight != roomy && wrong < 1e-8 * whole);
        load("Huge.sfz", false);
        // Stopping and starting the plug-in needs no second look at the file.
        load("Plain.sfz");
        p->stop_processing(p);
        p->deactivate(p);
        string there = root + "Samples/Plain.sfz", away = there + ".away";
        CHECK(!rename(there.c_str(), away.c_str()));
        CHECK(p->activate(p, 44100, 1, 64) && p->start_processing(p) && strike(60, 127) == plain);
        CHECK(!rename(away.c_str(), there.c_str()));
        load("Round.sfz");
        p->reset(p);
        in.note();
        auto first = render(5000);
        in.note();
        auto second = render(5000);
        CHECK(power(first, 0) > 0 && power(first, 1) == 0 && power(second, 0) == 0 && power(second, 1) > 0);
        // A melody goes through the takes, and a drum between its notes through its own.
        load("Turns.sfz");
        p->reset(p);
        int turn = 0;
        for (int key : {60, 62, 64, 61, 63, 60})
        {
            for (int side : {key, 36})
            {
                in.note(side);
                auto x = render(5000);
                CHECK(power(x, turn % 2) > 0 && power(x, 1 - turn % 2) == 0);
            }
            turn++;
        }
        // A sample that runs out while it is loud fades, forward and in reverse, in blocks of any size.
        load("Crest.sfz");
        for (int paint : {0, 5})
        {
            in.set(1, paint);
            run();
            auto whole = strike(60, 127, 6000);
            float peak = 0, step = 0;
            for (size_t i = 2; i < whole.size(); i++)
            {
                peak = std::max(peak, std::abs(whole[i]));
                if (i > 2000)
                    step = std::max(step, std::abs(whole[i] - whole[i - 2]));
            }
            CHECK(step < .04f * peak && whole[whole.size() - 1] == 0);
            for (int block : {1, 13, 37})
                CHECK(strike(60, 127, 6000, block) == whole);
        }
        in.set(1, 0);
        run();
        if (access((root + "Samples/Compressed.sfz").c_str(), R_OK) == 0)
        {
            load("Compressed.sfz");
            CHECK(std::abs(freq(strike(60, 127), 0) - 440) <= 5);
            load("Longest.sfz");
            puts("FLAC pass");
        }
        load("Float.sfz");
        CHECK(std::abs(freq(strike(60, 127, 4000), 0) - 479) < 14);
        load("High.sfz");
        double reference = power(strike(60, 127), 0, 500);
        double reject = 20 * log10(power(strike(72, 127), 0, 500) / reference);
        double high = 20 * log10(power(strike(84, 127), 0, 500) / reference);
        printf("17 kHz alias rejection 2x %.2f dB, 4x %.2f dB\n", reject, high);
        CHECK(reject < -85 && high < -90);
        load("Edge.sfz");
        for (int k : {0, 12, 60, 78, 92, 127})
        {
            auto out = strike(k, 127, 1200);
            CHECK(strike(k, 127, 1200, 3) == out);
            in.note(k, 0, 1, 0, CLAP_EVENT_NOTE_OFF);
            render(4096);
            CHECK(run() == CLAP_PROCESS_SLEEP);
        }
        load("Layer.sfz");
        vector<vector<float>> shades;
        for (auto pos :
             vector<std::pair<int, int>>{{503, 222}, {412, 198}, {414, 97}, {494, 52}, {582, 67}, {622, 142}})
        {
            tap(pos.first, pos.second);
            auto y = strike(60, 127, 10000);
            CHECK(power(y, 0) > .0005);
            CHECK(std::find(shades.begin(), shades.end(), y) == shades.end());
            shades.push_back(y);
        }
        snap("violet");
        const std::pair<int, int> tags[] = {{503, 252}, {412, 228}, {414, 127}, {494, 82}, {582, 97}, {622, 172}};
        for (int i = 0; i < 6; ++i)
        {
            tap(tags[i].first, tags[i].second);
            double paint = -1;
            CHECK(param->get_value(p, 1, &paint) && int(paint) == i);
        }
        tap(33, 240);
        tap(90, 197);
        snap("painted", false);
        auto sequence = save();
        p->reset(p);
        in.note();
        in.note(67, .1, 2);
        run();
        snap("chord", false);
        in.note(60, 1, 3);
        run();
        snap("next", false);
        CHECK(restore(sequence) && save() == sequence);
        // A chord advances exactly once. A transport start rewinds the paint.
        auto lit = [&](int i) { return frame[225 * 782 + 34 + 40 * i] == 0xffffffff; };
        CHECK(!lit(0) && lit(1) && !lit(2));
        clap_event_transport_t transport{};
        transport.flags = CLAP_TRANSPORT_IS_PLAYING;
        process.transport = &transport;
        in.note(61, 1, 4);
        run();
        snap("restart");
        CHECK(lit(0) && !lit(1));
        // The same start while the plug-in slept through the stop: only the song position tells.
        transport.flags |= CLAP_TRANSPORT_HAS_BEATS_TIMELINE;
        transport.song_pos_beats = 8 * CLAP_BEATTIME_FACTOR;
        render(2048);
        in.note(62, 1, 5);
        render(4096);
        snap("later");
        CHECK(!lit(0));
        transport.song_pos_beats = 0;
        in.note(61, 1, 6);
        run();
        snap("restart");
        CHECK(lit(0) && !lit(1));
        process.transport = nullptr;
        // Fingers never land together. A chord spread over 20 ms takes one step, a roll on one key a step each.
        p->reset(p);
        for (int i = 0; i < 4; i++)
        {
            in.note(60 + 3 * i, 1, 10 + i);
            render(290);
        }
        snap("spread");
        CHECK(lit(0) && !lit(1));
        for (int i = 0; i < 2; i++)
        {
            in.note(60, 1, 20 + i);
            render(290);
        }
        snap("roll");
        CHECK(lit(2));
        // Going back to the first step takes the light off the last one, with nothing playing.
        redraws = 0;
        p->reset(p);
        CHECK(redraws == 1);
        snap("rest", false);
        CHECK(!lit(2));
        auto repeat = [&](int block)
        {
            p->reset(p);
            vector<float> x;
            for (int i = 0; i < 32; i++)
            {
                in.note(54 + i % 18, .55, i);
                auto y = render(257, block);
                x.insert(x.end(), y.begin(), y.end());
            }
            return x;
        };
        CHECK(repeat(64) == repeat(1));
        CHECK(restore(init));
        for (int scene = 0; scene < 6; scene++)
        {
            in.set(1, scene);
            in.set(2, 100);
            in.set(5, 150);
            run();
            for (int k : {0, 47, 60, 100, 127})
                strike(k, 127, 2048);
        }
        CHECK(restore(saved));
        // Zero depth must bypass all six pigments, even on a loop with no release tail.
        for (int i = 0; i < 6; i++)
        {
            in.set(1, i);
            in.set(2, 0);
            run();
            CHECK(strike(60, 127) == l);
        }
        CHECK(restore(saved));
        std::atomic<bool> done{false};
        std::thread audio(
            [&]()
            {
                for (int j = 0; j < 1000 || !done; j++)
                {
                    if (j % 9 == 0)
                        in.note(50 + j % 20, .7, j);
                    run(1 + j % 64);
                }
            });
        for (int j = 0; j < 48; j++)
        {
            load(j % 2 ? "Layer.sfz" : "Acrylic.sf2");
            CHECK(!save().empty());
        }
        done = true;
        audio.join();
        double v;
        CHECK(param->get_value(p, 6, &v) && v == -10);
        printf("PASS banks, loops, pitch, velocity, state, malformed input, expression, colors, splits, steals and "
               "concurrent swaps\n");
    }
    p->stop_processing(p);
    screen->on_close(p);
    p->deactivate(p);
    p->destroy(p);
    e->deinit();
    dlclose(lib);
}
