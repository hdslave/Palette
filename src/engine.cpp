// See docs/LICENSE.txt
#include "engine.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#if defined(__ARM_NEON) && !defined(PALETTE_SCALAR)
#include <arm_neon.h>
#endif
namespace palette
{
extern const float kernels[bands][phases][taps];
namespace
{
constexpr int64_t one = int64_t(1) << 32;
enum Stage
{
    Rise,
    Hold,
    Decay,
    SustainLevel,
    ReleaseLevel
};
// 80 dB down. A voice at this level is over.
constexpr float quiet = .0001f;
// How often a voice's envelopes and LFOs are read. The filter runs in a straight line in between.
constexpr int tick = 32;
inline float dot(const float* x, const float* k)
{
#if defined(__arm__) && defined(__ARM_NEON) && !defined(PALETTE_SCALAR) && !defined(PALETTE_REFERENCE)
    // The sums of the version below, in its order. GCC works out an address for every load there and
    // sends the result through a core register.
    float y;
    const float *from = x, *by = k;
    asm("vld1.32 {d16-d19}, [%[x]]!\n\t"
        "vld1.32 {d20-d23}, [%[k]]!\n\t"
        "vmul.f32 q8, q8, q10\n\t"
        "vmul.f32 q9, q9, q11\n\t"
        "vld1.32 {d20-d23}, [%[x]]!\n\t"
        "vld1.32 {d24-d27}, [%[k]]!\n\t"
        "vmla.f32 q8, q10, q12\n\t"
        "vmla.f32 q9, q11, q13\n\t"
        "vld1.32 {d20-d23}, [%[x]]\n\t"
        "vld1.32 {d24-d27}, [%[k]]\n\t"
        "vmla.f32 q8, q10, q12\n\t"
        "vmla.f32 q9, q11, q13\n\t"
        "vadd.f32 q8, q8, q9\n\t"
        "vadd.f32 d16, d16, d17\n\t"
        "vpadd.f32 d14, d16, d16\n\t"
        "vmov.f32 %[y], s28"
        : [y] "=t"(y), [x] "+&r"(from), [k] "+&r"(by)
        : "m"(*(const float(*)[taps])x), "m"(*(const float(*)[taps])k)
        : "d14", "q8", "q9", "q10", "q11", "q12", "q13");
    return y;
#elif defined(__ARM_NEON) && !defined(PALETTE_SCALAR)
    float32x4_t a = vmulq_f32(vld1q_f32(x), vld1q_f32(k));
    float32x4_t b = vmulq_f32(vld1q_f32(x + 4), vld1q_f32(k + 4));
    for (int i = 8; i < taps; i += 8)
    {
        a = vmlaq_f32(a, vld1q_f32(x + i), vld1q_f32(k + i));
        b = vmlaq_f32(b, vld1q_f32(x + i + 4), vld1q_f32(k + i + 4));
    }
    a = vaddq_f32(a, b);
    auto pair = vadd_f32(vget_low_f32(a), vget_high_f32(a));
    return vget_lane_f32(vpadd_f32(pair, pair), 0);
#else
    float a[8] = {};
    for (int i = 0; i < taps; i++)
        a[i % 8] += x[i] * k[i];
    for (int j = 4; j; j /= 2)
        for (int i = 0; i < j; i++)
            a[i] += a[i + j];
    return a[0];
#endif
}
// Where a phase falls in a level of the sample. A 64-bit shift by a variable takes twice as long here.
struct Spot
{
    int frame;
    uint32_t between;
};
inline Spot spot(int64_t phase, int level)
{
    const uint32_t high = uint32_t(uint64_t(phase) >> 32), low = uint32_t(phase);
    return {int(high >> level), low >> level | high << 1 << (31 - level)};
}
using Voice = Engine::Voice;
// Fast contiguous reads except for a small strip either side of a seam. Keep
// the attack before the first wrap and read the tail on a sustain-loop exit.
float edge(const Voice& v, const float* x, const float* k, int from)
{
    float temp[taps];
    int n = v.loopEnd - v.loopStart;
    for (int j = 0; j < taps; j++)
    {
        int i = from + j;
        if (v.looping && i >= v.loopEnd)
            i = v.loopStart + (i - v.loopEnd) % n;
        else if (v.wrapped && i < v.loopStart)
            i = v.loopEnd - 1 - (v.loopStart - 1 - i) % n;
        temp[j] = (i < 0 || i >= v.end) ? 0 : x[i];
    }
    return dot(temp, k);
}
inline float saturated(float x)
{
    return x / (1 + .64f * std::abs(x));
}
float db(float d)
{
    return std::exp2(.16609640474f * d);
}
// 2 to the x for what moves while a note sounds, to a float's precision and without a call. x is within +-60.
float power2(float x)
{
    const int32_t whole = int32_t(x + 64.5f) - 64;
    const float f = x - whole;
    const float y =
        1 + f * (.69314718f + f * (.24022651f + f * (.055504109f + f * (.0096181291f + f * (.0013333558f + f * .00015403530f)))));
    const int32_t bits = (whole + 127) << 23;
    float scale;
    memcpy(&scale, &bits, sizeof(scale));
    return y * scale;
}
float triangle(float turns)
{
    float x = turns - int32_t(turns);
    return x < .25f ? 4 * x : x < .75f ? 2 - 4 * x : 4 * x - 4;
}
template <class E> bool matches(const Voice& v, const E& e)
{
    return e.port_index <= 0 && (e.key < 0 || e.key == v.key) && (e.channel < 0 || e.channel == v.ch) &&
           (e.note_id < 0 || e.note_id == v.id);
}
bool next(Voice& v)
{
    switch (v.stage)
    {
    case Rise:
        v.stage = Hold;
        v.remain = v.hold;
        v.env = 1;
        if (v.hold)
            break;
        [[fallthrough]];
    case Hold:
        v.stage = Decay;
        v.remain = v.decay;
        if (v.decay)
            break;
        [[fallthrough]];
    case Decay:
        v.stage = SustainLevel;
        v.env = v.own.sustain;
        v.remain = INT32_MAX;
        return v.env >= quiet;
    case SustainLevel:
        v.remain = INT32_MAX;
        break;
    default:
        return false;
    }
    return true;
}
} // namespace
void Engine::reset()
{
    active = 0;
    serial = 0;
    playing = false;
    position = 0;
    tailL = tailR = 0;
    level = levelTarget = db(param[Volume]);
    levelSettle = 0;
    glide = float(1 - std::exp(-1 / (.003 * rate)));
    tailMul = float(std::exp(-1 / (.0015 * rate)));
    std::fill_n(bend, 16, 0);
    std::fill_n(pressure, 16, 0);
    std::fill_n(wheel, 16, 0);
    std::fill_n(pedal, 16, false);
    rewind();
    adopt(bank);
}
// Back to the first step, the first round robin and the same draw of random layers.
void Engine::rewind()
{
    cursor = 0;
    dice = 0x9e3779b9u;
    if (bank)
        std::fill_n(turns, bank->sets, Turn{});
    since = INT32_MAX;
}
void Engine::silence()
{
    while (active)
        stop(active - 1);
}
void Engine::adopt(const Bank* next)
{
    silence();
    bank = next;
    chosen.fill(-1);
    if (!bank)
        return;
    for (size_t i = 0; i < bank->switches.size(); i++)
        chosen[i] = bank->switches[i].first;
    std::fill_n(turns, bank->sets, Turn{});
}
void Engine::transport(const clap_event_transport_t* t)
{
    if (!t)
        return;
    bool moving = t->flags & CLAP_TRANSPORT_IS_PLAYING;
    // A host need not call a sleeping plug-in when the song stops. A song that is suddenly
    // earlier was started again, or it went round a loop.
    bool timed = t->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE;
    if (moving && (!playing || (timed && t->song_pos_beats < position - CLAP_BEATTIME_FACTOR / 16)))
        rewind();
    if (moving && timed)
        position = t->song_pos_beats;
    playing = moving;
}
void Engine::control(int i, float x)
{
    if (i == Seq && param[i] != x)
    {
        cursor = 0;
        since = INT32_MAX;
    }
    param[i] = x;
    if (i == Volume)
    {
        levelTarget = db(x);
        levelSettle = level == levelTarget ? 0 : settling();
        if (!awake())
        {
            level = levelTarget;
            levelSettle = 0;
        }
    }
    if (i == Tone || i == Pressure)
        for (int j = 0; j < active; j++)
            expression(voice[j]);
}
// A note always keeps full-rate position, even while bending between octaves.
// The speed without what the envelopes and LFOs add.
void Engine::bent(Voice& v, float semis)
{
    v.speed = (v.sample->rate / rate) * std::exp2((double(v.pitch) + 100 * semis) / 1200.);
    tune(v);
}
void Engine::tune(Voice& v)
{
    const auto& r = *v.region;
    double speed = v.warp == 0 ? v.speed : v.speed * power2(v.warp * (1.f / 1200));
    speed = std::clamp(speed, 1. / 65536, 4096.);
    v.step = int64_t(speed * one + .5);
    int m = 0;
    while (speed > 2 && m + 1 < int(v.sample->levels.size()) && (r.end - r.offset) >> (m + 1) &&
           (r.loop < Sustain || (r.loopEnd - r.loopStart) >> (m + 1) >= taps))
    {
        m++;
        speed *= .5;
    }
    v.level = m;
    const double over = 16 * (speed - 1);
    v.band = std::clamp(int(over) + (over > int(over)), 0, bands - 1);
    v.direct = speed == 1 && !(v.phase & ((one << m) - 1));
    v.end = (r.end + (1 << m) - 1) >> m;
    v.loopStart = r.loopStart >> m;
    v.loopEnd = (r.loopEnd + (1 << m) - 1) >> m;
}
void Engine::loudness(Voice& v)
{
    v.force = v.vol * (1 + .6f * (v.press * param[Pressure] * .01f)) * v.swell;
    // A glide of 3 ms never quite arrives. After fifteen of them the rest is taken in one inaudible step.
    v.settle = v.cut == v.cutTarget && v.runGain == v.force ? 0 : settling();
}
// Where an envelope stands, `at` samples into the note.
float Engine::contour(const Voice& v, int i, float at) const
{
    enum
    {
        Wait,
        Up,
        Stay,
        Down,
        Rest,
        Leave
    };
    const float* s = v.shape[i];
    if (v.releasedAt >= 0)
        return std::max(0.f, v.from[i] - (at - v.releasedAt) / s[Leave]);
    at -= s[Wait];
    if (at <= 0)
        return 0;
    if (at < s[Up])
    {
        float x = at / s[Up];
        // A SoundFont's modulation rises fast and then flattens out.
        return v.region->decibels ? std::max(0.f, 1 + .4166667f * std::log10(x)) : x;
    }
    at -= s[Up] + s[Stay];
    return at <= 0 ? 1.f : std::max(s[Rest], 1 - at / s[Down]);
}
void Engine::modulate(Voice& v, bool first)
{
    const auto& r = v.own;
    const auto type = v.region->filter;
    const float at = float(first ? 0 : v.age + tick);
    float pitch = 0, cents = v.fc, volume = 0;
    for (int i = 0; i < 2; i++)
        if (r.env[i].used())
        {
            float x = contour(v, i, at);
            pitch += x * r.env[i].toPitch;
            cents += x * r.env[i].toFilter;
        }
    for (const auto& lfo : r.lfo)
        if (lfo.used())
        {
            float seconds = float(at / rate) - lfo.delay;
            if (seconds <= 0)
                continue;
            float x = triangle(seconds * lfo.rate);
            if (seconds < lfo.fade)
                x *= seconds / lfo.fade;
            pitch += x * lfo.toPitch;
            cents += x * lfo.toFilter;
            volume += x * lfo.toVolume;
        }
    if (wheel[v.ch] > 0)
    {
        const auto& vibrato = r.lfo[1];
        float seconds = float(at / rate) - vibrato.delay;
        if (seconds > 0)
            pitch += 50 * wheel[v.ch] * triangle(seconds * (v.region->decibels ? vibrato.rate : 5.5f));
    }
    pitch = std::clamp(pitch, -24000.f, 24000.f);
    if (pitch != v.warp)
    {
        v.warp = pitch;
        tune(v);
    }
    if (volume != 0 || v.swell != 1)
    {
        v.swell = power2(.16609640474f * std::clamp(volume, -120.f, 60.f));
        loudness(v);
    }
    if (!v.filter)
        return;
    // Half the angle keeps a low cutoff exact: 1 - cos w is 2 sin2(w / 2).
    float hz = std::min(8.176f * power2(std::clamp(cents, 0.f, 15000.f) * (1.f / 1200)), float(.45 * rate));
    float t = float(3.14159265358979 / rate) * hz, q = t * t;
    float s = t * (1 - q * (1.f / 6 - q * (1.f / 120 - q * (1.f / 5040 - q * (1.f / 362880)))));
    float c = 1 - q * (.5f - q * (1.f / 24 - q * (1.f / 720 - q * (1.f / 40320 - q * (1.f / 3628800)))));
    float b0, a1, a2 = 0;
    if (type >= LowPass1)
    {
        float k = 1 / (c + s);
        b0 = (type == LowPass1 ? s : c) * k;
        a1 = (s - c) * k;
    }
    else
    {
        // No peak at 0 dB: the flattest curve.
        float alpha = s * c * r.filterWidth, k = 1 / (1 + alpha);
        b0 = (type == LowPass ? s * s : type == HighPass ? c * c : alpha) * k;
        a1 = 2 * (2 * s * s - 1) * k;
        a2 = (1 - alpha) * k;
    }
    b0 *= r.filterGain;
    if (first)
    {
        v.b0 = b0;
        v.a1 = a1;
        v.a2 = a2;
        v.b0Step = v.a1Step = v.a2Step = 0;
        return;
    }
    v.b0Step = (b0 - v.b0) * (1.f / tick);
    v.a1Step = (a1 - v.a1) * (1.f / tick);
    v.a2Step = (a2 - v.a2) * (1.f / tick);
}
void Engine::expression(Voice& v)
{
    float f = v.press * param[Pressure] * .01f;
    float d = std::clamp(v.shade + param[Tone] * .01f + .55f * f, 0.f, 1.f);
    v.cutTarget = d == 1 ? 1 : 1 - std::exp(-float(6.2831853 / rate) * 180 * std::exp2(6.8f * d));
    float pan = std::clamp(v.pan + v.exprPan, -1.f, 1.f);
    bool stereo = !v.sample->levels[0].right.empty();
    v.left = v.amp * std::sqrt(stereo ? std::min(1.f, 1 - pan) : .5f - .5f * pan);
    v.right = v.amp * std::sqrt(stereo ? std::min(1.f, 1 + pan) : .5f + .5f * pan);
    loudness(v);
}
void Engine::stop(int i)
{
    tailL += voice[i].lastL;
    tailR += voice[i].lastR;
    if (--active > i)
        voice[i] = voice[active];
}
// The key goes up, or the pedal under a key that already did.
void Engine::release(int i)
{
    auto& v = voice[i];
    v.held = false;
    if (v.region->loop == Once || v.stage == ReleaseLevel)
        return;
    if (v.delay || v.env == 0)
    {
        stop(i);
        return;
    }
    v.stage = ReleaseLevel;
    v.remain = INT32_MAX;
    if (v.moving)
    {
        for (int k = 0; k < 2; k++)
            v.from[k] = v.own.env[k].used() ? contour(v, k, float(v.age)) : 0;
        v.releasedAt = v.age;
    }
    if (v.region->loop == Sustain)
        v.looping = false;
}
void Engine::midi(const clap_event_midi_t& e)
{
    if (e.port_index)
        return;
    const int16_t ch = e.data[0] & 15, a = e.data[1] & 127, b = e.data[2] & 127;
    auto note = [&](int type, int key)
    {
        clap_event_note_t n{{sizeof(n), 0, CLAP_CORE_EVENT_SPACE_ID, uint16_t(type), 0}, -1, 0, ch, int16_t(key), b / 127.};
        event(&n.header);
    };
    auto expression = [&](int what, int key, double value)
    {
        clap_event_note_expression_t x{
            {sizeof(x), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_EXPRESSION, 0}, what, -1, 0, ch, int16_t(key), value};
        event(&x.header);
    };
    auto lift = [&](bool all)
    {
        pedal[ch] = false;
        for (int j = active - 1; j >= 0; j--)
            if (voice[j].ch == ch && (all || voice[j].held))
                release(j);
    };
    switch (e.data[0] >> 4)
    {
    case 8:
        note(CLAP_EVENT_NOTE_OFF, a);
        break;
    case 9:
        note(b ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF, a);
        break;
    case 10:
        expression(CLAP_NOTE_EXPRESSION_PRESSURE, a, b / 127.);
        break;
    case 13:
        expression(CLAP_NOTE_EXPRESSION_PRESSURE, -1, a / 127.);
        break;
    case 14:
        expression(CLAP_NOTE_EXPRESSION_TUNING, -1, (a + 128 * b - 8192) / 4096.);
        break;
    case 11:
        if (a == 1)
        {
            wheel[ch] = b / 127.f;
            for (int j = 0; j < active; j++)
                voice[j].moving |= b && voice[j].ch == ch;
        }
        else if (a == 64 && b >= 64)
            pedal[ch] = true;
        else if (a == 64)
            lift(false);
        else if (a == 120)
            note(CLAP_EVENT_NOTE_CHOKE, -1);
        else if (a == 121)
        {
            wheel[ch] = 0;
            lift(false);
            expression(CLAP_NOTE_EXPRESSION_PRESSURE, -1, 0);
            expression(CLAP_NOTE_EXPRESSION_TUNING, -1, 0);
        }
        else if (a == 123)
            lift(true);
        break;
    }
}
namespace
{
// The SoundFont's concave curve: 0 at the bottom, 1 at the top, and all of its rise near the top.
const struct Concave
{
    float at[128];
    Concave()
    {
        for (int i = 0; i < 127; i++)
            at[i] = std::min(1.f, -.41666667f * std::log10((127 - i) / 127.f));
        at[127] = 1;
    }
} concave;
// Where a velocity or a key stands on the curve that a modulator names: 0 to 1, or -1 to 1.
float along(unsigned source, int velocity, int key)
{
    if (!(source & 255))
        return 1;
    const int value = (source & 255) == 2 ? velocity : key;
    const int x = source & 256 ? 127 - value : value;
    const bool both = source & 512;
    if (source >> 10 == 0)
        return both ? x * (1.f / 64) - 1 : x * (1.f / 128);
    if (source >> 10 == 3)
        return x >= 64 ? 1.f : both ? -1.f : 0.f;
    const int span = both ? std::abs(2 * x - 127) : x;
    const float y = source >> 10 == 1 ? concave.at[span] : 1 - concave.at[127 - span];
    return both && x < 64 ? -y : y;
}
} // namespace
// Lets the velocity and the key move the settings that the file says they move. Returns how many
// frames later the sample starts.
int Engine::follow(Voice& v, int velocity)
{
    float sum[61] = {};
    for (const auto& m : v.region->modulators)
    {
        float x = m.amount * along(m.source, velocity, v.played) * along(m.scale, velocity, v.played);
        sum[m.target] += m.absolute ? std::abs(x) : x;
    }
    auto& o = v.own;
    auto stretch = [&](float& seconds, int id)
    {
        if (sum[id] != 0)
            seconds = std::clamp(seconds * power2(std::clamp(sum[id], -24000.f, 24000.f) * (1.f / 1200)), 0.f, 100.f);
    };
    auto shift = [&](float& x, int id, float scale, float most)
    {
        if (sum[id] != 0)
            x = std::clamp(x + sum[id] * scale, -most, most);
    };
    shift(o.tune, 51, 100, 24000);
    shift(o.tune, 52, 1, 24000);
    shift(o.pan, 17, .002f, 1);
    if (sum[48] != 0)
        o.gain = std::min(1.f, o.gain * power2(-.016609640474f * std::clamp(sum[48], -1440.f, 1440.f)));
    stretch(o.delay, 33);
    stretch(o.attack, 34);
    stretch(o.hold, 35);
    stretch(o.decay, 36);
    if (sum[37] != 0)
        o.sustain = std::min(1.f, o.sustain * power2(-.016609640474f * std::clamp(sum[37], -1440.f, 1440.f)));
    stretch(o.release, 38);
    shift(o.holdTrack, 39, 1, 1200);
    shift(o.decayTrack, 40, 1, 1200);
    if (sum[8] != 0)
        o.cutoff = std::clamp(o.cutoff + sum[8], 1500.f, 13500.f);
    if (sum[9] != 0)
    {
        o.resonance = std::clamp(o.resonance + .1f * sum[9], 0.f, 96.f);
        o.filterGain = db(-.5f * o.resonance);
        o.filterWidth = 1.4142136f * db(-o.resonance);
    }
    auto& env = o.env[0];
    shift(env.toPitch, 7, 1, 12000);
    shift(env.toFilter, 11, 1, 12000);
    stretch(env.delay, 25);
    stretch(env.attack, 26);
    stretch(env.hold, 27);
    stretch(env.decay, 28);
    if (sum[29] != 0)
        env.sustain = std::clamp(env.sustain - .001f * sum[29], 0.f, 1.f);
    stretch(env.release, 30);
    shift(env.holdTrack, 31, 1, 1200);
    shift(env.decayTrack, 32, 1, 1200);
    for (int i = 0; i < 2; i++)
    {
        auto& lfo = o.lfo[i];
        shift(lfo.toPitch, 5 + i, 1, 12000);
        stretch(lfo.delay, 21 + 2 * i);
        stretch(lfo.rate, 22 + 2 * i);
    }
    shift(o.lfo[0].toFilter, 10, 1, 12000);
    shift(o.lfo[0].toVolume, 13, .1f, 96);
    return int(std::clamp(sum[0] + 32768 * sum[4], -1.e9f, 1.e9f));
}
void Engine::note(const clap_event_note_t& e)
{
    if (!bank || e.key < 0 || e.key >= 128 || e.channel < 0 || e.channel >= 16 || e.port_index != 0 ||
        !std::isfinite(e.velocity))
        return;
    int key = e.key + int(param[Transpose]);
    if (key < 0 || key > 127)
        return;
    int vel = std::clamp(int(std::clamp(e.velocity, 0., 1.) * 127 + .5), 1, 127);
    bool switched = false;
    for (size_t i = 0; i < bank->switches.size(); i++)
    {
        const auto& set = bank->switches[i];
        if (key >= set.lo && key <= set.hi && set.used[key])
        {
            chosen[i] = key;
            switched = true;
        }
    }
    if (switched && bank->keys[key].empty())
        return;
    // The same key again is always a new stroke, however fast the roll.
    if (since >= int(.03 * rate) || struck[key])
    {
        since = 0;
        struck.fill(false);
        int len = std::max(1, int(param[Length]));
        if (cursor >= len)
            cursor = 0;
        if (param[Seq])
            stroke = (pattern >> (3 * cursor++)) & 7;
    }
    struck[key] = true;
    if (!param[Seq])
        stroke = int(param[Brush]);
    dice = dice * 1664525u + 1013904223u;
    const float draw = float(dice >> 8) * (1.f / 16777216);
    const uint32_t strike = ++serial;
    float amount = param[Depth] * .01f;
    int layers = 0;
    for (auto ri : bank->keys[key])
    {
        const Region& r = bank->regions[ri];
        if (vel < r.lv || vel > r.hv || draw < r.randLo || (draw >= r.randHi && r.randHi < 1) ||
            (r.switches >= 0 && chosen[r.switches] != r.switchKey))
            continue;
        if (r.round > 1)
        {
            auto& turn = turns[r.set];
            if (turn.strike != strike)
                turn = {strike, turn.count + 1};
            if ((turn.count - 1) % unsigned(r.round) != unsigned(r.position - 1))
                continue;
        }
        float fade = 1;
        if (r.fadeInHi > r.fadeInLo)
            fade *= std::clamp(float(vel - r.fadeInLo) / (r.fadeInHi - r.fadeInLo), 0.f, 1.f);
        if (r.fadeOutHi > r.fadeOutLo)
            fade *= std::clamp(float(r.fadeOutHi - vel) / (r.fadeOutHi - r.fadeOutLo), 0.f, 1.f);
        if (!fade)
            continue;
        if (r.group)
            for (int j = active - 1; j >= 0; j--)
                if (voice[j].region->offBy == r.group && voice[j].serial != strike)
                    stop(j);
        if (active == polyphony)
        {
            int victim = 0;
            for (int j = 1; j < active; j++)
            {
                const auto& a = voice[j];
                const auto& b = voice[victim];
                bool ra = a.stage == ReleaseLevel, rb = b.stage == ReleaseLevel;
                if (ra != rb ? ra : (ra ? a.env < b.env : strike - a.serial > strike - b.serial))
                    victim = j;
            }
            stop(victim);
        }
        auto& v = voice[active++];
        v = {};
        v.serial = strike;
        v.key = e.key;
        v.id = e.note_id;
        v.ch = e.channel;
        v.region = &r;
        v.sample = &bank->samples[r.sample];
        v.played = r.fixed >= 0 ? r.fixed : key;
        const int hit = r.velocity >= 0 ? std::clamp(r.velocity, 0, 127) : vel;
        v.own = r;
        const int later = r.modulators.empty() ? 0 : follow(v, hit);
        const Tones& own = v.own;
        v.pitch = (v.played - r.root) * r.keytrack + own.tune;
        v.looping = r.loop >= Sustain;
        float a = own.attack + param[Attack] * .001f, offset = param[Start] * .001f;
        float u = hit / 127.f;
        v.amp = own.gain * std::sqrt(fade) *
                (1 - std::abs(r.veltrack) + std::abs(r.veltrack) * (r.veltrack >= 0 ? u * u : (1 - u) * (1 - u)));
        v.shade = -(1 - u) * .01f * param[Velocity];
        v.pan = own.pan;
        v.life = INT32_MAX;
        switch (stroke)
        {
        case Red:
            v.drive = amount * 2.7f;
            break;
        case Gold:
            if (amount > 0)
                v.life = int(rate * (.045 + 1.3 * (1 - amount) * (1 - amount)));
            break;
        case Green:
            a += .38f * amount;
            break;
        case Blue:
            v.shade -= .62f * amount;
            offset += .012f * amount;
            break;
        case Violet:
            if (amount > 0)
            {
                v.reverse = true;
                v.looping = false;
            }
            break;
        }
        int shift = int(v.sample->rate * offset);
        if (!v.reverse)
            shift = std::max(shift + later, -r.offset);
        shift = std::min(shift, (v.looping ? r.loopEnd : r.end) - r.offset - 1);
        v.phase = one * (v.reverse ? r.end - 1 - shift : r.offset + shift);
        if (shift || v.reverse)
            a = std::max(a, .001f);
        bent(v, bend[v.ch]);
        v.vol = v.swell = 1;
        v.press = pressure[v.ch];
        expression(v);
        v.runGain = v.force;
        v.cut = v.cutTarget;
        v.settle = 0;
        auto frames = [&](float s, float track = 0.f)
        {
            if (track != 0)
                s *= std::exp2((60 - v.played) * track / 1200.f);
            return int(std::clamp(double(s), 0., 100.) * rate + .5);
        };
        v.delay = frames(own.delay);
        v.hold = frames(own.hold, own.holdTrack);
        v.decay = frames(own.decay, own.decayTrack);
        v.remain = std::max(1, frames(a));
        v.attackInc = 1.f / v.remain;
        v.floor = own.sustain;
        if (r.decibels && v.decay)
        {
            v.decayMul = std::exp(-11.512925f / v.decay);
            v.decay = int(v.decay * std::clamp(-.2f * std::log10(std::max(own.sustain, 1.e-5f)), 0.f, 1.f));
            v.floor = 0;
        }
        else
            v.decayMul = v.decay ? std::exp(-6.907755f / v.decay) : 0;
        // Any shorter and the end of a note is a click.
        float release = std::max(.008f, own.release * param[Release] * .01f);
        v.releaseMul = std::exp((r.decibels ? -11.512925f : -9.21034f) / std::max(1, frames(release)));
        v.releasedAt = -1;
        for (int i = 0; i < 2; i++)
            if (own.env[i].used())
            {
                const auto& e = own.env[i];
                const float shape[] = {float(frames(e.delay)),
                                       float(frames(e.attack)),
                                       float(frames(e.hold, e.holdTrack)),
                                       float(std::max(1, frames(e.decay, e.decayTrack))),
                                       e.sustain,
                                       float(std::max(1, frames(e.release)))};
                std::copy_n(shape, 6, v.shape[i]);
                v.moving = true;
            }
        for (const auto& lfo : own.lfo)
            v.moving |= lfo.used();
        v.moving |= wheel[v.ch] > 0;
        v.filter = r.filter != Open;
        // A cutoff that this note has moved out of hearing costs nothing.
        if (!r.modulators.empty() && own.cutoff >= 13500 && own.resonance <= 0 && own.env[0].toFilter >= 0 &&
            own.lfo[0].toFilter == 0)
            v.filter = false;
        if (v.filter)
        {
            static constexpr float mid[] = {0, 2, -2, 0, 1, -1}, last[] = {0, 1, 1, -1, 0, 0};
            v.mid = mid[r.filter];
            v.last = last[r.filter];
            v.fc = own.cutoff + u * r.filterVelocity + (v.played - r.filterCenter) * r.filterKey;
        }
        if (v.filter || v.moving)
            modulate(v, true);
        if (++layers >= polyphony)
            break;
    }
}
void Engine::event(const clap_event_header_t* h)
{
    if (h->space_id != CLAP_CORE_EVENT_SPACE_ID)
        return;
    if (h->type == CLAP_EVENT_TRANSPORT && h->size >= sizeof(clap_event_transport_t))
        transport((const clap_event_transport_t*)h);
    if (h->type <= CLAP_EVENT_NOTE_CHOKE && h->size >= sizeof(clap_event_note_t))
    {
        auto& e = *(const clap_event_note_t*)h;
        if (h->type == CLAP_EVENT_NOTE_ON)
        {
            note(e);
            return;
        }
        bool choke = h->type == CLAP_EVENT_NOTE_CHOKE;
        const bool everything = e.note_id < 0 && e.key < 0 && e.channel < 0;
        if (everything)
        {
            rewind();
            if (choke)
            {
                silence();
                return;
            }
        }
        for (int j = active - 1; j >= 0; j--)
        {
            auto& v = voice[j];
            if (!matches(v, e))
                continue;
            if (choke)
            {
                stop(j);
                continue;
            }
            // A pedal holds what the hands let go. The host's own stop is no hand.
            if (pedal[v.ch] && !everything)
                v.held = true;
            else
                release(j);
        }
    }
    if (h->type == CLAP_EVENT_MIDI && h->size >= sizeof(clap_event_midi_t))
        midi(*(const clap_event_midi_t*)h);
    if (h->type == CLAP_EVENT_NOTE_EXPRESSION && h->size >= sizeof(clap_event_note_expression_t))
    {
        const auto& e = *(const clap_event_note_expression_t*)h;
        if (!std::isfinite(e.value) || e.port_index > 0)
            return;
        float x = float(std::clamp(e.value, -120., 120.));
        if (e.key < 0 && e.note_id < 0)
            for (int ch = 0; ch < 16; ch++)
                if (e.channel < 0 || e.channel == ch)
                {
                    if (e.expression_id == CLAP_NOTE_EXPRESSION_TUNING)
                        bend[ch] = x;
                    if (e.expression_id == CLAP_NOTE_EXPRESSION_PRESSURE)
                        pressure[ch] = std::clamp(x, 0.f, 1.f);
                }
        for (int j = 0; j < active; j++)
        {
            auto& v = voice[j];
            if (!matches(v, e))
                continue;
            switch (e.expression_id)
            {
            case CLAP_NOTE_EXPRESSION_TUNING:
                bent(v, x);
                continue;
            case CLAP_NOTE_EXPRESSION_PRESSURE:
                v.press = std::clamp(x, 0.f, 1.f);
                break;
            case CLAP_NOTE_EXPRESSION_VOLUME:
                v.vol = std::clamp(x, 0.f, 4.f);
                break;
            case CLAP_NOTE_EXPRESSION_PAN:
                v.exprPan = x * 2 - 1;
                break;
            default:
                continue;
            }
            expression(v);
        }
    }
}
namespace
{
#ifndef PALETTE_REFERENCE
constexpr int longest = 64;
// Frames of a note that holds still, away from the loop's seam: four frames at once where a frame of the
// sample is a frame of the output, contiguous windows otherwise.
template <bool Stereo, bool Direct>
[[gnu::noinline]] void hold(Voice& v, const Level& level, float* left, float* right, int n)
{
    const float al = v.env * v.runGain * v.left, ar = v.env * v.runGain * v.right;
    const float *l = level.left.data(), *r = level.right.data();
    float a = 0, b = 0;
    if constexpr (Direct)
    {
        const int first = int(v.phase >> (32 + v.level));
        for (int i = 0; i < n; i++)
        {
            a = l[first + i];
            b = Stereo ? r[first + i] : a;
            left[i] += al * a;
            right[i] += ar * b;
        }
    }
    else
    {
        const auto table = kernels[v.band];
        const int shift = v.level;
        const int64_t step = v.step;
        int64_t phase = v.phase;
        for (int i = 0; i < n; i++, phase += step)
        {
            const Spot at = spot(phase, shift);
            const auto k = table[at.between >> 22];
            a = dot(l + at.frame - 11, k);
            b = Stereo ? dot(r + at.frame - 11, k) : a;
            left[i] += al * a;
            right[i] += ar * b;
        }
    }
    v.lastL = al * a;
    v.lastR = ar * b;
    v.lpL = a;
    if constexpr (Stereo)
        v.lpR = b;
}
// Frames that stay in one stage and clear of the loop's seam and the sample's end, with each step in a
// loop of its own: the arithmetic of the general path below, in the same order. It leaves the voice as
// it was and says no when the voice would fall silent on the way.
template <bool Stereo, bool Direct>
[[gnu::noinline]] bool stretch(Voice& v, const Level& level, float* left, float* right, int n, float glide)
{
    float gain[longest], cuts[longest], a[longest], b[longest];
    float env = v.env;
    if (v.stage == Rise)
        for (int i = 0; i < n; i++)
            gain[i] = env += v.attackInc;
    else if (v.stage == Decay)
    {
        const float floor = v.floor, mul = v.decayMul;
        for (int i = 0; i < n; i++)
            gain[i] = env = floor + (env - floor) * mul;
    }
    else if (v.stage == ReleaseLevel)
        for (int i = 0; i < n; i++)
            gain[i] = env *= v.releaseMul;
    else
        std::fill_n(gain, n, env);
    // Both of these only ever fall.
    if (env < quiet && (v.stage == ReleaseLevel || (v.stage == Decay && v.own.sustain < quiet)))
        return false;
    v.env = env;
    const float *l = level.left.data(), *r = level.right.data();
    if constexpr (Direct)
    {
        const int first = int(v.phase >> (32 + v.level));
        std::copy_n(l + first, n, a);
        if constexpr (Stereo)
            std::copy_n(r + first, n, b);
        v.phase += int64_t(n) * v.step;
    }
    else
    {
        const auto table = kernels[v.band];
        const int shift = v.level;
        const int64_t step = v.step;
        int64_t phase = v.phase;
        for (int i = 0; i < n; i++, phase += step)
        {
            const Spot at = spot(phase, shift);
            const auto k = table[at.between >> 22];
            const int from = at.frame - 11;
            // The first windows begin in the silence before the sample.
            const float* window = from >= 0 ? l + from : level.prefix.data() + from + 11;
            a[i] = dot(window, k);
            if constexpr (Stereo)
                b[i] = dot(from >= 0 ? r + from : window + Level::prefixFrames, k);
        }
        v.phase = phase;
    }
    if (v.filter)
    {
        auto run = [&](float* x, float& first, float& second)
        {
            float b0 = v.b0, a1 = v.a1, a2 = v.a2, s1 = first, s2 = second;
            const float mid = v.mid, last = v.last, b0Step = v.b0Step, a1Step = v.a1Step, a2Step = v.a2Step;
            for (int i = 0; i < n; i++)
            {
                b0 += b0Step;
                a1 += a1Step;
                a2 += a2Step;
                const float in = b0 * x[i], y = in + s1;
                s1 = mid * in - a1 * y + s2;
                s2 = last * in - a2 * y;
                x[i] = y;
            }
            first = s1;
            second = s2;
            return std::array<float, 3>{b0, a1, a2};
        };
        const auto end = run(a, v.s1L, v.s2L);
        if constexpr (Stereo)
            run(b, v.s1R, v.s2R);
        v.b0 = end[0];
        v.a1 = end[1];
        v.a2 = end[2];
    }
    if (v.drive)
        for (int i = 0; i < n; i++)
        {
            a[i] = saturated(a[i] * (1 + v.drive));
            if constexpr (Stereo)
                b[i] = saturated(b[i] * (1 + v.drive));
        }
    const bool gliding = v.settle;
    if (gliding)
    {
        float cut = v.cut, force = v.runGain;
        for (int i = 0; i < n; i++)
        {
            if (v.settle)
            {
                cut += (v.cutTarget - cut) * glide;
                force += (v.force - force) * glide;
                if (!--v.settle)
                {
                    cut = v.cutTarget;
                    force = v.force;
                }
            }
            cuts[i] = cut;
            gain[i] *= force;
        }
        v.cut = cut;
        v.runGain = force;
    }
    else
    {
        const float force = v.runGain;
        for (int i = 0; i < n; i++)
            gain[i] *= force;
    }
    if (gliding || v.cut < .99999f)
    {
        auto run = [&](float* x, float& state)
        {
            float y = state, cut = v.cut;
            for (int i = 0; i < n; i++)
            {
                if (gliding)
                    cut = cuts[i];
                x[i] = y = cut < .99999f ? y + cut * (x[i] - y) : x[i];
            }
            state = y;
        };
        run(a, v.lpL);
        if constexpr (Stereo)
            run(b, v.lpR);
    }
    else
    {
        v.lpL = a[n - 1];
        if constexpr (Stereo)
            v.lpR = b[n - 1];
    }
    const float* other = Stereo ? b : a;
    const float gl = v.left, gr = v.right;
    for (int i = 0; i < n; i++)
    {
        left[i] += gain[i] * gl * a[i];
        right[i] += gain[i] * gr * other[i];
    }
    v.lastL = gain[n - 1] * gl * a[n - 1];
    v.lastR = gain[n - 1] * gr * other[n - 1];
    v.life -= n;
    v.remain -= n;
    return true;
}
#endif
template <bool Stereo, bool Direct> bool mix(Voice& v, float* left, float* right, int n, float glide);
// The general path, a frame at a time.
template <bool Stereo, bool Direct>
[[gnu::noinline]] bool walk(Voice& v, float* left, float* right, int n, float glide)
{
    const auto& level = v.sample->levels[v.level];
    const float *l = level.left.data(), *r = level.right.data();
    const auto& z = *v.region;
    const int64_t stop = one * (v.looping ? z.loopEnd : z.end);
    const int64_t begin = one * z.offset;
    const int64_t period = one * (z.loopEnd - z.loopStart);
    const auto table = kernels[v.band];
    const float floor = v.floor;
    const bool fades = v.own.sustain < quiet;
    int start = std::min(n, v.delay);
    v.delay -= start;
    for (int i = start; i < n; i++)
    {
        const Spot at = spot(v.phase, v.level);
        const int x = at.frame;
        float a, b = 0;
        if constexpr (Direct)
        {
            a = l[x];
            if constexpr (Stereo)
                b = r[x];
        }
        else
        {
            auto k = table[at.between >> 22];
            int from = x - 11;
            if (from >= (v.wrapped ? v.loopStart : 0) && from + taps <= (v.looping ? v.loopEnd : v.end))
            {
                a = dot(l + from, k);
                if constexpr (Stereo)
                    b = dot(r + from, k);
            }
            else
            {
#ifndef PALETTE_REFERENCE
                // At a chord onset the first window can begin 11 frames before
                // the PCM. Shared silence here avoids gathering 24 taps on
                // every interpolated frame until the window reaches the body.
                if (from < 0 && !v.wrapped && !level.prefix.empty() &&
                    from + taps <= (v.looping ? v.loopEnd : v.end))
                {
                    const float* prefix = level.prefix.data() + x;
                    a = dot(prefix, k);
                    if constexpr (Stereo)
                        b = dot(prefix + Level::prefixFrames, k);
                }
                // The first passage can include the original attack. Only fully
                // cyclic spans may read the prepared window across the seam.
                else if (v.looping && !v.level && (v.wrapped || from >= v.loopStart))
                {
                    int boundary = from < v.loopStart ? v.loopStart : v.loopEnd;
                    int index = taps + from - boundary;
                    const float* seam = z.seam.data() + index;
                    a = dot(seam, k);
                    if constexpr (Stereo)
                        b = dot(seam + taps * 2, k);
                }
                else
#endif
                {
                    a = edge(v, l, k, from);
                    if constexpr (Stereo)
                        b = edge(v, r, k, from);
                }
            }
        }
        if (v.stage == Rise)
            v.env += v.attackInc;
        else if (v.stage == Decay)
            v.env = floor + (v.env - floor) * v.decayMul;
        else if (v.stage == ReleaseLevel)
            v.env *= v.releaseMul;
        if (v.filter)
        {
            v.b0 += v.b0Step;
            v.a1 += v.a1Step;
            v.a2 += v.a2Step;
            float in = v.b0 * a;
            a = in + v.s1L;
            v.s1L = v.mid * in - v.a1 * a + v.s2L;
            v.s2L = v.last * in - v.a2 * a;
            if constexpr (Stereo)
            {
                in = v.b0 * b;
                b = in + v.s1R;
                v.s1R = v.mid * in - v.a1 * b + v.s2R;
                v.s2R = v.last * in - v.a2 * b;
            }
        }
        if (v.drive)
        {
            a = saturated(a * (1 + v.drive));
            if constexpr (Stereo)
                b = saturated(b * (1 + v.drive));
        }
        if (v.settle)
        {
            v.cut += (v.cutTarget - v.cut) * glide;
            v.runGain += (v.force - v.runGain) * glide;
            if (!--v.settle)
            {
                v.cut = v.cutTarget;
                v.runGain = v.force;
            }
        }
        if (v.cut < .99999f)
        {
            a = v.lpL += v.cut * (a - v.lpL);
            if constexpr (Stereo)
                b = v.lpR += v.cut * (b - v.lpR);
        }
        else
        {
            v.lpL = a;
            if constexpr (Stereo)
                v.lpR = b;
        }
        if constexpr (!Stereo)
            b = a;
        float amp = v.env * v.runGain;
        v.lastL = amp * v.left * a;
        v.lastR = amp * v.right * b;
        left[i] += v.lastL;
        right[i] += v.lastR;
        if (--v.life == 0)
        {
            v.stage = ReleaseLevel;
            v.releaseMul = .982f;
            v.remain = INT32_MAX;
        }
        if (v.env < quiet && (v.stage == ReleaseLevel || (fades && v.stage == Decay)))
            return false;
        if (!--v.remain && !next(v))
            return false;
        if (v.reverse)
        {
            v.phase -= v.step;
            if (v.phase < begin)
            {
                v.rest = n - i - 1;
                return false;
            }
        }
        else
        {
            v.phase += v.step;
            if (v.phase >= stop)
            {
                if (!v.looping)
                {
                    v.rest = n - i - 1;
                    return false;
                }
                v.phase -= period;
                if (v.phase >= stop)
                    v.phase = one * z.loopStart + (v.phase - stop) % period;
                v.wrapped = true;
                if constexpr (Direct)
                    if (period & ((one << v.level) - 1))
                    {
                        v.direct = false;
                        return mix<Stereo, false>(v, left + i + 1, right + i + 1, n - i - 1, glide);
                    }
            }
        }
    }
    return true;
}
template <bool Stereo, bool Direct> bool mix(Voice& v, float* left, float* right, int n, float glide)
{
#ifndef PALETTE_REFERENCE
    const auto& level = v.sample->levels[v.level];
    const int64_t stop = one * (v.looping ? v.region->loopEnd : v.region->end);
    if (v.delay == 0 && v.stage == SustainLevel && v.cut == 1 && !v.settle && !v.drive && !v.filter &&
        !v.reverse && v.remain > n && v.life > n && n > 1 && n <= 64)
    {
        int first = int(v.phase >> (32 + v.level));
        int64_t finalPhase = v.phase + int64_t(n) * v.step;
        int last = int(finalPhase >> (32 + v.level));
        if (finalPhase < stop &&
            (Direct || (first >= (v.wrapped ? v.loopStart : 0) + 11 && last + 12 < (v.looping ? v.loopEnd : v.end))))
        {
            hold<Stereo, Direct>(v, level, left, right, n);
            v.phase = finalPhase;
            v.life -= n;
            v.remain -= n;
            return true;
        }
    }
    if (v.delay == 0 && !v.reverse && v.remain >= n && v.life > n && n <= longest)
    {
        const int64_t finalPhase = v.phase + int64_t(n) * v.step;
        const int first = int(v.phase >> (32 + v.level)), last = int(finalPhase >> (32 + v.level));
        const bool inside = v.wrapped ? first >= v.loopStart + 11 : first >= 11 || !level.prefix.empty();
        if (finalPhase < stop && (Direct || (inside && last + 12 < (v.looping ? v.loopEnd : v.end))) &&
            stretch<Stereo, Direct>(v, level, left, right, n, glide))
            return v.remain || next(v);
        // Near the loop's seam or the sample's end the first half may still be clear of it.
        if (inside && n >= 16)
        {
            const int half = n / 2;
            if (!mix<Stereo, Direct>(v, left, right, half, glide))
            {
                if (v.rest >= 0)
                    v.rest += n - half;
                return false;
            }
            if (Direct && v.direct)
                return mix<Stereo, Direct>(v, left + half, right + half, n - half, glide);
            return mix<Stereo, false>(v, left + half, right + half, n - half, glide);
        }
    }
#endif
    return walk<Stereo, Direct>(v, left, right, n, glide);
}
} // namespace
void Engine::render(float* l, float* r, int n)
{
    constexpr int most = 64;
    for (; n > most; l += most, r += most, n -= most)
        render(l, r, most);
    if (n <= 0)
        return;
    since = since < INT32_MAX - n ? since + n : INT32_MAX;
    std::fill_n(l, n, 0);
    std::fill_n(r, n, 0);
    // What samples that ran out leave for the tail, at the frame after their last.
    float fallL[most + 1], fallR[most + 1];
    bool falls = false;
    int live = 0;
    for (int i = 0; i < active; i++)
    {
        auto& v = voice[i];
        const bool stereo = !v.sample->levels.front().right.empty();
        bool keep = true;
        int at = 0;
        for (int m; at < n && keep; at += m)
        {
            m = n - at;
            if (v.moving)
            {
                // Counted from the note's start, so the size of the host's blocks makes no difference.
                if (!(v.age % tick))
                    modulate(v, false);
                m = std::min(m, tick - v.age % tick);
            }
#ifndef PALETTE_REFERENCE
            // A piece ends with its stage, so that what follows is one stretch again.
            m = std::min(m, v.delay ? v.delay : v.remain);
#endif
            if (v.moving)
                v.age += m;
            keep = stereo ? (v.direct ? mix<true, true>(v, l + at, r + at, m, glide)
                                      : mix<true, false>(v, l + at, r + at, m, glide))
                          : (v.direct ? mix<false, true>(v, l + at, r + at, m, glide)
                                      : mix<false, false>(v, l + at, r + at, m, glide));
        }
        if (keep)
        {
            if (i != live)
                voice[live] = v;
            live++;
        }
        else if (v.rest >= 0)
        {
            if (!falls)
            {
                std::fill_n(fallL, n + 1, 0.f);
                std::fill_n(fallR, n + 1, 0.f);
                falls = true;
            }
            fallL[at - v.rest] += v.lastL;
            fallR[at - v.rest] += v.lastR;
        }
    }
    active = live;
#ifndef PALETTE_REFERENCE
    if (level == levelTarget && tailL == 0 && tailR == 0 && !falls)
    {
        const float gain = level;
        for (int i = 0; i < n; i++)
        {
            l[i] = std::clamp(l[i] * gain, -1.f, 1.f);
            r[i] = std::clamp(r[i] * gain, -1.f, 1.f);
        }
        return;
    }
#endif
    for (int i = 0; i < n; i++)
    {
        if (falls)
        {
            tailL += fallL[i];
            tailR += fallR[i];
        }
        if (levelSettle)
        {
            level += glide * (levelTarget - level);
            if (!--levelSettle)
                level = levelTarget;
        }
        l[i] = std::clamp((l[i] + tailL) * level, -1.f, 1.f);
        r[i] = std::clamp((r[i] + tailR) * level, -1.f, 1.f);
        tailL *= tailMul;
        tailR *= tailMul;
        if (std::abs(tailL) < 1.e-5f)
            tailL = 0;
        if (std::abs(tailR) < 1.e-5f)
            tailR = 0;
    }
    if (falls)
    {
        tailL += fallL[n];
        tailR += fallR[n];
    }
}
} // namespace palette
