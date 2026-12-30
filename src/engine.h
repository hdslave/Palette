// See docs/LICENSE.txt
#pragma once
#include "bank.h"
#include <clap/clap.h>

namespace palette
{
enum Param
{
    Brush,
    Depth,
    Seq,
    Length,
    Start,
    Volume,
    Attack,
    Release,
    Tone,
    Velocity,
    Pressure,
    Transpose,
    Count
};
enum Pigment
{
    White,
    Red,
    Gold,
    Green,
    Blue,
    Violet
};
constexpr int polyphony = 16;
struct Engine
{
    struct Voice
    {
        const Region* region = nullptr;
        const Sample* sample = nullptr;
        // The region's settings after this note's velocity and key.
        Tones own;
        int key, ch, id, played, level, band, delay, remain, hold, decay, life, stage, settle;
        // Set once the sample has run out: how many frames of the block were left.
        int rest = -1;
        uint32_t serial;
        int64_t phase, step;
        float pitch, attackInc, decayMul, releaseMul, env, amp, pan;
        float left, right, lastL, lastR, lpL, lpR, cut, cutTarget, shade, drive;
        float force, vol, exprPan, press, runGain, floor;
        int loopStart, loopEnd, start, end;
        bool reverse, looping, wrapped, direct;
        // The region's filter, and what its envelopes and LFOs do to pitch, filter and level every few samples.
        bool filter, moving, held;
        int age, releasedAt;
        double speed;
        float warp, swell, fc;
        float shape[2][6], from[2];
        float b0, a1, a2, b0Step, a1Step, a2Step, mid, last, s1L, s2L, s1R, s2R;
    };
    float param[Count]{};
    uint32_t pattern = 0;
    double rate = 44100;
    const Bank* bank = nullptr;
    Voice voice[polyphony]{};
    int active = 0, cursor = 0, stroke = 0;
    uint32_t serial = 0, dice = 0;
    // How many notes each set of regions has had, and the last of them.
    struct Turn
    {
        uint32_t strike, count;
    } turns[maxRegions]{};
    float bend[16]{}, pressure[16]{}, wheel[16]{};
    bool pedal[16]{};
    float level = 0, levelTarget = 0, glide = 0, tailL = 0, tailR = 0, tailMul = 0;
    int levelSettle = 0;
    // Notes that begin together are one stroke: a chord is never struck in one instant.
    int since = 0;
    std::array<bool, 128> struck{};
    std::array<int, 8> chosen{};
    bool playing = false;
    clap_beattime position = 0;
    void reset();
    // Takes over another set of samples. What still sounds fades out, and the hands stay where they are.
    void adopt(const Bank* next);
    void control(int i, float x);
    void transport(const clap_event_transport_t* t);
    void event(const clap_event_header_t* h);
    void render(float* l, float* r, int n);
    bool awake() const { return active || tailL != 0 || tailR != 0; }

  private:
    void rewind();
    void silence();
    int settling() const { return int(.045 * rate); }
    void note(const clap_event_note_t& e);
    int follow(Voice& v, int velocity);
    void stop(int i);
    void release(int i);
    void midi(const clap_event_midi_t& e);
    void bent(Voice& v, float semis);
    void tune(Voice& v);
    void loudness(Voice& v);
    float contour(const Voice& v, int i, float at) const;
    void modulate(Voice& v, bool first);
    void expression(Voice& v);
};
} // namespace palette
