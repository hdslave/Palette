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
        int key, ch, id, played, level, band, delay, remain, hold, decay, life, stage;
        uint32_t serial;
        int64_t phase, step;
        float pitch, attackInc, decayMul, releaseMul, env, amp, pan;
        float left, right, lastL, lastR, lpL, lpR, cut, cutTarget, shade, drive;
        float force, vol, exprPan, press, runGain;
        int loopStart, loopEnd, start, end;
        bool reverse, looping, wrapped, direct;
    };
    float param[Count]{};
    uint32_t pattern = 0;
    double rate = 44100;
    const Bank* bank = nullptr;
    Voice voice[polyphony]{};
    int active = 0, cursor = 0, stroke = 0;
    uint32_t serial = 0, round[128]{};
    float bend[16]{}, pressure[16]{};
    float level = 0, levelTarget = 0, glide = 0, tailL = 0, tailR = 0;
    bool newFrame = true, playing = false;
    void reset();
    void control(int i, float x);
    void transport(const clap_event_transport_t* t);
    void event(const clap_event_header_t* h);
    void render(float* l, float* r, int n);
    bool awake() const { return active || tailL != 0 || tailR != 0; }

  private:
    void note(const clap_event_note_t& e);
    void stop(int i);
    void tune(Voice& v, float semis);
    void expression(Voice& v);
};
} // namespace palette
