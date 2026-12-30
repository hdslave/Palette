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
inline float dot(const float* x, const float* k)
{
#if defined(__ARM_NEON) && !defined(PALETTE_SCALAR)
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
        v.env = v.region->sustain;
        v.remain = INT32_MAX;
        return v.env > 0;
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
    active = cursor = 0;
    serial = 0;
    newFrame = true;
    playing = false;
    tailL = tailR = 0;
    level = levelTarget = db(param[Volume]);
    glide = float(1 - std::exp(-1 / (.003 * rate)));
    std::fill_n(round, 128, 0);
    std::fill_n(bend, 16, 0);
    std::fill_n(pressure, 16, 0);
}
void Engine::transport(const clap_event_transport_t* t)
{
    if (!t)
        return;
    bool moving = t->flags & CLAP_TRANSPORT_IS_PLAYING;
    if (moving && !playing)
    {
        cursor = 0;
        newFrame = true;
        std::fill_n(round, 128, 0);
    }
    playing = moving;
}
void Engine::control(int i, float x)
{
    if (i == Seq && param[i] != x)
        cursor = 0;
    param[i] = x;
    if (i == Volume)
    {
        levelTarget = db(x);
        if (!awake())
            level = levelTarget;
    }
    if (i == Tone || i == Pressure)
        for (int j = 0; j < active; j++)
            expression(voice[j]);
}
// A note always keeps full-rate position, even while bending between octaves.
void Engine::tune(Voice& v, float semis)
{
    const auto& r = *v.region;
    double speed = (v.sample->rate / rate) * std::exp2((double(v.pitch) + 100 * semis) / 1200.);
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
    v.band = std::clamp(int(std::ceil(16 * (speed - 1))), 0, bands - 1);
    v.direct = speed == 1 && !(v.phase & ((one << m) - 1));
    v.end = (r.end + (1 << m) - 1) >> m;
    v.loopStart = r.loopStart >> m;
    v.loopEnd = (r.loopEnd + (1 << m) - 1) >> m;
}
void Engine::expression(Voice& v)
{
    float f = v.press * param[Pressure] * .01f;
    v.force = v.vol * (1 + .6f * f);
    float d = std::clamp(v.shade + param[Tone] * .01f + .55f * f, 0.f, 1.f);
    v.cutTarget = d == 1 ? 1 : 1 - std::exp(-float(6.2831853 / rate) * 180 * std::exp2(6.8f * d));
    if (v.region->cutoff > 0)
        v.cutTarget = std::min(v.cutTarget, 1 - std::exp(-float(6.2831853 / rate) * v.region->cutoff));
    float pan = std::clamp(v.pan + v.exprPan, -1.f, 1.f);
    bool stereo = !v.sample->levels[0].right.empty();
    v.left = v.amp * std::sqrt(stereo ? std::min(1.f, 1 - pan) : .5f - .5f * pan);
    v.right = v.amp * std::sqrt(stereo ? std::min(1.f, 1 + pan) : .5f + .5f * pan);
}
void Engine::stop(int i)
{
    tailL += voice[i].lastL;
    tailR += voice[i].lastR;
    if (--active > i)
        voice[i] = voice[active];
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
    if (newFrame)
    {
        int len = std::max(1, int(param[Length]));
        if (cursor >= len)
            cursor = 0;
        stroke = param[Seq] ? (pattern >> (3 * cursor++)) & 7 : int(param[Brush]);
        newFrame = false;
    }
    unsigned cycle = round[key]++, strike = ++serial;
    float amount = param[Depth] * .01f;
    int layers = 0;
    for (auto ri : bank->keys[key])
    {
        const Region& r = bank->regions[ri];
        if (vel < r.lv || vel > r.hv || (r.round > 1 && cycle % r.round != unsigned(r.position - 1)))
            continue;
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
        v.pitch = (v.played - r.root) * r.keytrack + r.tune;
        v.looping = r.loop >= Sustain;
        float a = r.attack + param[Attack] * .001f, offset = param[Start] * .001f;
        float u = (r.velocity >= 0 ? std::clamp(r.velocity, 0, 127) : vel) / 127.f;
        v.amp = r.gain * std::sqrt(fade) *
                (1 - std::abs(r.veltrack) + std::abs(r.veltrack) * (r.veltrack >= 0 ? u * u : (1 - u) * (1 - u)));
        v.shade = -(1 - u) * .01f * param[Velocity];
        v.pan = r.pan;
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
            v.pan -= .4f * amount;
            break;
        case Blue:
            v.shade -= .62f * amount;
            offset += .012f * amount;
            v.pan += .42f * amount;
            break;
        case Violet:
            if (amount > 0)
            {
                v.reverse = true;
                v.looping = false;
            }
            break;
        }
        int shift = std::min(int(v.sample->rate * offset), (v.looping ? r.loopEnd : r.end) - r.offset - 1);
        v.phase = one * (v.reverse ? r.end - 1 - shift : r.offset + shift);
        if (shift || v.reverse)
            a = std::max(a, .001f);
        tune(v, bend[v.ch]);
        v.vol = 1;
        v.press = pressure[v.ch];
        expression(v);
        v.runGain = v.force;
        v.cut = v.cutTarget;
        auto frames = [&](float s, float track = 0.f)
        {
            if (track != 0)
                s *= std::exp2((60 - v.played) * track / 1200.f);
            return int(std::clamp(double(s), 0., 100.) * rate + .5);
        };
        v.delay = frames(r.delay);
        v.hold = frames(r.hold, r.holdTrack);
        v.decay = frames(r.decay, r.decayTrack);
        v.remain = std::max(1, frames(a));
        v.attackInc = 1.f / v.remain;
        v.decayMul = v.decay ? std::exp(-6.907755f / v.decay) : 0;
        float release = std::max(.001f, r.release * param[Release] * .01f);
        v.releaseMul = std::exp(-9.21034f / std::max(1, frames(release)));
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
        if (e.note_id < 0 && e.key < 0 && e.channel < 0)
        {
            cursor = 0;
            std::fill_n(round, 128, 0);
            if (choke)
            {
                reset();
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
            if (v.region->loop == Once || v.stage == ReleaseLevel)
                continue;
            if (v.delay || v.env == 0)
            {
                stop(j);
                continue;
            }
            v.stage = ReleaseLevel;
            v.remain = INT32_MAX;
            if (v.region->loop == Sustain)
                v.looping = false;
        }
    }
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
                tune(v, x);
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
template <bool Stereo, bool Direct> bool mix(Voice& v, float* left, float* right, int n, float glide)
{
    const auto& level = v.sample->levels[v.level];
    const float *l = level.left.data(), *r = level.right.data();
    const auto& z = *v.region;
    const int64_t stop = one * (v.looping ? z.loopEnd : z.end);
    const int64_t begin = one * z.offset;
    const int64_t period = one * (z.loopEnd - z.loopStart);
    const auto table = kernels[v.band];
    const float sustain = z.sustain;
    int start = std::min(n, v.delay);
    v.delay -= start;
#ifndef PALETTE_REFERENCE
    // Single-stage sustains away from the loop seam: four independent
    // channels per NEON vector on unity reads, contiguous 24-tap loads otherwise.
    // Stay bit-identical to the general path including the filter's history.
    if (start == 0 && v.stage == SustainLevel && v.cut == 1 && v.cutTarget == 1 && v.runGain == v.force && !v.drive &&
        !v.reverse && v.remain > n && v.life > n && n > 1 && n <= 64)
    {
        int first = int(v.phase >> (32 + v.level));
        int64_t finalPhase = v.phase + int64_t(n) * v.step;
        int last = int(finalPhase >> (32 + v.level));
        if (finalPhase < stop &&
            (Direct || (first >= (v.wrapped ? v.loopStart : 0) + 11 && last + 12 < (v.looping ? v.loopEnd : v.end))))
        {
            const float al = v.env * v.runGain * v.left, ar = v.env * v.runGain * v.right;
            int64_t cursor = v.phase;
            float a = 0, b = 0;
            for (int i = 0; i < n; i++)
            {
                if constexpr (Direct)
                {
                    a = l[first + i];
                    if constexpr (Stereo)
                        b = r[first + i];
                }
                else
                {
                    uint64_t q = uint64_t(cursor) >> v.level;
                    auto k = table[uint32_t(q) >> 22];
                    int pos = int(q >> 32) - 11;
                    a = dot(l + pos, k);
                    if constexpr (Stereo)
                        b = dot(r + pos, k);
                }
                if constexpr (!Stereo)
                    b = a;
                left[i] += al * a;
                right[i] += ar * b;
                cursor += v.step;
            }
            v.lastL = al * a;
            v.lastR = ar * b;
            v.lpL = a;
            if constexpr (Stereo)
                v.lpR = b;
            v.phase = finalPhase;
            v.life -= n;
            v.remain -= n;
            return true;
        }
    }
#endif
    for (int i = start; i < n; i++)
    {
        uint64_t pos = uint64_t(v.phase) >> v.level;
        int x = int(pos >> 32);
        float a, b = 0;
        if constexpr (Direct)
        {
            a = l[x];
            if constexpr (Stereo)
                b = r[x];
        }
        else
        {
            auto k = table[(uint32_t(pos) >> 22)];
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
            v.env = sustain + (v.env - sustain) * v.decayMul;
        else if (v.stage == ReleaseLevel)
            v.env *= v.releaseMul;
        if (v.drive)
        {
            a = saturated(a * (1 + v.drive));
            if constexpr (Stereo)
                b = saturated(b * (1 + v.drive));
        }
        v.cut += (v.cutTarget - v.cut) * glide;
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
        v.runGain += (v.force - v.runGain) * glide;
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
        if (v.stage == ReleaseLevel && v.env < .0001f)
            return false;
        if (!--v.remain && !next(v))
            return false;
        if (v.reverse)
        {
            v.phase -= v.step;
            if (v.phase < begin)
                return false;
        }
        else
        {
            v.phase += v.step;
            if (v.phase >= stop)
            {
                if (!v.looping)
                    return false;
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
} // namespace
void Engine::render(float* l, float* r, int n)
{
    if (n <= 0)
        return;
    newFrame = true;
    std::fill_n(l, n, 0);
    std::fill_n(r, n, 0);
    int live = 0;
    for (int i = 0; i < active; i++)
    {
        auto& v = voice[i];
        bool stereo = !v.sample->levels.front().right.empty();
        bool keep = stereo ? (v.direct ? mix<true, true>(v, l, r, n, glide) : mix<true, false>(v, l, r, n, glide))
                           : (v.direct ? mix<false, true>(v, l, r, n, glide) : mix<false, false>(v, l, r, n, glide));
        if (keep)
        {
            if (i != live)
                voice[live] = v;
            live++;
        }
    }
    active = live;
#ifndef PALETTE_REFERENCE
    if (level == levelTarget && tailL == 0 && tailR == 0)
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
        level += glide * (levelTarget - level);
        l[i] = std::clamp((l[i] + tailL) * level, -1.f, 1.f);
        r[i] = std::clamp((r[i] + tailR) * level, -1.f, 1.f);
        tailL *= .86f;
        tailR *= .86f;
        if (std::abs(tailL) < 1.e-7f)
            tailL = 0;
        if (std::abs(tailR) < 1.e-7f)
            tailR = 0;
    }
}
} // namespace palette
