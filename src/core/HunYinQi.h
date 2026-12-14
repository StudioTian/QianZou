#pragma once
#include "Music.h"
#include <cstddef>
#include <memory>
#include <optional>
#include <utility>
#include <vector>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <set>

namespace qianzou {
constexpr double faderFloor = -80, faderTop = 12;
double faderPosition(double db);
double faderDb(double position);
double faderGain(double db);
std::pair<double, double> panGains(double pan, double law);
struct Stretch {
    double start = 0, length = 0;
};
Stretch clampStretch(Stretch, double duration, double bpm = 0);
Stretch proposeStretch(const std::vector<double> &envelope, double duration, double bpm = 0);
Stretch clampStretch(Stretch, double duration, BeatGrid);
Stretch proposeStretch(const std::vector<double> &, double duration, BeatGrid);
struct Part {
    double at = 0;
    String name, id;
};
struct HunYinQiChannel {
    String id, type, family, tape, link;
    double db = -35, pan = 0;
    bool copy=false,panLocked=false;
    bool moved = false, panEdited = false, solo = false, mute = false, needsStart = false;
    String output;
};
struct HunYinQiDesk {
    std::vector<HunYinQiChannel> channels;
    std::vector<Part> parts;
    std::set<int> picked;
    int primary = -1, anchor = -1, chainAnchor = -1;
    bool started = false;
    double master = 0, duration = 0, bpm = 0;
    Stretch stretch;
    String reference;
    std::vector<double> overview;
    var prior, initialMarkers, markerBasis;
    BeatGrid grid;
    double renderLeadIn = 0;
    HunYinQiDesk(const Review &, const var &saved, double tempo = 0,
                 std::optional<std::vector<double>> retainedOverview = std::nullopt);
    void startFaders(const std::map<String, double> &levels);
    void select(int, bool ctrl = false, bool shift = false, bool passSolo = true);
    std::set<int> moveFader(int, double delta, bool alt = false, size_t *linkVisits = nullptr);
    void link(int, bool range = false);
    void listen(int, bool solo);
    bool audible(int) const;
    Stretch stretchAt(double) const;
    int addPart(double, String name = {}, bool free = false);
    void movePart(int, double, bool free = false);
    var save() const;
};
struct StemAudio {
    String id;
    Audio after;
    std::vector<Clip> clips;
    String notice;
    double monoChange=0;
};
std::vector<StemAudio> renderMixGroup(const Session &, const Review &, const Track &, const Settings &, int rate,
                                      const Cancel &);
struct HunYinQiStem {
    String id;
    Audio before, after;
    std::vector<Clip> clips;
    bool silentAfter = false;
};
struct HunYinQiBlock {
    std::vector<HunYinQiStem> stems;
    Audio reference;
    double start = 0, rate = 0;
    size_t frames = 0;
};
class MixerPages {
  public:
    using Reader = std::function<std::shared_ptr<const HunYinQiBlock>(size_t start, size_t frames)>;
    struct Offline {
        std::function<Audio(size_t route, size_t start, size_t frames, bool after)> stem;
        std::function<Audio(size_t start, size_t frames)> reference;
    };
    static std::shared_ptr<MixerPages> stream(size_t pageFrames, size_t total, Reader, Offline = {},
                                              size_t startupFrames = 0, size_t startupBytes = 576u << 20);
    const Offline offline;
    std::shared_ptr<const HunYinQiBlock> firstBlock() const;
    void refresh();
    ~MixerPages();
    std::shared_ptr<const HunYinQiBlock> read(size_t index) const;
    const HunYinQiBlock *acquire(size_t index, int &slot, bool prefetch = true) noexcept;
    void release(int slot) noexcept;
    bool failed() const;
    const size_t pageFrames, requestedStartupFrames;

  private:
    MixerPages(size_t frames, size_t total, Reader, Offline, size_t startupFrames, size_t startupBytes);
    struct Data;
    std::unique_ptr<Data> data;
};
struct HunYinQiSection {
    size_t readBytesPerSource = 0;
    int dspWorkers = 0;
    std::shared_ptr<MixerPages> pages;
    std::set<String> processed;
    std::map<String, std::shared_ptr<const std::vector<Clip>>> clips;
    const std::vector<Clip> &clipsFor(const String &id) const {
        static const std::vector<Clip> empty;
        auto it = clips.find(id);
        return it == clips.end() ? empty : *it->second;
    }
    bool preparingAfter = false;
    File reference;
    std::vector<double> matchesByRoute;
    String referenceInfo,xiaoGuoQiChuanJieNotice;
    std::vector<double> renderedOverview;
    Stretch stretch;
    int rate = 0;
    size_t ready = 0;
    bool complete() const { return ready > 0 && !preparingAfter && ready >= size_t(std::llround(stretch.length * rate)); }
    bool canStart(bool fadersReady) const { return ready > 0 && (fadersReady || complete()); }
    std::vector<std::shared_ptr<const HunYinQiBlock>> blocks;
    std::map<String, double> levels, matches,monoChanges;
};
using SectionUpdate = std::function<void(std::shared_ptr<const HunYinQiSection>)>;
std::shared_ptr<const HunYinQiSection>
prepareSection(const Session &, const Review &, const HunYinQiDesk &, const Settings &, int rate, Stretch,
               const SectionUpdate &publish = {}, const Cancel &cancel = {},
               std::function<void(bool)> memoryNotice = {}, const std::function<void(int)> &channelsPrepared = {},
               bool live = false, const std::function<StringArray()> &priority = {},
               int cpus = juce::SystemStats::getNumCpus(), uint64_t groupBudget = 1024ull << 20,
               const std::function<void(const String &, uint64_t)> &onClaim = {});
std::vector<double> songOverview(const Session &, const Review &, const Cancel & = {});
int mixSampleRate(const Review &);
File referenceFile(const Session &, const Review &, const HunYinQiDesk &);
struct Stereo {
    double l = 0, r = 0;
};
Stereo panSample(const Audio &, size_t, double left, double right);
Audio mixSection(const HunYinQiSection &, const HunYinQiDesk &, double law, bool after = true, bool yinLiangPiPei = false, const Cancel &cancel = {});
double referenceMatch(const HunYinQiSection&,HunYinQiDesk,double law, const Cancel &cancel = {});
void trimMix(Audio &, int rate);
enum class OverDecision { lower, asIs, cancel };
double exportGain(double truePeak, OverDecision);
String exportDescription(String format, int bits, int rate, int kbps);
File exportMix(const Audio &, int sourceRate, const File &folder, const String &name, String format, int bits,
               int rate, const Settings &, double gain, const Cancel &cancel = {});
class HunYinQiMeter {
  public:
    explicit HunYinQiMeter(double rate = 48000);
    ~HunYinQiMeter();
    void reset(double rate);
    void setBallistics(int milliseconds);
    void push(double left, double right, double preFaderPower = 0);
    void pushLoudness(const Audio &);
    void decay(double seconds);
    struct Reading {
        double integrated = silenceDb, shortTerm = silenceDb, rms = silenceDb, peak = silenceDb,
               truePeak = silenceDb, maximum = silenceDb, channelRms = silenceDb;
        double masterVu(double zeroDbfs) const { return rms - zeroDbfs; }
        double channelVu(double outLevel) const { return channelRms - (outLevel + 3.); }
    };
    Reading reading() const;

  private:
    struct Data;
    std::unique_ptr<Data> data;
};
} // namespace qianzou
