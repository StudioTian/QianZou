#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <cstddef>
#include <initializer_list>
#include <utility>
#include <juce_cryptography/juce_cryptography.h>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace qianzou {
using juce::File;
using juce::String;
using juce::StringArray;
using juce::var;
using Aliases = std::map<String, String>;
using Cancel = std::function<bool()>;
using ItemProgress = std::function<void(int, int, const String &)>;
enum AnalysisStage { extracting, measuring, instruments, vocals, relations, alignment, planningTracks, stageCount };
using StageProgress = std::function<void(AnalysisStage, int, int, const String &)>;
inline String operator""_js(const char *text, std::size_t) { return String(juce::CharPointer_UTF8(text)); }
// Early builds persisted UTF-8 bytes as individual characters in type names and warning keys.
inline String legacyLabel(const String &label) { return String(juce::CharPointer_ASCII(label.toRawUTF8())); }
inline constexpr int ANALYSIS_VERSION = 9;
inline constexpr double silenceDb = -160.0;
inline double powerDb(double p) { return p > 1.0e-16 ? 10.0 * std::log10(p) : silenceDb; }
inline var object() { return new juce::DynamicObject(); }
inline void put(var &v, const juce::Identifier &key, var value) {
    v.getDynamicObject()->setProperty(key, std::move(value));
}
inline var copyObject(const var &source) {
    auto copy = object();
    if (auto *src = source.getDynamicObject())
        copy.getDynamicObject()->getProperties() = src->getProperties();
    return copy;
}
String fileId(const File &);
// base is the upper-cased name part before the first '.'.
bool windowsDevice(const String &base);
bool saveJson(const File &, const var &);

struct Settings {
    File home, cache, library, lastSession, sevenZip;
    String theme = "Ink", language = "en", columns;
    std::map<String,String> familyColours;
    int maxDepth = 4;
    bool summary = true;
    String humMethod = "subtract";
    String dcMode = "auto";
    int hpfOrder = 4;
    double maxBoost = 24;
    double panLaw = -3, vuZero = -18;
    int vuMs = 300, mixRate = 0, mixBits = 0, mp3Kbps = 320;
    File lame;
    Aliases aliases;
    static Settings load(File home = File::getSpecialLocation(File::userHomeDirectory).getChildFile(".qianzou"));
    bool save() const;
};
struct Session {
    File source;
    bool archive = false;
    String error;
    StringArray tracks, references, notes;
    std::map<String, String> unreadable;
    File trackRoot;
    var musicalAnalysis;
    String alias, alternative, decisionId, copyOf;
    String title(bool includeExtension = false) const;
};
std::vector<Session> scanLibrary(const File &, const Settings &, const Cancel &cancel = {});
File extractionFolder(const File &, const Settings &);
// With pendingExtraction, only list files and report missing archive members. Audio is opened during Analyze.
juce::Result prepare(Session &, const Settings &, const Cancel &cancel = {}, StringArray *pendingExtraction = nullptr,
                     const ItemProgress &extracted = {});

struct Type {
    String name, family, words;
    StringArray versions;
};
const std::vector<Type> &types();
int findType(const String &name);
struct Classification {
    int type = 0;
    String version, reason;
    double confidence = 0;
    String label() const;
};
StringArray tokens(String name);
String normaliseAlias(const String&);
Classification classify(const String &, const Aliases & = {});
String cleanName(const String &);
String autoName(const String &, const Classification &);

// Analysis objects contain only JSON types, so disk and freshly measured tracks share one representation.
var cachedAnalysis(const File &, const File &cache, String *error = nullptr);
var cacheAnalysisError(const File &, const File &cache, const String &error, juce::int64 size, juce::int64 mtime);
var analyse(const File &, const File &cache, const Cancel &cancel = {});
struct Warning {
    String name, action, detail;
    enum Severity { grey, amber, red } severity;
    bool selectable = false, checked = false;
};
struct Track {
    String name;
    var data;
    Classification classification;
    std::vector<Warning> warnings;
    bool enabled = true, hunYinQi = false, hidden = false, removed = false;
    int outputNumber = 0, stripClips = -1;
    String output, handName, partner;
    String joinedTo, sourceGroup;
    var plan;
    String parent, copyTag, heardVersion;
    bool fxCopy=false, stereoCopy=false, learnableType=false;
    String sourceName() const { return parent.isEmpty() ? name : parent; }
};
String microphoneGroup(const Track&);
struct Review {
    std::vector<Track> tracks;
    var mix, music, cuHun;
    std::vector<Warning> warnings;
};
Review review(const Session &, const std::map<String, var> &, const Aliases &, const var &state,
              const ItemProgress &classified = {});
File stateFile(const Settings &, const Session &);
bool saveState(const File&,const var&);
var readState(const Settings &, const Session &);
bool saveWorkflow(const Settings &,const var &baseOptions,const var &editedOptions);
void setTrackType(var &state, const Track &, int type, const String &version);
bool saveDecisions(const File &stateFile, var &state, const String &track,
                   std::initializer_list<std::pair<juce::Identifier, var>> changes, const String &partner = {});

struct Progress {
    int step = 0, finished = 0, total = 0;
    std::array<double, stageCount> seconds{};
    std::array<int, stageCount> completed{}, totals{};
    bool canCancel() const { return !done && step < planningTracks; }
    String current, error;
    bool done = false, cancelled = false;
};
class AnalysisJob {
  public:
    AnalysisJob(Session, Settings, var state);
    ~AnalysisJob();
    void cancel();
    Progress progress() const;
    // Results become immutable when progress().done is true.
    Session session;
    std::map<String, var> measurements;
    Review result;

  private:
    mutable std::mutex mutex;
    Progress status;
    double since = 0;
    std::atomic<bool> stopping{false};
    std::thread worker;
};
} // namespace qianzou
