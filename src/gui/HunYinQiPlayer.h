#pragma once
#include "AudioSnapshot.h"
#include "core/HunYinQi.h"
#include <juce_audio_devices/juce_audio_devices.h>

namespace qianzou::ui {
struct MonitorSettings {
    bool after = true, yinLiangPiPei = true, mono = false, ref = false, loop = true;
    int boost = 0;
    double refGain = 1;
};
class HunYinQiPlayer final : private juce::AudioSource {
  public:
    struct Bar {
        float peak = 0, rms = 0;
    };
    HunYinQiPlayer();
    ~HunYinQiPlayer() override;
    void update(std::shared_ptr<const HunYinQiSection>, const HunYinQiDesk &, double panLaw, MonitorSettings);
    juce::Result play();
    void stop();
    void seek(double seconds);
    bool playing() const { return running; }
    double position() const { return clock; }
    void tick(double elapsed, int ballistics);
    void resetMeter();
    HunYinQiMeter::Reading meter;
    std::map<String, std::array<Bar, 2>> bars;

  private:
    friend class SnapshotCapture;
    struct Route {
        int index = -1;
        double l = 1, r = 1, fader = 1;
        bool selected = false;
        double yinLiangPiPei = 1;
    };
    struct Readout {
        std::array<std::atomic<float>, 2> pk{}, rms{};
    };
    struct Scene {
        std::shared_ptr<const HunYinQiSection> section;
        MonitorSettings controls;
        double master = 1;
        std::vector<Route> routes;
        StringArray names;
        std::vector<std::shared_ptr<Readout>> meters;
    };
    struct Frame {
        Stereo monitor, master;
        double preSquared = 0;
    };
    Frame sample(const Scene &, double seconds, bool meters);
    AudioSnapshot<Scene> next;
    std::shared_ptr<const Scene> active, previous;
    double blend = 1, cursor = 0, oldCursor = 0;
    std::atomic<double> clock{0}, requested{-1};
    std::atomic<bool> running{false};
    std::unique_ptr<juce::AudioDeviceManager> devices;
    juce::AudioSourcePlayer output;
    static constexpr int capacity = 32768;
    juce::AbstractFifo fifo{capacity};
    std::array<Frame, capacity> history{};
    double deviceRate = 48000;
    HunYinQiMeter accumulator;
    std::atomic<double> liveRate{48000};
    double meterRate = 48000;
    void prepareToPlay(int, double rate) override { liveRate = deviceRate = rate; }
    void releaseResources() override {}
    void getNextAudioBlock(const juce::AudioSourceChannelInfo &) override;
};
} // namespace qianzou::ui
