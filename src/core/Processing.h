#pragma once
#include "Core.h"
#include <cstddef>
#include <vector>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>

namespace qianzou {
using Audio = std::vector<std::vector<double>>;
struct Clip {
    double start{}, end{}, fadeIn{}, fadeOut{}; // seconds on the session timeline
};
struct Levels {
    double rms = silenceDb, integrated = silenceDb, peak = silenceDb, momentary = silenceDb, shortMax = silenceDb,
           range = 0;
};
Levels measure(const Audio &, double rate, bool measureTruePeak = true);
struct Stage {
    const char *key, *label;
    bool bypassed = false;
};
inline constexpr Stage processingPath[]{{"format", "Common format, polarity and mono or pair"},
                                        {"hum", "Hum"},
                                        {"duiQi", "Align"},
                                        {"hpf", "HPF"},
                                        {"lpf", "LPF"},
                                        {"dc", "DC"},
                                        {"zaoYinMen", "Gate"},
                                        {"dengHuaQi", "EQ"},
                                        {"quChuJingYin", "Strip silence"},
                                        {"tiaoPingQi", "Leveler"},
                                        {"vocalDuiQi", "Vocal Align"},
                                        {"gain", "Input level"},
                                        {"ultrasonic", "Ultrasonic LPF"},
                                        {"xiaoFengQi", "Clipper"},
                                        {"kuanDu", "Width"},
                                        {"xiaoGuoQiChuanJie", "FX chain"},
                                        {"ceiling", "Final level"},
                                        {"wav", "WAV"}};
inline String stageName(const String &key) {
    if (key == "quLouYin") return "Bleed reduction";
    for (const auto &stage : processingPath)
        if (key == stage.key) return stage.label;
    return key;
}
StringArray factoryPresets();
StringArray nameFormats();
StringArray quChuJingYinPresets();
var quChuJingYinSettings(const String &name);
var presetData(const String &name);
var loadPreset(const Settings &, const String &name);
bool storePreset(const Settings &, const String &name, const var &);
void applyPlans(Review &, const Session &, const var &state, const ItemProgress &progress = {});
void nameOutputs(Review &, const Session &, const var &state);
String safeName(String);
String familyColour(const String &family);
inline var value(const var &op) { return op["value"]; }
inline bool enabled(const var &op) { return (bool)op["value"]["enabled"]; }
void overlayProperties(var &dest, const var &source);
void applyTrackPolarity(Audio &, const Track &, bool invertAtAlign = true);
Audio readAudio(const File &, double &rate);
Audio readAudioWindow(const File &, int rate, int64_t start, size_t frames);
Audio resample(const Audio &, double from, double to, const Cancel &cancel = {});
Audio resampleWindow(const Audio &, double from, double to, int64_t inputStart, int64_t outputStart, size_t frames,
                     const Cancel &cancel = {});
// References contain estimated bleed at the target microphone, already on its timeline.
void applyQuLouYin(Audio &target, const Audio &references, double amount);
void filter(Audio &, double rate, double hz, int slope, bool highPass, bool zeroPhase);
inline int filterSlope(const var &v, bool highPass, int hpfOrder) {
    if (int slope = v["slope"]; slope > 0) return slope;
    return v["option"].toString() == "B" ? (highPass ? 12 * hpfOrder : 36) : 12;
}
void subtractHum(Audio &, double rate, int mains, bool notch);
void applyZaoYinMen(Audio &, double rate, const var &params);
void applyDrumSidechain(Audio &, const Audio &key, double rate, double spill, double floorDb,
                        double rangeDb, bool snare, double releaseMs, const var &groupHits = {});
std::vector<Clip> quChuJingYinClips(const Audio &, double rate, const var &params);
void applyClips(Audio &, double rate, const std::vector<Clip> &);
std::map<String, int> stripClipCounts(const Session &, const Review &, const Settings &, int rate, const Cancel &);
String gainLink(const Track &);
struct Prepared {
    Audio audio;
    std::vector<Clip> clips;
};
Prepared prepareAudio(const Session &, const Track &, double rate, const Settings &, bool stopBeforeZaoYinMen = false,
                      const Cancel &cancel = {});
double requestedGain(const Audio &, double rate, const var &gain, double maxBoost);
struct XiaoFengQiReading;
struct XiaoGuoQiChuanJieResult;
Levels finishAudio(Audio &, double rate, double &gainDb, double ceiling, const var &xiaoFengQi = {},
                   XiaoFengQiReading *reading = nullptr, const Track *track = nullptr,
                   XiaoGuoQiChuanJieResult *fx = nullptr, const Cancel &cancel = {},
                   bool xiaoGuoQiChuanJieInputOnly = false);
Levels processOutput(Audio &, double rate, double gainDb, double ceiling, const var &xiaoFengQi,
                     XiaoFengQiReading *, const Track *, XiaoGuoQiChuanJieResult *, const Cancel &, bool inputOnly);
double finalLevelTrim(const Levels &, const Track *, double ceiling);
Levels applyFinalLevel(Audio &, double rate, double trim, const Levels &before,
                       const std::function<void(const Audio &)> &samplesReady = {});
void writeWaveHeader(juce::OutputStream &, const juce::MemoryOutputStream &chunks, uint64_t dataBytes,
                     uint64_t frames);
struct RenderOptions {
    File destination;
    int rate = 0, bits = 32;
    String quChuJingYinMode = "Clips";
    bool onlyChanged = true, reaper = true;
    bool dawProject=true, cubase=true, liveSet=false, aaf=false, protectEdits=true;
#if JUCE_MAC
    bool logic = true;
#else
    bool logic = false;
#endif
    double panLaw = -3;
    bool snapToGrid = false, drumMidi=true, spikes=false, click=false, levelEnvelope=true;
    std::optional<bool> splitParts;
    bool forceSerial = false;
    bool originals = false, liveChains = false;
    bool htmlReport = true;
};
struct RenderResult {
    File folder;
    int written = 0, skipped = 0;
    StringArray xiaoGuoQiChuanJieNotices;
};
RenderResult renderSession(const Session &, const Review &, const Settings &, const RenderOptions &,
                           std::function<void(double)> progress = {}, const Cancel &cancel = {});
struct Audition {
    String notice;
    Audio before, after;
    double rate = 0, start = 0, yinLiangPiPeiGain = 1;
    bool matchBefore = false;
};
struct AuditionStream {
    std::function<double()> position;
    std::function<void(Audition)> publish;
};
Audition preview(const Session &, const Review &, const Track &, const Settings &, double seconds = 12,
                 int outputRate = 0, double from = -1., bool wholeTrack = false, const Cancel &cancel = {},
                 const AuditionStream *stream = nullptr);
} // namespace qianzou
