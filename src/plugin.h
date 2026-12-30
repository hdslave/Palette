// See docs/LICENSE.txt
#pragma once
#include "engine.h"
#include "plugin_base.h"
#include <sixteen/sample-menu.h>
namespace palette
{
extern const clap_preset_discovery_factory_t discovery;
extern const char* const pigments[6];
extern const sixteen_plugin_screen_t screen;
class Palette final : public tpl::PluginBase
{
  public:
    explicit Palette(const clap_host_t* host);
    static Palette& self(const void* p) { return *static_cast<Palette*>(from(p)); }
    bool preset(const char* key);
    bool choose(string path, int index, bool recall = false, int step = 0);
    const char* remark() const;
    void mark();
    void paint(int step);
    enum Page
    {
        Main,
        Files,
        Programs,
        Guide,
        Notes,
        About
    };
    Page page = Main;
    unsigned savedSeq = 0;
    int savedSteps = -1, savedLit = -1;
    bool savedRun = false, stale = true;
    vector<uint32_t> pixels;
    bool wasMain = false;
    int lastBrush = -1, cachedBrush = -1;
    struct Item
    {
        string name;
        bool folder;
    };
    vector<Item> list;
    string root, path, folder, status;
    int card = 0, selected = 0, focus = 0, down = -1, downX = 0, downY = 0, width = 780, height = 285;
    const Bank* display = nullptr;
    double prepared = 0; // the sample rate display was made for
    // UI state only. Switching banks never changes a sound or marks the preset edited.
    bool expression = false;
    const clap_host_remote_controls_t* remote = nullptr;
    void openControls();
    void showControls(bool second);
    bool turn(int delta);
    bool action(int target);
    int hit(int x, int y) const;
    void files(const string&);
    const sixteen_host_sample_menu_t* hostFiles() const;
    int rows() const;
    uint32_t draw(const sixteen_screen_surface_t&, bool, sixteen_screen_rect_t*);
    static constexpr unsigned original = (1 << 3) | (4 << 6) | (2 << 12) | (3 << 18) | (5 << 21);
    std::atomic<unsigned> pattern{original};
    std::atomic<int> highlight{-1};
    std::atomic<bool> open{false};

  private:
    // Main fills the back slot, audio holds the front. The third is a
    // one-word mailbox. Only the main thread ever destroys a sample bank.
    std::unique_ptr<Bank> slots[3];
    int front = 0, back = 2;
    std::atomic<unsigned> mailbox{1};
    Engine engine;
    void collect() override;
    bool saveExtra(const clap_ostream_t*) const override;
    bool loadExtra(const uint8_t*, size_t) override;
    bool onActivate(double rate) override;
    void onReset() override;
    void onParamChanged(uint32_t, double) override;
    const void* onExtension(const char*) override;
    clap_process_status onProcess(const clap_process_t*) override;
};
} // namespace palette
