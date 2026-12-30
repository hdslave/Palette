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
constexpr size_t maxPCM = 48 * 1024 * 1024;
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
    vector<Level> levels;
};
struct Region
{
    int sample = 0, lo = 0, hi = 127, lv = 0, hv = 127, root = 60, fixed = -1, velocity = -1;
    int offset = 0, end = 0, loopStart = 0, loopEnd = 0;
    Loop loop = Dry;
    int group = 0, offBy = 0, round = 1, position = 1;
    int fadeInLo = 0, fadeInHi = 0, fadeOutLo = 127, fadeOutHi = 127;
    float tune = 0, keytrack = 100, gain = 1, pan = 0, veltrack = 1;
    float delay = 0, attack = 0, hold = 0, decay = 0, sustain = 1, release = .03f, cutoff = 0;
    float holdTrack = 0, decayTrack = 0;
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
struct Bank
{
    vector<Sample> samples;
    vector<Region> regions;
    std::array<vector<unsigned short>, 128> keys;
    vector<Patch> patches;
    int selected = 0, skipped = 0;
    size_t bytes = 0;
    void reservePCM(int frames, int channels);
    void prepare(double rate);
};
struct File;
std::unique_ptr<Bank> load(const string& path, int index, double rate);
string leaf(const string& path);
string directory(const string& path);
string ext(const string& path);
bool validPath(const string& path);
} // namespace palette
