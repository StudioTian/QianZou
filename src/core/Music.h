#pragma once
#include "Processing.h"
#include <vector>
#include <array>
#include <map>

namespace qianzou {
struct BeatGrid {
    double bpm = 0, downbeat = 0;
    int numerator = 4, denominator = 4;
    double bar() const { return bpm > 0 ? 240.0 * numerator / (denominator * bpm) : 0; }
    std::map<double, double> changes;
    double atBar(double index) const;
    double barAt(double seconds) const;
    double nearest(double time) const;
    double leadIn() const;
};
BeatGrid beatGrid(const var &music, bool includeVariable = false);
var sessionMarkers(const var &music, const var &mix);
var readDocuments(const Session &);
String documentSignature(const Session &);
bool musicInputsChanged(const Session &, const Review &);
String documentText(const File &);
var parseNotes(String);
var musicalDecisions(const var &analysis, const var &state);
String keyLetters(String key);
var detectPulse(const std::vector<double> &onsets, double hop);
String musicalKey(const std::array<double, 12> &chroma, const std::array<double, 12> &bass, double &confidence);
var findSections(const std::vector<std::vector<double>> &features, double hop, BeatGrid);
bool analyseMusic(Session &, Review &, const Settings &, const var &state, const Cancel &cancel = {},
                  bool cacheOnly = false, const StageProgress &progress = {});
var measureDuiQi(const std::vector<double> &reference, const std::vector<double> &mic, double rate,
                     bool rotate);
void applyMicDuiQi(Audio &, double rate, const var &parameters, bool applyPolarity = true);
var vocalEvents(const std::vector<double> &envelope, double hop);
var vocalMap(const var &events, const var &guide, double amount, double toleranceMs);
double mappedTime(double time, const var &map, bool inverse = false);
void duiQiSyllables(Audio &, double rate, const var &map);
void planDuiQi(Review &, const Session &, const var &state, bool raw);
String duiQiLabel(const var &operation);
} // namespace qianzou
