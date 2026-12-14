#pragma once
#include "Processing.h"
#include <vector>

namespace qianzou {
struct DengHuaQiScan {
    std::vector<int> votes;
    std::vector<double> frequencySum;
    juce::Array<var> esses, blasts;
    int activeFrames = 0;
    void push(const std::vector<double> &powers, double rate, double start);
};
void storeDengHuaQiMeasurements(var &, const std::vector<DengHuaQiScan> &, const std::vector<double> &meanDb, double binHz);
var dengHuaQiProposal(const Track &, const String &preset, double fundamental = 0);
var xiaoFengQiProposal(const Track &, const String &preset);
void updateDengHuaQiTrim(var &, const var &);
void dengHuaQiWarnings(Track &);
double dengHuaQiResponse(const var &, double hz);
double combinedResponse(const Track &, double hz, int hpfOrder = 4);
double dengHuaQiParameter(const String &key, double value);
void applyDengHuaQi(Audio &, double rate, const var &, const var &measured);
double xiaoFengQiCurve(double input, String character);
struct XiaoFengQiReading {
    double inputPeak = silenceDb, knee = silenceDb, reduction = 0, makeup = 0;
};
XiaoFengQiReading applyXiaoFengQi(Audio &, double rate, const var &, double ceiling, const Cancel &cancel = {});
Audio difference(const Audio &after, const Audio &before);
void zeroPhaseResponse(Audio &, const std::vector<double> &symmetricResponse);
std::vector<double> auditionSpectrum(const Audio &);
struct DengHuaQiAudition {
    std::vector<double> beforeSpectrum, afterSpectrum;
    Audition sound;
    XiaoFengQiReading clip;
    Levels before, after;
};
DengHuaQiAudition processAudition(const Session &, const Review &, const Track &, const Settings &, bool xiaoFengQi,
                             const var &source, double start = -1, double seconds = 12, const Cancel &cancel = {});
} // namespace qianzou
