#pragma once
#include <atomic>
#include "core/HunYinQi.h"
#include <juce_audio_devices/juce_audio_devices.h>

namespace qianzou::ui {
struct MonitorSettings {
    bool after = true, yinLiangPiPei = true, mono = false, ref = false, loop = true;
    int boost = 0;
    double refGain = 1;
};
class HunYinQiPlayer final : private juce::AudioIODeviceCallback {
  public:
    struct Bar {
        float peak = 0, rms = 0;
    };
    using DeviceFactory = std::function<std::unique_ptr<juce::AudioDeviceManager>()>;
    explicit HunYinQiPlayer(DeviceFactory = [] { return std::make_unique<juce::AudioDeviceManager>(); });
    ~HunYinQiPlayer() override;
    void update(std::shared_ptr<const HunYinQiSection>, const HunYinQiDesk &, double panLaw, MonitorSettings);
    void updateMatches(std::shared_ptr<const HunYinQiSection>);
    void updateChannels(std::shared_ptr<const HunYinQiSection>, const HunYinQiDesk &, const std::set<int> &,
                        bool hasSolo, double panLaw, MonitorSettings);
    juce::Result play();
    void stop();
    void seek(double seconds);
    bool playing() const { return running; }
    double position() const { return clock; }
    void tick(double elapsed, int ballistics);
    void resetMeter();
    void setVisibleStrips(int first, int end, int split);
    HunYinQiMeter::Reading meter;
    std::map<String, std::array<Bar, 2>> bars;

  private:
    friend class SnapshotCapture;
    friend class MixerStress;
    struct Route {
        int index = -1;
        double l = 1, r = 1, fader = 1;
        bool solo = false;
        double yinLiangPiPei = 1;
    };
    struct Readout {
        std::array<std::atomic<float>, 2> pk{}, rms{};
    };
    struct Routing {
        std::vector<int> routeAtStrip;
        StringArray names;
        std::vector<std::shared_ptr<Readout>> meters;
    };
    struct Scene {
        static constexpr size_t pageSize = 32;
        using Page = std::array<Route, pageSize>;
        std::shared_ptr<const HunYinQiSection> section;
        std::shared_ptr<const Routing> routing;
        std::vector<std::shared_ptr<Page>> channels;
        int selected = -1;
        bool hasSolo = false;
        MonitorSettings controls;
        double master = 1;
    };
    struct Frame {
        Stereo monitor, master;
        double preSquared = 0;
    };
    struct RenderTrace {
        uintptr_t lastBlock = 0;
        size_t lastPage = SIZE_MAX;
        int acquired = 0, pageChanges = 0;
        size_t routeVisits = 0, wetRouteVisits = 0, laneVisits = 0;
    };
    // Set and consumed only on the offline device thread.
    RenderTrace *renderTrace = nullptr;
    template <typename Counter = std::nullptr_t>
    int render(const Scene &, double seconds, Frame *, int count, bool meters, Counter counter = nullptr);
    void collectScenes();
    void publish(std::shared_ptr<const Scene>);
    std::shared_ptr<const Scene> newest;
    std::vector<std::shared_ptr<const Scene>> retired;
    std::atomic<const Scene *> next{nullptr}, pinnedActive{nullptr}, pinnedPrevious{nullptr};
    const Scene *active = nullptr, *previous = nullptr;
    std::atomic<unsigned> callbackEpoch{0};
    std::atomic<int> firstStrip{0}, endStrip{INT_MAX}, rowSplit{INT_MAX};
    double blend = 1, cursor = 0, cursorOrigin = 0, oldCursor = 0;
    int64_t emittedFrames = 0;
    std::atomic<double> clock{0}, requested{-1};
    std::atomic<bool> running{false};
    DeviceFactory makeDevices;
    std::unique_ptr<juce::AudioDeviceManager> devices;
    static constexpr int capacity = 32768;
    juce::AbstractFifo fifo{capacity};
    std::unique_ptr<Frame[]> history = std::make_unique<Frame[]>(capacity);
    double deviceRate = 48000;
    HunYinQiMeter accumulator;
    std::atomic<double> liveRate{48000};
    double meterRate = 48000;
    void prepareToPlay(int, double rate) {
        cursorOrigin = cursor;
        emittedFrames = 0;
        liveRate = deviceRate = rate;
    }
    void audioDeviceAboutToStart(juce::AudioIODevice *device) override {
        prepareToPlay(device->getCurrentBufferSizeSamples(), device->getCurrentSampleRate());
    }
    void audioDeviceStopped() override { stop(); }
    void audioDeviceIOCallbackWithContext(const float *const *, int, float *const *, int, int,
                                          const juce::AudioIODeviceCallbackContext &) override;
    void getNextAudioBlock(const juce::AudioSourceChannelInfo &);
};
} // namespace qianzou::ui
