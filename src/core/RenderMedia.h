#pragma once
#include "HunYinQi.h"
#include <cstddef>
#include <vector>
#include <cstdint>
#include <functional>
namespace qianzou {
var clipListData(const std::vector<Clip> &);
struct DrumHit {
    int64_t frame;
    int velocity;
    bool doubtful = false;
};
std::vector<DrumHit> drumHits(const Audio &, double rate, const String &type);
int drumNote(const String &type, int tomIndex);
void writeDrumMidi(const File &, const std::vector<DrumHit> &, int note, double rate, size_t lead,
                   const BeatGrid &);
Audio tickAudio(size_t length, int rate, const std::vector<int64_t> &frames, bool spike);
bool relatedTempo(double measured, double proposed);
bool clickAvailable(const var &music);
BeatGrid renderGrid(const var &music);
size_t leadFrames(const var &, int rate, bool snap);
std::vector<int64_t> beatFrames(const var &, int rate, size_t length, size_t lead, bool snap);
struct RefTiming {
    double offset = 0;
    int agreed = 0, tested = 0;
    bool timestamped = false;
    String description() const;
}; // reference read time = session time + offset
RefTiming compareReference(const std::vector<double> &sum, const std::vector<double> &reference, double rate);
RefTiming referenceTiming(const Session &, const Review &, const Settings &, const File &, const Cancel & = {});
Audio alignedReference(const File &, int rate, size_t length, double offset);
Review cuHunTracks(const var &manifest, const Review &session);
HunYinQiDesk cuHunDesk(const Review &, const var &manifest, const var &saved);
var cuHunState(const HunYinQiDesk &);
bool cuHunLevelsChanged(const var &before, const var &after);
String renameCuHunChannel(HunYinQiDesk &, int index, String requested);
bool cuHunProjectsEdited(const File &, const var &manifest);
bool saveCuHun(const File &, const var &mix, bool sendLevels, String &error,
               const std::function<bool()> &saveSession = {}, const var &expectedManifest = {});
void prepareCuHunSection(const File &, const var &, const SectionUpdate &, const Cancel &,
                         std::function<void(bool)>, String referenceChoice = {}, const Settings * = nullptr);
int cuHunRowBreak(const std::vector<HunYinQiChannel> &);
File renderedFolder(const Session &, const var &state);
bool sendCuHun(const File &folder, const var &mix, String &error);
} // namespace qianzou
