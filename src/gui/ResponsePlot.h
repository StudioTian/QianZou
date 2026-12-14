#pragma once
#include "PlanControls.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <vector>
namespace qianzou::ui {
class ResponsePlot final : public juce::Component, public juce::SettableTooltipClient {
  public:
    ResponsePlot(Style &s, bool clipping, int order) : style(s), clip(clipping), hpfOrder(order) {
        setTooltip(clip ? "Diagonal: unchanged input. Solid curve: selected character."
                        : "Drag a tone point vertically for gain, Ctrl-drag for frequency. Scroll Mid for width "
                          "or a filter for slope.");
    }
    const Track *track = nullptr;
    const DengHuaQiAudition *audition = nullptr;
    bool compact = false;
    std::function<void(String, String)> reset;
    std::function<void(String, String, double)> edit;
    void paint(Graphics &g) override {
        auto a = plot();
        g.fillAll(style.panel);
        caption(g, clip ? "TRANSFER" : "EQ   /   FREQUENCY RESPONSE",
                getLocalBounds().reduced(12).removeFromTop(22), style.muted, 12, true);
        if (!track || a.isEmpty())
            return;
        auto eq = value(track->plan["dengHuaQi"]);
        if (clip) {
            for (int i = 0; i <= 4; ++i) {
                auto x = a.getX() + a.getWidth() * i / 4, y = a.getY() + a.getHeight() * i / 4;
                g.setColour(style.line);
                g.drawVerticalLine(x, a.getY(), a.getBottom());
                g.drawHorizontalLine(y, a.getX(), a.getRight());
            }
            g.setColour(style.muted);
            g.drawLine(a.getX(), a.getBottom(), a.getRight(), a.getY());
            auto v = value(track->plan["xiaoFengQi"]);
            auto stats = audition ? audition->clip : XiaoFengQiReading{};
            double delta = stats.inputPeak > silenceDb ? stats.inputPeak - stats.knee : (double)v["shave"];
            double scale = std::pow(10., std::clamp(delta, 0., 24.) / 20.);
            juce::Path path;
            for (int i = 0; i < a.getWidth(); ++i) {
                double x = (2. * i / (a.getWidth() - 1) - 1) * scale, y = xiaoFengQiCurve(x, v["character"].toString());
                if (!enabled(track->plan["xiaoFengQi"]))
                    y = x;
                auto py = (float)(a.getCentreY() - a.getHeight() * .48 * y / scale);
                if (i)
                    path.lineTo((float)(a.getX() + i), py);
                else
                    path.startNewSubPath((float)a.getX(), py);
            }
            g.setColour(style.accent);
            g.strokePath(path, juce::PathStrokeType(2.5f));
            caption(g, "Input amplitude", a.translated(0, a.getHeight()).withHeight(24), style.muted, 12, false,
                    Justification::centred);
            return;
        }
        if (audition && !compact) {
            auto top = a.withY(40).withHeight(a.getY() - 48);
            auto draw = [&](const std::vector<double> &bins, bool fill) {
                if (bins.empty() || top.isEmpty())
                    return;
                juce::Path p;
                for (int i = 0; i < top.getWidth(); ++i) {
                    int px = top.getX() + i;
                    double bin = std::clamp(freq(px) * 2048 / audition->sound.rate, 0., (double)bins.size() - 1);
                    auto db = std::lerp(bins[(int)bin], bins[std::min(bins.size() - 1, (size_t)bin + 1)],
                                        bin - (int)bin);
                    float py = (float)(top.getBottom() - top.getHeight() * std::clamp((db + 90.) / 90., 0., 1.));
                    if (i)
                        p.lineTo((float)px, py);
                    else
                        p.startNewSubPath((float)px, py);
                }
                if (fill) {
                    p.lineTo((float)top.getRight(), (float)top.getBottom());
                    p.lineTo((float)top.getX(), (float)top.getBottom());
                    p.closeSubPath();
                    g.setColour(style.muted.withAlpha(.32f));
                    g.fillPath(p);
                } else {
                    g.setColour(style.accent);
                    g.strokePath(p, juce::PathStrokeType(1.3f));
                }
            };
            draw(audition->beforeSpectrum, true);
            draw(audition->afterSpectrum, false);
            caption(g, "BEFORE  /  AFTER", top.removeFromTop(17), style.muted, 11, true);
        }
        for (int db : {-18, -12, -6, 0, 6, 12, 18}) {
            int pos = y(db);
            g.setColour(db ? style.line : style.muted);
            g.drawHorizontalLine(pos, a.getX(), a.getRight());
            caption(g, String(db), {0, pos - 9, a.getX() - 6, 18}, style.muted, 11, false,
                    Justification::centredRight);
        }
        for (auto hz : {20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000}) {
            int pos = x(hz);
            g.setColour(style.line);
            g.drawVerticalLine(pos, a.getY(), a.getBottom());
            if (!compact || hz == 20 || hz == 100 || hz == 1000 || hz == 10000)
                caption(g, hz < 1000 ? String(hz) : String(hz / 1000) + "k", {pos - 18, a.getBottom() + 2, 36, 18},
                        style.muted, 11, false, Justification::centred);
        }
        juce::Graphics::ScopedSaveState save(g);
        g.reduceClipRegion(a.expanded(1));
        juce::Path curve, spectrum;
        auto bins = track->data["spectrum"];
        double step = track->data["binHz"];
        for (int i = 0; i < a.getWidth(); ++i) {
            auto px = a.getX() + i;
            double hz = freq(px);
            float py = (float)y(combinedResponse(*track, hz, hpfOrder));
            if (i)
                curve.lineTo((float)px, py);
            else
                curve.startNewSubPath((float)px, py);
            if ((compact || !audition) && step > 0 && bins.size() > 0) {
                auto b = std::clamp(hz / step, 0., (double)bins.size() - 1);
                auto db = std::lerp((double)bins[(int)b], (double)bins[std::min(bins.size() - 1, (int)b + 1)],
                                    b - (int)b);
                auto sy = (float)(a.getBottom() - a.getHeight() * std::clamp((db + 85.) / 85., 0., 1.));
                if (i)
                    spectrum.lineTo((float)px, sy);
                else
                    spectrum.startNewSubPath((float)px, sy);
            }
        }
        g.setColour(style.muted.withAlpha(.4f));
        g.strokePath(spectrum, juce::PathStrokeType(1));
        g.setColour(style.accent);
        g.strokePath(curve, juce::PathStrokeType(2.4f));
        if (enabled(track->plan["dengHuaQi"]) && (double)eq["tone"] > 0) {
            auto display = [&](const var &marks, String key, String depth, double width) {
                if (!(bool)eq[juce::Identifier(key)])
                    return;
                for (int j = 0; j < std::min(marks.size(), 4); ++j) {
                    auto m = marks[j];
                    double hz = m["hz"];
                    if (hz <= 0 || (key == "gongZhenYiZhi" && hz < (double)eq["protectHz"]))
                        continue;
                    double cut = std::min((double)eq[juce::Identifier(depth)],
                                          (double)m[key == "gongZhenYiZhi" ? "db" : "strength"]);
                    juce::Path envelope;
                    for (int i = -20; i <= 20; ++i) {
                        double f = hz * std::exp2(width * i / 10.);
                        float px = (float)x(f),
                              py = (float)y(combinedResponse(*track, f, hpfOrder) - cut * std::exp(-.5 * i * i / 43.));
                        if (i == -20)
                            envelope.startNewSubPath(px, py);
                        else
                            envelope.lineTo(px, py);
                    }
                    g.setColour(style.red.withAlpha(.7f));
                    g.strokePath(envelope, juce::PathStrokeType(1.2f));
                }
            };
            display(track->data["resonances"], "gongZhenYiZhi", "gongZhenYiZhiDb", .055);
            display(track->data["sibilants"], "quChiYin", "quChiYinDb", .36);
            display(track->data["plosives"], "quPenMai", "quPenMaiDb", .7);
        }
        for (auto k : keys()) {
            auto pt = point(k);
            g.setColour(style.bg);
            g.fillEllipse(pt.x - 6, pt.y - 6, 12, 12);
            g.setColour(style.accent);
            g.drawEllipse(pt.x - 6, pt.y - 6, 12, 12, 2);
            caption(g,
                    k.toUpperCase() +
                        (drag == k ? " " + unitLabel(k == "hpf" || k == "lpf"
                                                         ? (double)value(track->plan[juce::Identifier(k)])["hz"]
                                                         : (double)eq[juce::Identifier(k)],
                                                     k == "hpf" || k == "lpf" ? " Hz" : " dB")
                                   : String{}),
                    {(int)pt.x - 29, (int)pt.y + 9, 58, 18}, style.ink, 11, true, Justification::centred);
        }
    }
    void mouseDoubleClick(const juce::MouseEvent &e) override {
        auto k = nearest(e.position);
        if (k.isEmpty() || !reset)
            return;
        bool filter = k == "hpf" || k == "lpf";
        reset(filter ? k : "dengHuaQi", filter ? "hz" : k);
    }
    void mouseDown(const juce::MouseEvent &e) override {
        drag = nearest(e.position);
        if (drag.isEmpty())
            return;
        auto eq = value(track->plan["dengHuaQi"]);
        initial = eq[juce::Identifier(drag)];
        start = e.position;
    }
    void mouseUp(const juce::MouseEvent &) override {
        drag.clear();
        repaint();
    }
    void mouseDrag(const juce::MouseEvent &e) override {
        if (drag.isEmpty() || !track || !edit)
            return;
        if (drag == "hpf" || drag == "lpf")
            edit(drag, "hz",
                 std::round(std::clamp(freq(e.x), drag == "hpf" ? 10. : 100., drag == "hpf" ? 1200. : 22000.)));
        else if (e.mods.isCtrlDown())
            edit("dengHuaQi", drag + "Hz", dengHuaQiParameter(drag + "Hz", freq(e.x)));
        else
            edit("dengHuaQi", drag,
                 dengHuaQiParameter(drag, initial + (start.y - e.position.y) * 36 / std::max(1, plot().getHeight())));
    }
    void mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &w) override {
        auto k = nearest(e.position);
        if (!track || !edit || w.deltaY == 0)
            return;
        if (k == "mid")
            edit("dengHuaQi", "q",
                 dengHuaQiParameter("q", (double)value(track->plan["dengHuaQi"])["q"] + std::copysign(.1, w.deltaY)));
        if (k == "hpf" || k == "lpf") {
            auto list = k == "hpf" ? std::vector<int>{12, 18, 24, 48} : std::vector<int>{12, 24, 36, 48};
            int slope = value(track->plan[juce::Identifier(k)])["slope"];
            auto i = std::find(list.begin(), list.end(), slope) - list.begin();
            if (i >= 4)
                i = 0;
            edit(k, "slope", list[std::clamp((int)i + (w.deltaY > 0 ? 1 : -1), 0, 3)]);
        }
    }

