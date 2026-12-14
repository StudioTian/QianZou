#pragma once
#include "TiaoPingQi.h"
#include "RenderMedia.h"
#include <optional>
namespace qianzou {
struct ProjectTrack {
    String name, family, colour, path, original, mediaHash;
    int channels = 1, note = 0;
    bool midi = false, mute = false,copy=false;
    double gain = 1, pan = 0;
    std::vector<Clip> clips;
    std::vector<GainPoint> envelope;
    var events;
    StringArray monoPaths;
    double mediaStart = 0, mediaDuration = 0;
    var devices;
};
struct Project {
    File folder;
    String title, key;
    int rate, bits, numerator, denominator;
    double duration, master;
    std::vector<ProjectTrack> tracks;
    std::vector<std::pair<double, double>> tempos;
    std::vector<Part> markers;
    double beats(double seconds) const;
    std::optional<int> fifths() const;
};
Project makeProject(const File &, const juce::Array<var> &rows, const var &music, const var &mix, int rate,
                    int bits, double length, double pad, const String &quChuJingYinMode, bool split);
std::vector<GainPoint> clipEnvelope(const ProjectTrack &, const Clip &);
void writeDawProject(const File &, const Project &);
void writeLiveSet(const File &, const Project &);
void writeTrackArchive(const File &, const Project &);
void writeProjectMidi(const File &, const Project &);
void writeAaf(const File &, const Project &);
} // namespace qianzou
