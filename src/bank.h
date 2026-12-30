// See docs/LICENSE.txt
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace palette
{
using std::string;
using std::vector;
constexpr int taps = 24, phases = 1024, bands = 17;
constexpr size_t maxPCM = 48 * 1024 * 1024, maxRegions = 4096;
enum Loop
{
    Dry,
    Once,
    Sustain,
    Continuous
};
struct Level
{
    vector<float> left, right;
    // A zero-padded prefix for interpolated reads straddling the first frame.
    static constexpr int prefixFrames = taps + 11;
    vector<float> prefix;
};
struct Sample
{
    int rate = 44100, begin = 0, end = 0;
    // The note a WAV says it was recorded at, or -1, and the cents to correct it by.
    int root = -1;
    float fine = 0;
    vector<Level> levels;
};
// Moves pitch and filter over a note: straight lines, in seconds, from 0 up to 1 and on to the sustain level.
struct Envelope
{
    float delay = 0, attack = 0, hold = 0, decay = 0, sustain = 1, release = 0;
    float holdTrack = 0, decayTrack = 0;
    float toPitch = 0, toFilter = 0; // cents at its top
    bool used() const { return toPitch != 0 || toFilter != 0; }
};
// A triangle wave that starts over with each note.
struct Lfo
{
    float delay = 0, fade = 0, rate = 0;
    float toPitch = 0, toFilter = 0, toVolume = 0; // cents, cents and dB either way
    bool used() const { return toPitch != 0 || toFilter != 0 || toVolume != 0; }
};
enum Filter
{
    Open,
    LowPass,
    HighPass,
    BandPass,
    LowPass1,
    HighPass1
};
// What the velocity and the key of a note may move. Each voice keeps its own.
struct Tones
{
    float tune = 0, gain = 1, pan = 0;
    float delay = 0, attack = 0, hold = 0, decay = 0, sustain = 1, release = .03f;
    float holdTrack = 0, decayTrack = 0;
    // The cutoff in cents above 8.176 Hz and the peak there in dB.
    float cutoff = 13500, resonance = 0, filterGain = 1, filterWidth = 1.4142136f;
    Envelope env[2];
    Lfo lfo[3];
};
// One line of a SoundFont's own table: this much more of a setting, along a curve of the velocity or the key.
struct Modulator
{
    uint16_t source = 0, scale = 0;
    uint8_t target = 0;
    bool absolute = false;
    float amount = 0;
};
struct Region : Tones
{
    int sample = 0, lo = 0, hi = 127, lv = 0, hv = 127, root = 60, fixed = -1, velocity = -1;
    int offset = 0, end = 0, loopStart = 0, loopEnd = 0;
    Loop loop = Dry;
    // Plays on every round-th of the notes that its set counts.
    int group = 0, offBy = 0, round = 1, position = 1, set = 0;
    int fadeInLo = 0, fadeInHi = 0, fadeOutLo = 127, fadeOutHi = 127;
    float keytrack = 100, veltrack = 1;
    Filter filter = Open;
    // What a full velocity and each key add to the cutoff, in cents.
    float filterVelocity = 0, filterKey = 0;
    int filterCenter = 60;
    vector<Modulator> modulators;
    // SoundFont envelopes fall in decibels: 100 dB over the given time, down to the sustain level.
    bool decibels = false;
    // Plays when the note's draw lands in here, and when its key switch is the one pressed last.
    float randLo = 0, randHi = 1;
    int switches = -1, switchKey = -1;
    // One 48-frame wrap window per channel at the original sample rate.
    vector<float> seam;
};
struct Study
{
    const char *name, *key;
};
extern const Study studies[6];
struct Patch
{
    string name;
    int bank = 0, number = 0;
};
// Keys that choose an articulation and make no sound of their own.
struct Switches
{
    int lo = 0, hi = 127, first = -1;
    std::array<bool, 128> used{};
};
struct Bank
{
    vector<Sample> samples;
    vector<Region> regions;
    std::array<vector<unsigned short>, 128> keys;
    vector<Patch> patches;
    vector<Switches> switches;
    // How many sets of regions take turns.
    int sets = 0;
    // Opcodes nobody here follows, and zones, regions or samples that had to be left out.
    int selected = 0, skipped = 0, lost = 0;
    size_t bytes = 0;
    void reservePCM(int frames, int channels);
    void prepare(double rate);
    void takeTurns();
};
struct File;
// With a step, a SoundFont program that cannot play makes way for the next one in that direction.
std::unique_ptr<Bank> load(const string& path, int index, double rate, int step = 0);
string leaf(const string& path);
string directory(const string& path);
string ext(const string& path);
bool validPath(const string& path);
} // namespace palette
