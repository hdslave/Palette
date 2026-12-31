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
extern const float kernels[bands][phases + 1][taps];
namespace
{
constexpr int64_t one = int64_t(1) << 32;
enum Stage
{
    Rise,
    Hold,
    Decay,
    SustainLevel,
    ReleaseLevel,
    Fade
};
// 80 dB down. A voice at this level is over.
constexpr float quiet = .0001f;
// How often a voice's envelopes and LFOs are read. The filter runs in a straight line in between.
constexpr int tick = 32;
// Between two frames of a sample: the window around the place against the kernel's rows on either side of
// it, and a straight line from the one sum to the other. The place is a frame and 32 bits of the way to
// the next: five of them choose the row, the rest say how far it is to the row after.
static_assert(phases == 32, "five bits of the place choose the row");
inline float read(const float* x, int64_t place, const float (*table)[taps])
{
    x += int(place >> 32) - (taps / 2 - 1);
    const float *k = table[uint32_t(place) >> 27], *j = k + taps;
    const float way = float(uint32_t(place) << 5) * (1.f / 4294967296.f);
#if defined(__ARM_NEON) && !defined(PALETTE_SCALAR)
    float32x4_t x0 = vld1q_f32(x), x1 = vld1q_f32(x + 4);
    float32x4_t a0 = vmulq_f32(x0, vld1q_f32(k)), a1 = vmulq_f32(x1, vld1q_f32(k + 4));
    float32x4_t b0 = vmulq_f32(x0, vld1q_f32(j)), b1 = vmulq_f32(x1, vld1q_f32(j + 4));
    for (int i = 8; i < taps; i += 8)
    {
        x0 = vld1q_f32(x + i);
        x1 = vld1q_f32(x + i + 4);
        a0 = vmlaq_f32(a0, x0, vld1q_f32(k + i));
        a1 = vmlaq_f32(a1, x1, vld1q_f32(k + i + 4));
        b0 = vmlaq_f32(b0, x0, vld1q_f32(j + i));
        b1 = vmlaq_f32(b1, x1, vld1q_f32(j + i + 4));
    }
    a0 = vaddq_f32(a0, a1);
    b0 = vaddq_f32(b0, b1);
    const auto pairs = vpadd_f32(vpadd_f32(vget_low_f32(a0), vget_high_f32(a0)), vpadd_f32(vget_low_f32(b0), vget_high_f32(b0)));
    const float a = vget_lane_f32(pairs, 0), b = vget_lane_f32(pairs, 1);
#else
    float sum[2];
    for (int row = 0; row < 2; row++)
    {
        float y[8] = {};
        for (int i = 0; i < taps; i++)
            y[i % 8] += x[i] * k[row * taps + i];
        sum[row] = ((y[0] + y[4]) + (y[1] + y[5])) + ((y[2] + y[6]) + (y[3] + y[7]));
    }
    const float a = sum[0], b = sum[1];
#endif
    return a + (b - a) * way;
}
using Voice = Engine::Voice;
// Chooses the frames that the voice reads next, and the phase where they end.
void aim(Voice& v)
{
    const auto& level = (v.round ? v.lap->levels : v.sample->levels)[v.level];
    const int base = v.round ? v.lap->base >> v.level : 0;
    v.unit = level.unit;
    for (int c = 0; c < level.channels; c++)
        if (v.unit)
            v.words[c] = level.word(c) - base;
        else
            v.wide[c] = level.wide(c) - base;
    v.stop = !v.round     ? one * (v.looping ? v.lap->enter : v.region->end)
             : v.looping ? one * v.lap->leave
                         : v.quit;
    v.direct = v.even && !(v.phase & ((one << v.level) - 1));
}
// Frames in 16 bits as the numbers they stand for. It works in eights, on past the last one.
inline void widen(const int16_t* x, float unit, float* to, int n)
{
#if defined(__ARM_NEON) && !defined(PALETTE_SCALAR) && !defined(PALETTE_REFERENCE)
    // A recording's own 16 bits need no multiplication.
    if (unit == 1.f / 32768)
    {
#ifdef __arm__
        // GCC adds up an address for every load and store.
        asm volatile("1:\n\t"
                     "vld1.16 {d16-d17}, [%[x]]!\n\t"
                     "subs %[n], %[n], #8\n\t"
                     "vmovl.s16 q9, d17\n\t"
                     "vmovl.s16 q8, d16\n\t"
                     "vcvt.f32.s32 q9, q9, #15\n\t"
                     "vcvt.f32.s32 q8, q8, #15\n\t"
                     "vst1.32 {d16-d19}, [%[to]]!\n\t"
                     "bgt 1b"
                     : [x] "+&r"(x), [to] "+&r"(to), [n] "+&r"(n)
                     :
                     : "q8", "q9", "cc", "memory");
#else
        for (int i = 0; i < n; i += 8)
        {
            const int16x8_t y = vld1q_s16(x + i);
            vst1q_f32(to + i, vcvtq_n_f32_s32(vmovl_s16(vget_low_s16(y)), 15));
            vst1q_f32(to + i + 4, vcvtq_n_f32_s32(vmovl_s16(vget_high_s16(y)), 15));
        }
#endif
        return;
    }
    for (int i = 0; i < n; i += 8)
    {
        const int16x8_t y = vld1q_s16(x + i);
        vst1q_f32(to + i, vmulq_n_f32(vcvtq_f32_s32(vmovl_s16(vget_low_s16(y))), unit));
        vst1q_f32(to + i + 4, vmulq_n_f32(vcvtq_f32_s32(vmovl_s16(vget_high_s16(y))), unit));
    }
#else
    for (int i = 0; i < n; i++)
        to[i] = x[i] * unit;
#endif
}
// One frame of a voice.
inline float look(const Voice& v, int side, int64_t place, const float (*table)[taps])
{
    const int first = int(place >> 32);
#ifdef PALETTE_REFERENCE
    // Whatever a window covers has to be there. Around a sample that is silence, on the way round a loop it is not.
    const auto& level = (v.round ? v.lap->levels : v.sample->levels)[v.level];
    const int at = first - (v.round ? v.lap->base >> v.level : 0), spare = v.round ? 0 : Level::pad;
    if (at - (v.direct ? 0 : taps / 2 - 1) < -spare || at + (v.direct ? 0 : taps / 2) >= level.frames() + spare)
        std::abort();
#endif
    if (v.direct)
        return v.unit ? v.words[side][first] * v.unit : v.wide[side][first];
    if (!v.unit)
        return read(v.wide[side], place, table);
    alignas(16) float x[taps];
    widen(v.words[side] + first - (taps / 2 - 1), v.unit, x, taps);
    return read(x + taps / 2 - 1, uint32_t(place), table);
}
// The voice has come to the end of what it reads: go round the loop, or say that the sample is over.
bool around(Voice& v)
{
    while (v.phase >= v.stop)
    {
        if (!v.looping)
        {
            if (!v.round)
                return false;
            const int length = v.lap->end - v.lap->start;
            v.phase -= one * ((int(v.phase >> 32) - v.lap->start) / length * length);
            v.round = false;
        }
        else if (!v.round)
            v.round = true;
        else
        {
            v.phase -= one * v.lap->back;
            v.round = v.lap->whole;
        }
        aim(v);
    }
    return true;
}
// What is left of a voice that fades, `i` frames on: a bow that starts and ends level.
inline float bow(const Voice& v, int i)
{
    const float x = (v.remain - 1 - i) * v.attackInc;
    return x * x * (3 - 2 * x);
}
inline float saturated(float x)
{
    return x / (1 + .64f * std::abs(x));
}
// 2 to the x, good to fourteen digits. The C library's takes over a thousand ARM instructions,
// and every note needs a few.
double raise(double x)
{
    const int whole = int(x + 1000.5) - 1000;
    const double f = (x - whole) * .693147180559945309;
    const double y =
        1 + f * (1 + f * (1. / 2 + f * (1. / 6 + f * (1. / 24 + f * (1. / 120 + f * (1. / 720 + f * (1. / 5040 +
        f * (1. / 40320 + f * (1. / 362880 + f * (1. / 3628800 + f * (1. / 39916800)))))))))));
    const int64_t bits = int64_t(whole + 1023) << 52;
    double scale;
    memcpy(&scale, &bits, sizeof(scale));
    return y * scale;
}
float exponential(double x)
{
    return float(raise(x * 1.44269504088896341));
}
// The logarithm to base 10, to a float's precision. Nothing at all counts as -38.
float logarithm(float x)
{
    int32_t bits;
    memcpy(&bits, &x, sizeof(bits));
    // The part from 1 / sqrt 2 to sqrt 2 and the power of two that is left.
    const int power = (bits - 0x3f3504f3) >> 23;
    bits -= power * (1 << 23);
    memcpy(&x, &bits, sizeof(x));
    const double t = (double(x) - 1) / (double(x) + 1), q = t * t;
    const double y = t * (1 + q * (1. / 3 + q * (1. / 5 + q * (1. / 7 + q * (1. / 9 + q * (1. / 11))))));
    return float(power * .301029995663981195 + y * .868588963806503655);
}
float db(float d)
{
    return float(raise(.166096404744368117 * d));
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
    return v.stage != Fade && e.port_index <= 0 && (e.key < 0 || e.key == v.key) && (e.channel < 0 || e.channel == v.ch) &&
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
    v.speed = (v.sample->rate / rate) * raise((double(v.pitch) + 100 * semis) * (1. / 1200));
    tune(v);
}
void Engine::tune(Voice& v)
{
    double speed = v.warp == 0 ? v.speed : v.speed * power2(v.warp * (1.f / 1200));
    speed = std::clamp(speed, 1. / 65536, 4096.);
    v.step = int64_t(speed * one + .5);
    int m = 0;
    while (speed > 2 && m + 1 < int(v.sample->levels.size()))
    {
        m++;
        speed *= .5;
    }
    v.level = m;
    const double over = 16 * (speed - 1);
    v.band = std::clamp(int(over) + (over > int(over)), 0, bands - 1);
    v.even = speed == 1;
    // Whole steps of 2^-32 of the frames that it reads, so that nothing is lost on the way there.
    v.step = v.step >> m << m;
    v.phase = v.phase >> m << m;
    aim(v);
}
// Lets go of the loop: the voice moves over to the sample as soon as the frames around it are the same there.
void Engine::unloop(Voice& v)
{
    if (!v.looping)
        return;
    // Next to a crossfade the way round the loop differs from the sample. If that is all of it, stay.
    const int length = v.lap->end - v.lap->start, near = (v.level ? 43 : 12) << v.level;
    if (v.lap->cross && v.lap->cross + 2 * near > length)
        return;
    v.looping = false;
    if (v.round)
    {
        const int past = int(v.phase >> 32) - v.lap->start, clear = std::min(near, length - 1);
        const int at = past < length ? past : past % length;
        if (at >= length - v.lap->cross - clear)
            v.quit = v.phase + one * (length - at + clear);
        else if (past < length)
            v.round = false;
        else
            v.quit = v.phase + one * std::max(0, clear - at);
    }
    aim(v);
    around(v);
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
        return v.region->decibels ? std::max(0.f, 1 + .4166667f * logarithm(x)) : x;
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
    v.cutTarget = d == 1 ? 1 : 1 - exponential(-6.2831853 / rate * 180 * raise(6.8 * d));
    float pan = std::clamp(v.pan + v.exprPan, -1.f, 1.f);
    bool stereo = v.sample->levels[0].channels == 2;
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
// The key goes up, or the pedal under a key that already did. A sample that plays to its end anyway
// needs more of a reason.
void Engine::release(int i, bool always)
{
    auto& v = voice[i];
    v.held = false;
    if ((v.region->loop == Once && !always) || v.stage >= ReleaseLevel)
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
        unloop(v);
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
            at[i] = std::min(1.f, -.41666667f * logarithm((127 - i) / 127.f));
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
// Fades a voice out where it is. Stopping it dead is a click, even with a tail.
void Engine::cut(int i, double seconds)
{
    auto& v = voice[i];
    if (v.stage == Fade)
        return;
    if (v.delay || v.env == 0)
    {
        stop(i);
        return;
    }
    v.stage = Fade;
    v.remain = std::max(1, int(seconds * rate));
    v.attackInc = 1.f / v.remain;
    v.life = INT32_MAX;
}
// Of sixteen voices that sound, the faintest that was let go makes room for the next, or else the oldest.
// It fades. When there are too many of those, the faintest of them goes at once.
void Engine::makeRoom()
{
    int sounding = 0, victim = -1, least = -1;
    auto loud = [&](int j) { return voice[j].env * voice[j].runGain * (voice[j].stage == Fade ? voice[j].remain : 1); };
    for (int j = 0; j < active; j++)
    {
        const auto& v = voice[j];
        if (v.stage == Fade)
        {
            if (least < 0 || loud(j) < loud(least))
                least = j;
            continue;
        }
        sounding++;
        if (victim >= 0)
        {
            const bool free = v.stage == ReleaseLevel, other = voice[victim].stage == ReleaseLevel;
            if (free != other ? other : free ? loud(j) >= loud(victim) : v.serial - voice[victim].serial < 1u << 31)
                continue;
        }
        victim = j;
    }
    // Briefly: this comes on top of a full set of voices, and the new note covers what a longer one would save.
    if (sounding == polyphony)
        cut(victim, .00145);
    if (active == polyphony + fading)
        stop(least >= 0 ? least : victim);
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
                {
                    const float seconds = voice[j].region->offTime;
                    if (seconds >= 0 && seconds <= .01f)
                    {
                        cut(j, std::max(seconds, .004f));
                        continue;
                    }
                    if (seconds > 0)
                    {
                        // A note that is ending already never takes longer for it.
                        const float mul = exponential(-9.21034 / (seconds * rate));
                        auto& ending = voice[j].releaseMul;
                        ending = voice[j].stage < ReleaseLevel ? mul : std::min(ending, mul);
                    }
                    release(j, true);
                }
        makeRoom();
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
        v.lap = r.lap >= 0 ? &bank->laps[r.lap] : nullptr;
        float a = own.attack + param[Attack] * .001f, offset = param[Start] * .001f;
        float u = hit / 127.f;
        float loud = r.veltrack >= 0 ? u * u : (1 - u) * (1 - u);
        if (r.curve >= 0)
            loud = r.veltrack >= 0 ? bank->curves[r.curve][hit] : 1 - bank->curves[r.curve][hit];
        v.amp = own.gain * std::sqrt(fade) * (1 - std::abs(r.veltrack) + std::abs(r.veltrack) * loud);
        if (r.levelKey != 0)
            v.amp *= db(std::clamp(r.levelKey * (v.played - r.levelCenter), -144.f, 24.f));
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
        around(v);
        v.vol = v.swell = 1;
        v.press = pressure[v.ch];
        expression(v);
        v.runGain = v.force;
        v.cut = v.cutTarget;
        v.settle = 0;
        auto frames = [&](float s, float track = 0.f)
        {
            if (track != 0)
                s *= float(raise((60 - v.played) * track * (1. / 1200)));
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
            v.decayMul = exponential(-11.512925 / v.decay);
            v.decay = int(v.decay * std::clamp(-.2f * logarithm(std::max(own.sustain, 1.e-5f)), 0.f, 1.f));
            v.floor = 0;
        }
        else
            v.decayMul = v.decay ? exponential(-6.907755 / v.decay) : 0;
        // Any shorter and the end of a note is a click.
        float release = std::max(.008f, own.release * param[Release] * .01f);
        v.releaseMul = exponential((r.decibels ? -11.512925 : -9.21034) / std::max(1, frames(release)));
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
            rewind();
        for (int j = active - 1; j >= 0; j--)
        {
            auto& v = voice[j];
            if (!matches(v, e))
                continue;
            if (choke)
            {
                cut(j);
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
// Adds frames to one side, all with the same gain.
inline void add(float* to, const float* x, float gain, int n)
{
    int i = 0;
#if defined(__ARM_NEON) && !defined(PALETTE_SCALAR)
    for (; i + 4 <= n; i += 4)
        vst1q_f32(to + i, vmlaq_n_f32(vld1q_f32(to + i), vld1q_f32(x + i), gain));
#endif
    for (; i < n; i++)
        to[i] += gain * x[i];
}
// `n` places in a row, each read as above, in one channel or two.
#if defined(__arm__) && defined(__ARM_NEON) && !defined(PALETTE_SCALAR)
#define PALETTE_WINDOW(first, second)                                                                        \
    "vld1.32 {d16-d19}, [%[at]]!\n\t" first "vld1.32 {d20-d23}, [%[k]:128]!\n\t"                             \
    "vld1.32 {d24-d27}, [%[j]:128]!\n\t" second
#define PALETTE_SUMS(op, x0, x1, a0, a1, b0, b1)                                                             \
    op " " a0 ", " x0 ", q10\n\t" op " " a1 ", " x1 ", q11\n\t" op " " b0 ", " x0 ", q12\n\t" op " " b1      \
       ", " x1 ", q13\n\t"
// The four parts of both rows' sums for each place. GCC works out an address for every load, and one sum
// waits for the last if each is finished on its own. Only memory shows what the assembly did, so it has
// to be volatile to stay.
template <bool Stereo>
void sums(const float* x, const float* y, int64_t place, int64_t step, const float (*table)[taps], float* part, int n)
{
    uint32_t low = uint32_t(place), high = uint32_t(uint64_t(place) >> 32);
    const uint32_t by[2] = {uint32_t(step), uint32_t(uint64_t(step) >> 32)};
    const float *at, *other, *k, *j;
#define PALETTE_NEXT                                                                                         \
    "1:\n\t"                                                                                                 \
    "lsr %[k], %[low], #27\n\t"                                                                              \
    "ldr %[j], %[lowStep]\n\t"                                                                               \
    "add %[at], %[x], %[high], lsl #2\n\t"                                                                   \
    "add %[k], %[k], %[k], lsl #1\n\t"
#define PALETTE_ROWS                                                                                         \
    "adds %[low], %[low], %[j]\n\t"                                                                          \
    "ldr %[j], %[highStep]\n\t"                                                                              \
    "add %[k], %[table], %[k], lsl #5\n\t"                                                                   \
    "adc %[high], %[high], %[j]\n\t"                                                                         \
    "add %[j], %[k], #96\n\t"
    if constexpr (Stereo)
        asm volatile(PALETTE_NEXT "add %[other], %[y], %[high], lsl #2\n\t" PALETTE_ROWS PALETTE_WINDOW(
                         "vld1.32 {d28-d31}, [%[other]]!\n\t",
                         PALETTE_SUMS("vmul.f32", "q8", "q9", "q0", "q1", "q2", "q3")
                             PALETTE_SUMS("vmul.f32", "q14", "q15", "q4", "q5", "q6", "q7")) ".rept 2\n\t"
                         PALETTE_WINDOW("vld1.32 {d28-d31}, [%[other]]!\n\t",
                                        PALETTE_SUMS("vmla.f32", "q8", "q9", "q0", "q1", "q2", "q3")
                                            PALETTE_SUMS("vmla.f32", "q14", "q15", "q4", "q5", "q6", "q7"))
                     ".endr\n\t"
                     "subs %[n], %[n], #1\n\t"
                     "vadd.f32 q0, q0, q1\n\t"
                     "vadd.f32 q1, q2, q3\n\t"
                     "vadd.f32 q2, q4, q5\n\t"
                     "vadd.f32 q3, q6, q7\n\t"
                     "vst1.32 {d0-d3}, [%[part]:128]!\n\t"
                     "vst1.32 {d4-d7}, [%[part]:128]!\n\t"
                     "bne 1b"
                     : [low] "+&r"(low), [high] "+&r"(high), [part] "+&r"(part), [n] "+&r"(n), [at] "=&r"(at),
                       [other] "=&r"(other), [k] "=&r"(k), [j] "=&r"(j)
                     : [x] "r"(x), [y] "r"(y), [table] "r"(table), [lowStep] "m"(by[0]), [highStep] "m"(by[1])
                     : "q0", "q1", "q2", "q3", "q4", "q5", "q6", "q7", "q8", "q9", "q10", "q11", "q12", "q13",
                       "q14", "q15", "cc", "memory");
    else
        asm volatile(PALETTE_NEXT PALETTE_ROWS PALETTE_WINDOW(
                         "", PALETTE_SUMS("vmul.f32", "q8", "q9", "q0", "q1", "q2", "q3")) ".rept 2\n\t"
                         PALETTE_WINDOW("", PALETTE_SUMS("vmla.f32", "q8", "q9", "q0", "q1", "q2", "q3"))
                     ".endr\n\t"
                     "subs %[n], %[n], #1\n\t"
                     "vadd.f32 q0, q0, q1\n\t"
                     "vadd.f32 q1, q2, q3\n\t"
                     "vst1.32 {d0-d3}, [%[part]:128]!\n\t"
                     "bne 1b"
                     : [low] "+&r"(low), [high] "+&r"(high), [part] "+&r"(part), [n] "+&r"(n), [at] "=&r"(at),
                       [k] "=&r"(k), [j] "=&r"(j)
                     : [x] "r"(x), [table] "r"(table), [lowStep] "m"(by[0]), [highStep] "m"(by[1])
                     : "q0", "q1", "q2", "q3", "q8", "q9", "q10", "q11", "q12", "q13", "cc", "memory");
#undef PALETTE_NEXT
#undef PALETTE_ROWS
}
#undef PALETTE_WINDOW
#undef PALETTE_SUMS
template <bool Stereo>
void sweep(const float* l, const float* r, int64_t place, int64_t step, const float (*table)[taps], float* a,
           float* b, int n)
{
    constexpr int size = Stereo ? 16 : 8;
    alignas(16) float parts[longest * size];
    sums<Stereo>(l - (taps / 2 - 1), r - (taps / 2 - 1), place, step, table, parts, n);
    const uint32_t low = uint32_t(place), by = uint32_t(step);
    uint32x4_t places = vdupq_n_u32(low);
    places = vsetq_lane_u32(low + by, places, 1);
    places = vsetq_lane_u32(low + 2 * by, places, 2);
    places = vsetq_lane_u32(low + 3 * by, places, 3);
    const uint32x4_t next = vdupq_n_u32(4 * by);
    for (int i = 0; i < n; i += 4)
    {
        const float32x4_t way = vcvtq_n_f32_u32(vshlq_n_u32(places, 5), 32);
        places = vaddq_u32(places, next);
        auto finish = [&](const float* part, float* to)
        {
            // Each load takes the parts of a place's two sums apart, so that one addition does for both.
            auto pair = [&](int which)
            {
                const auto both = vld2q_f32(part + which * size);
                const auto sum = vaddq_f32(both.val[0], both.val[1]);
                return vpadd_f32(vget_low_f32(sum), vget_high_f32(sum));
            };
            const auto rows = vuzpq_f32(vcombine_f32(pair(0), pair(1)), vcombine_f32(pair(2), pair(3)));
            vst1q_f32(to, vmlaq_f32(rows.val[0], vsubq_f32(rows.val[1], rows.val[0]), way));
        };
        finish(parts + i * size, a + i);
        if constexpr (Stereo)
            finish(parts + i * size + 8, b + i);
    }
}
#else
template <bool Stereo>
void sweep(const float* l, const float* r, int64_t place, int64_t step, const float (*table)[taps], float* a,
           float* b, int n)
{
    for (int i = 0; i < n; i++, place += step)
    {
        a[i] = read(l, place, table);
        if constexpr (Stereo)
            b[i] = read(r, place, table);
    }
}
#endif
// The next frames of a voice, none of them past the end of what it reads.
template <bool Stereo> [[gnu::noinline]] void gather(Voice& v, float* a, float* b, int n)
{
    const int64_t step = (v.reverse ? -v.step : v.step) >> v.level;
    int64_t place = v.phase >> v.level;
    v.phase += v.reverse ? -(n * v.step) : n * v.step;
    const auto table = kernels[v.band];
    if (v.direct)
    {
        const int first = int(place >> 32), way = v.reverse ? -1 : 1;
        auto copy = [&](int side, float* to)
        {
            if (v.unit && !v.reverse)
                widen(v.words[side] + first, v.unit, to, n);
            else if (v.unit)
                for (int i = 0; i < n; i++)
                    to[i] = v.words[side][first - i] * v.unit;
            else
                for (int i = 0; i < n; i++)
                    to[i] = v.wide[side][first + i * way];
        };
        copy(0, a);
        if constexpr (Stereo)
            copy(1, b);
        return;
    }
    if (!v.unit)
    {
        sweep<Stereo>(v.wide[0], v.wide[1], place, step, table, a, b, n);
        return;
    }
    // Every frame that the windows of some places need, once. Even far above its pitch a voice reads
    // two frames a step at most. Only a bend that nobody expected goes faster.
    constexpr int room = 2 * longest;
    alignas(16) float x[room + taps], y[Stereo ? room + taps : 1];
    for (int i = 0, m; i < n; i += m, place += m * step)
    {
        m = n - i;
        const int64_t far = std::abs(step);
        if (m * far > room * one)
            m = int(room * one / far) & ~3;
        // The sum works in fours, so a stretch never starts between them.
        if (!m || i % 4)
        {
            a[i] = look(v, 0, place, table);
            if constexpr (Stereo)
                b[i] = look(v, 1, place, table);
            m = 1;
            continue;
        }
        const int first = int((step < 0 ? place + (m - 1) * step : place) >> 32);
        const int size = int((step < 0 ? place : place + (m - 1) * step) >> 32) - first + taps;
        widen(v.words[0] + first - (taps / 2 - 1), v.unit, x, size);
        if constexpr (Stereo)
            widen(v.words[1] + first - (taps / 2 - 1), v.unit, y, size);
        sweep<Stereo>(x + taps / 2 - 1, y + (Stereo ? taps / 2 - 1 : 0), place - int64_t(first) * one, step, table,
                      a + i, b + i, m);
    }
}
// Frames of a note that holds still.
template <bool Stereo> [[gnu::noinline]] void hold(Voice& v, float* left, float* right, int n)
{
    float a[longest], b[longest];
    gather<Stereo>(v, a, b, n);
    const float* other = Stereo ? b : a;
    const float al = v.env * v.runGain * v.left, ar = v.env * v.runGain * v.right;
    add(left, a, al, n);
    add(right, other, ar, n);
    v.lastL = al * a[n - 1];
    v.lastR = ar * other[n - 1];
    v.lpL = a[n - 1];
    if constexpr (Stereo)
        v.lpR = b[n - 1];
}
// Adds frames to one side, each with its own gain.
inline void add(float* to, const float* x, const float* gain, float side, int n)
{
    int i = 0;
#if defined(__ARM_NEON) && !defined(PALETTE_SCALAR)
    for (; i + 4 <= n; i += 4)
        vst1q_f32(to + i, vmlaq_f32(vld1q_f32(to + i), vmulq_n_f32(vld1q_f32(gain + i), side), vld1q_f32(x + i)));
#endif
    for (; i < n; i++)
        to[i] += gain[i] * side * x[i];
}
inline void scale(float* x, float by, int n)
{
    int i = 0;
#if defined(__ARM_NEON) && !defined(PALETTE_SCALAR)
    for (; i + 4 <= n; i += 4)
        vst1q_f32(x + i, vmulq_n_f32(vld1q_f32(x + i), by));
#endif
    for (; i < n; i++)
        x[i] *= by;
}
inline void limit(float* x, float by, int n)
{
    int i = 0;
#if defined(__ARM_NEON) && !defined(PALETTE_SCALAR)
    for (; i + 4 <= n; i += 4)
        vst1q_f32(x + i, vminq_f32(vmaxq_f32(vmulq_n_f32(vld1q_f32(x + i), by), vdupq_n_f32(-1)), vdupq_n_f32(1)));
#endif
    for (; i < n; i++)
        x[i] = std::clamp(x[i] * by, -1.f, 1.f);
}
// Frames that stay in one stage, with each step in a loop of its own: the arithmetic of the general path
// below, in the same order. It leaves the voice as it was and says no when the voice would fall silent on
// the way.
template <bool Stereo> [[gnu::noinline]] bool stretch(Voice& v, float* left, float* right, int n, float glide)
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
    else if (v.stage == Fade)
        for (int i = 0; i < n; i++)
            gain[i] = env * bow(v, i);
    else
        std::fill_n(gain, n, env);
    // Both of these only ever fall.
    if (env < quiet && (v.stage == ReleaseLevel || (v.stage == Decay && v.own.sustain < quiet)))
        return false;
    v.env = env;
    gather<Stereo>(v, a, b, n);
    if (v.filter)
    {
        const bool moves = v.b0Step != 0 || v.a1Step != 0 || v.a2Step != 0;
        auto run = [&](float* x, float& first, float& second, auto moving)
        {
            float b0 = v.b0, a1 = v.a1, a2 = v.a2, s1 = first, s2 = second;
            const float mid = v.mid, last = v.last, b0Step = v.b0Step, a1Step = v.a1Step, a2Step = v.a2Step;
            for (int i = 0; i < n; i++)
            {
                if constexpr (moving)
                {
                    b0 += b0Step;
                    a1 += a1Step;
                    a2 += a2Step;
                }
                const float in = b0 * x[i], y = in + s1;
                s1 = mid * in - a1 * y + s2;
                s2 = last * in - a2 * y;
                x[i] = y;
            }
            first = s1;
            second = s2;
            return std::array<float, 3>{b0, a1, a2};
        };
        if (moves)
        {
            const auto end = run(a, v.s1L, v.s2L, std::true_type{});
            if constexpr (Stereo)
                run(b, v.s1R, v.s2R, std::true_type{});
            v.b0 = end[0];
            v.a1 = end[1];
            v.a2 = end[2];
        }
        else
        {
            run(a, v.s1L, v.s2L, std::false_type{});
            if constexpr (Stereo)
                run(b, v.s1R, v.s2R, std::false_type{});
        }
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
        scale(gain, v.runGain, n);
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
    add(left, a, gain, gl, n);
    add(right, other, gain, gr, n);
    v.lastL = gain[n - 1] * gl * a[n - 1];
    v.lastR = gain[n - 1] * gr * other[n - 1];
    return true;
}
#endif
// The general path, a frame at a time.
template <bool Stereo> [[gnu::noinline]] bool walk(Voice& v, float* left, float* right, int n, float glide)
{
    const int64_t begin = one * v.region->offset;
    const auto table = kernels[v.band];
    const float floor = v.floor;
    const bool fades = v.own.sustain < quiet;
    int start = std::min(n, v.delay);
    v.delay -= start;
    for (int i = start; i < n; i++)
    {
        const int64_t place = v.phase >> v.level;
        float a = look(v, 0, place, table), b = 0;
        if constexpr (Stereo)
            b = look(v, 1, place, table);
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
        float amp = (v.stage == Fade ? v.env * bow(v, 0) : v.env) * v.runGain;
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
            if (v.phase >= v.stop && !around(v))
            {
                v.rest = n - i - 1;
                return false;
            }
        }
    }
    return true;
}
template <bool Stereo> bool mix(Voice& v, float* left, float* right, int n, float glide)
{
#ifndef PALETTE_REFERENCE
    while (n && !v.delay)
    {
        // As far as the frame that takes it past the end of what it reads, at most.
        int m = std::min({n, longest, v.remain});
        const int64_t room = v.reverse ? v.phase - one * v.region->offset : v.stop - 1 - v.phase;
        const bool ends = m * v.step > room;
        if (ends)
        {
            int clear = 0;
            for (int more = longest / 2; more; more /= 2)
                if ((clear + more) * v.step <= room)
                    clear += more;
            m = clear + 1;
        }
        if (v.life <= m)
            break;
        if (v.stage == SustainLevel && v.cut == 1 && !v.settle && !v.drive && !v.filter)
            hold<Stereo>(v, left, right, m);
        else if (!stretch<Stereo>(v, left, right, m, glide))
            break;
        v.life -= m;
        v.remain -= m;
        if (!v.remain && !next(v))
            return false;
        left += m;
        right += m;
        n -= m;
        if (ends && (v.reverse || !around(v)))
        {
            v.rest = n;
            return false;
        }
    }
    if (!n)
        return true;
#endif
    return walk<Stereo>(v, left, right, n, glide);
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
        const bool stereo = v.sample->levels[0].channels == 2;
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
            keep = stereo ? mix<true>(v, l + at, r + at, m, glide) : mix<false>(v, l + at, r + at, m, glide);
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
        limit(l, level, n);
        limit(r, level, n);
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
