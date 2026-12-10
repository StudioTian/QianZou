#pragma once
#include "Music.h"
namespace qianzou {
struct GainPoint {
    double at = 0, gain = 1;
};
struct RideRegion {
    double start, end, level, db;
    bool breath = false;
};
struct Ride {
    std::vector<GainPoint> points;
    std::vector<RideRegion> phrases, words;
    double beforeSpread = 0, afterSpread = 0;
    String counts() const;
    String summary() const;
};
StringArray tiaoPingQiPresets();
var tiaoPingQiSettings(String name);
std::vector<double> vocalLevels(const Audio &, double rate);
Ride levelRide(const std::vector<double> &db, double hop, const var &, const Ride *guide = nullptr);
double envelopeGain(const std::vector<GainPoint> &, double at);
void applyRide(Audio &, double rate, const std::vector<GainPoint> &);
var envelopeData(const std::vector<GainPoint> &, double shift = 0);
std::vector<GainPoint> readEnvelope(const var &);
struct TiaoPingQiAudition {
    Audition sound;
    Ride ride;
};
TiaoPingQiAudition tiaoPingQiAudition(const Session &, const Review &, const Track &, const Settings &);
void planTiaoPingQi(Track &);
void editTiaoPingQi(var &state, const Review &, const Track &, const var &overrides);
} // namespace qianzou