  private:
    friend class SnapshotCapture;
    Style &style;
    bool clip;
    int hpfOrder;
    String drag;
    double initial = 0;
    juce::Point<float> start;
    StringArray keys() const {
        return track && enabled(track->plan["dengHuaQi"]) ? StringArray{"hpf", "low", "mid", "high", "lpf"}
                                                      : StringArray{"hpf", "lpf"};
    }
    Rectangle<int> plot() const {
        return getLocalBounds()
            .reduced(24, 6)
            .withTrimmedTop(!clip && !compact && audition ? std::max(32, getHeight() / 3) : 32)
            .withTrimmedBottom(22)
            .withTrimmedLeft(17);
    }
    double freq(int px) const {
        auto a = plot();
        return 20 * std::pow(1000., std::clamp((px - a.getX()) / (double)std::max(1, a.getWidth() - 1), 0., 1.));
    }
    int x(double hz) const {
        auto a = plot();
        return a.getX() +
               juce::roundToInt((a.getWidth() - 1) * std::log(std::clamp(hz, 20., 20000.) / 20) / std::log(1000.));
    }
    int y(double db) const {
        auto a = plot();
        return a.getY() + juce::roundToInt((a.getHeight() - 1) * std::clamp((18 - db) / 36., 0., 1.));
    }
    juce::Point<float> point(String k) const {
        bool filter = k == "hpf" || k == "lpf";
        double hz = filter ? (double)value(track->plan[juce::Identifier(k)])["hz"]
                           : (double)value(track->plan["dengHuaQi"])[juce::Identifier(k + "Hz")];
        return {(float)x(hz), (float)y(combinedResponse(*track, std::max(20., hz), hpfOrder))};
    }
    String nearest(juce::Point<float> pos) const {
        if (!track || clip)
            return {};
        float best = 22;
        String key;
        for (auto k : keys()) {
            float d = pos.getDistanceFrom(point(k));
            if (d < best) {
                best = d;
                key = k;
            }
        }
        return key;
    }
};

} // namespace qianzou::ui
