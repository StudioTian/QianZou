#pragma once
#include "Style.h"
#include "PlanControls.h"
#include "OriginalPlayer.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <optional>

namespace qianzou::ui {
class AnalysisGrid final : public juce::Component {
  public:
    explicit AnalysisGrid(Style &s) : style(s) {}
    void select(const Track *track) {
        values.clear();
        if (track) {
            const auto &d = track->data;
            double dc = 0;
            if (auto *channels = d["dc"].getArray())
                for (auto &v : *channels) dc = std::max(dc, std::abs((double)v));
            values = StringArray{dbLabel(d["rms"]) + " dB",
                                 dbLabel(d["truePeak"]) + " dBTP",
                                 dbLabel(d["samplePeak"]) + " dBFS",
                                 dbLabel(d["lufs"]) + " LUFS",
                                 dbLabel(d["momentary"]) + " LUFS",
                                 String((double)d["activity"], 1) + "%",
                                 (double)d["activity"] < 100 ? dbLabel(d["gap"]) + " dB" : dash,
                                 String(100 * dc, 2) + "%",
                                 (int)d["humHz"] ? unitLabel(d["humHz"], " Hz") : dash,
                                 d["realBits"].toString(),
                                 dbLabel(d["crest"]) + " dB",
                                 (int)d["lraWindows"] ? String((double)d["lra"], 1) + " LU" : dash};
        }
        repaint();
    }
    int heightFor(int width) const {
        int count = columnsFor(width);
        return ((values.size() + count - 1) / count) * pitch;
    }
    void paint(Graphics &g) override {
        static constexpr const char *labels[]{"Active RMS", "True peak", "Sample peak", "Integrated", "Momentary max",
                                               "Activity", "Gap level", "DC", "Hum", "Real bits", "Crest", "LRA"};
        int count = columnsFor(getWidth());
        int width = std::min(108, getWidth() / count);
        for (int i = 0; i < values.size(); ++i) {
            Rectangle<int> box(i % count * width, i / count * pitch, width - 4, pitch - 4);
            g.setColour(style.raised);
            g.fillRoundedRectangle(box.toFloat(), 3);
            auto text = box.reduced(6, 5);
            caption(g, labels[i], text.removeFromTop(18), style.muted, 12);
            caption(g, values[i], text, style.ink, 14, true, Justification::centredLeft, true);
        }
    }

  private:
    static constexpr int pitch = 60;
    static int columnsFor(int width) { return std::max(1, width / 100); }
    Style &style;
    StringArray values;
};

class Inspector final : public juce::Component, public juce::TooltipClient {
  public:
    static Rectangle<int> meterHeaderBounds(Rectangle<int> panel, int channel) {
        constexpr int spacing = 26;
        return {panel.getX() + 8 + channel * spacing, panel.getY() + 5, spacing - 2, 16};
    }

    Inspector(Style &s, OriginalPlayer &p, double limit = 24) : style(s), player(p), maxBoost(limit), metrics(s) {
        addAndMakeVisible(process);
        addAndMakeVisible(info);
        addAndMakeVisible(monitor);
        addAndMakeVisible(loop);
        loop.setClickingTogglesState(true);
        loop.onClick = [this] { if (loopChanged) loopChanged(loop.getToggleState()); };
        setWantsKeyboardFocus(true);
        addChildComponent(metricsView);
        metricsView.setScrollBarsShown(true, false);
        metricsView.setViewedComponent(&metrics, false);
        process.onClick = [this] { setInfo(false); };
        info.onClick = [this] { setInfo(true); };
        for (String key : {"duiQi", "lpf", "hpf", "zaoYinMen", "quChuJingYin", "tiaoPingQi",
                           "dengHuaQi", "xiaoFengQi", "xiaoGuoQiChuanJie", "kuanDu", "quLouYin"}) {
            auto *card = cards.add(new ProcessCard(s, key));
            card->change = [this](String op, var changes) {
                if (current && edit) edit(current->name, op, changes);
            };
            card->details = [this,key] {
                if (key=="xiaoGuoQiChuanJie" && xiaoGuoQiChuanJieWindow) xiaoGuoQiChuanJieWindow();
                else if (key=="duiQi" && duiQiWindow) duiQiWindow();
                else if (key=="tiaoPingQi" && tiaoPingQiWindow) tiaoPingQiWindow();
                else if (key=="quChuJingYin" && quChuJingYinWindow) quChuJingYinWindow();
                else if (dengHuaQiWindow) dengHuaQiWindow(key=="xiaoFengQi");
            };
            addAndMakeVisible(card);
        }
        monitor.setName("Monitor out");
        monitor.setTooltip("Playback volume · double-click for 0 dB"_js);
        monitor.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        monitor.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 76, 18);
        monitor.setTextValueSuffix(" dB");
        monitor.setRange(-24., 24., 0.1);
        monitor.setDoubleClickReturnValue(true, 0.);
        monitor.onValueChange = [this] { player.setGain(monitor.getValue()); };
        setInfo(false);
    }
    std::function<void(String,String,var)> edit;
    std::function<void(bool)> loopChanged;
    void setLoop(bool on) { loop.setToggleState(on, juce::dontSendNotification); }
    void clearStretches() { stretches.clear(); }
    Rectangle<int> waveArea() const { return waveBox.reduced(9, 2).withTrimmedTop(17).withTrimmedBottom(14); }
    void setParts(const var &markers, double origin) {
        parts.clear();
        for (int i = 0; i < markers.size(); ++i) {
            double at = double(markers[i]["at"]) - origin;
            if (at > 0 && at < player.duration()) parts.push_back(at);
        }
        std::sort(parts.begin(), parts.end());
    }
    void restoreStretch(double fallback) {
        if (!current) return;
        auto span = stretches[current->name];
        setStretch(span, span.selected() ? span.start : fallback);
    }
    std::function<void(bool)> dengHuaQiWindow;
    std::function<void()> quChuJingYinWindow, duiQiWindow,tiaoPingQiWindow,xiaoGuoQiChuanJieWindow;
    void setInfo(bool show) {
        metricsView.setVisible(show);
        info.setToggleState(show, juce::dontSendNotification);
        process.setToggleState(!show, juce::dontSendNotification);
        for(auto* b:cards){
            auto k=b->getName();bool copy=current&&current->fxCopy;
            b->setVisible(!show && (k=="kuanDu"?copy&&current->stereoCopy:!copy||k=="xiaoGuoQiChuanJie"||k=="duiQi"));
            if(k=="quLouYin")b->setVisible(!show && !copy && current && current->plan.hasProperty("quLouYin"));
            if(k=="duiQi")b->setEnabled(!current||current->parent.isEmpty());}
        resized();
        repaint();
    }
    void select(const Track *track) {
        metrics.select(track);
        for (auto *component : cards)
            if (auto *card = dynamic_cast<ProcessCard *>(component))
                card->show(track ? track->plan[juce::Identifier(card->getName())] : var{});
        if (track)
            current = *track;
        else
            current.reset();
        setInfo(info.getToggleState());
        peaks.clear();
        held = {};
        instantaneous = {};
        rms = {};
        layoutMetrics();
        updatePaths();
        repaint();
    }
    void tick() {
        const double now = juce::Time::getMillisecondCounterHiRes();
        const bool running = player.playing();
        float a = player.inPeak.exchange(0), b = player.outPeak.exchange(0);
        if (!running && !wasPlaying && peaks.empty()) return;
        wasPlaying = running;
        instantaneous = {a, b};
        rms = {running ? player.inRms.load() : 0.f, running ? player.outRms.load() : 0.f};
        held = peaks.update(now, instantaneous, running);
        repaint(meters);
        repaint(waveBox);
    }
    void resized() override {
        auto area = getLocalBounds().reduced(8);
        meters = area.removeFromRight(90);
        area.removeFromRight(8);
        left = area.removeFromLeft(area.getWidth() * 45 / 100);
        area.removeFromLeft(8);
        graph = area.removeFromTop(area.getHeight() * 65 / 100);
        area.removeFromTop(6);
        waveBox = area;
        loop.setBounds(waveBox.getX() + 84, waveBox.getY() + 1, 54, 18);
        loop.setEnabled(current.has_value());
        auto controls = left.reduced(8);
        auto tabs = controls.removeFromTop(26);
        process.setBounds(tabs.removeFromLeft(86));
        tabs.removeFromLeft(4);
        info.setBounds(tabs.removeFromLeft(61));
        controls.removeFromTop(8);
        details = controls;
        layoutMetrics();
        auto row = [this](Rectangle<int> area, int first, int count) {
            for (int i = 0; i < count; ++i)
                cards[first + i]->setBounds(area.removeFromLeft(area.getWidth() / (count - i)).reduced(2));
        };
        auto top=controls.removeFromTop(controls.getHeight()/3);
        if(cards[10]->isVisible()) cards[10]->setBounds(top.removeFromRight(top.getWidth()/4).reduced(2));
        row(top, 0, 3);
        bool sidechain = current && value(current->plan["zaoYinMen"]).hasProperty("scRange");
        int gateWidth = sidechain ? std::max(controls.getWidth() / 2, std::min(440, controls.getWidth() * 3 / 5))
                                  : controls.getWidth() / 2;
        cards[3]->setBounds(controls.removeFromLeft(gateWidth).reduced(2));
        auto small=controls.removeFromLeft(controls.getWidth()/3);
        // Strip and Leveler each have a header and one selector. FX needs the remaining height for its dials.
        const int presetRow = std::min(4 + 8 + 22 + 21, small.getHeight() / 3);
        cards[4]->setBounds(small.removeFromTop(presetRow).reduced(2));
        cards[5]->setBounds(small.removeFromTop(presetRow).reduced(2));
        cards[8]->setBounds(small.reduced(2));
        row(controls,6,2);
        if(current&&current->fxCopy){
            auto area=details;cards[0]->setBounds(area.removeFromTop(30));
            if(current->stereoCopy)cards[9]->setBounds(area.removeFromLeft(area.getWidth()/2).reduced(2));
            cards[8]->setBounds(area.reduced(2));
        }
        auto mr = meters.reduced(4);
        monitor.setBounds(mr.removeFromBottom(65));
        updatePaths();
    }
    void paint(Graphics &g) override {
        for (auto area : {left, graph, waveBox, meters}) {
            g.setColour(style.panel);
            g.fillRect(area);
            g.setColour(style.line);
            g.drawRect(area);
        }
        if (current && info.getToggleState()) paintInfo(g);
        paintSpectrum(g);
        paintWave(g);
        paintMeters(g);
    }
    void mouseDown(const juce::MouseEvent &e) override {
        auto a = waveArea();
        if (current && a.contains(e.getPosition())) {
            dragAnchor = waveTime(e.x);
            grabKeyboardFocus();
        }
    }
    void mouseDrag(const juce::MouseEvent &e) override {
        if (!current || !dragAnchor || !e.mouseWasDraggedSinceMouseDown()) return;
        stretches[current->name] = AuditionStretch::drag(*dragAnchor, waveTime(e.x));
        repaint(waveBox);
    }
    void mouseUp(const juce::MouseEvent &e) override {
        if (!current || !dragAnchor) return;
        double at = waveTime(e.x);
        auto span = stretches[current->name];
        if (e.mouseWasDraggedSinceMouseDown()) {
            span = AuditionStretch::drag(*dragAnchor, at);
            if (span.selected()) at = span.start;
        } else if (span.selected() && (at < span.start || at >= span.end)) {
            span.click(at, player.duration(), parts);
            at = span.start;
        }
        setStretch(span, at);
        dragAnchor.reset();
    }
    void mouseDoubleClick(const juce::MouseEvent& e) override{
        if (current && waveArea().contains(e.getPosition())) {
            dragAnchor.reset();
            setStretch({0, player.duration()}, 0);
        }

    }
    bool keyPressed(const juce::KeyPress &k) override {
        if (!current || !hasKeyboardFocus(false)) return false;
        if (k.getModifiers().isCommandDown() && k.getKeyCode() == 'A') {
            setStretch({0, player.duration()}, 0);
            return true;
        }
        if (k == juce::KeyPress::escapeKey) {
            setStretch({}, player.position());
            return true;
        }
        if (k.getKeyCode() == juce::KeyPress::leftKey || k.getKeyCode() == juce::KeyPress::rightKey) {
            double from = player.position(), at = std::clamp(from + (k.getKeyCode() == juce::KeyPress::leftKey ? -1. : 1.), 0., player.duration());
            auto span = k.getModifiers().isShiftDown() ? AuditionStretch::drag(from, at) : AuditionStretch{};
            setStretch(span, span.selected() ? span.start : at);
            return true;
        }
        return false;
    }
    String getTooltip() override {
        if (!current) return {};
        if (info.getToggleState())
            for (const auto &[bounds, label] : processTips)
                if (bounds.contains(getMouseXYRelative())) return label;
        if (info.getToggleState() && tagArea.contains(getMouseXYRelative())) {
            StringArray lines;
            for (auto &w : current->warnings)
                lines.add(w.name + " · "_js + w.detail);
            return lines.joinIntoString("\n");
        }
        if (waveBox.contains(getMouseXYRelative())) return "Click the waveform to set the playback position";
        if (meters.contains(getMouseXYRelative()))
            return "IN original · OUT monitor level\nLight bar: peak · Solid bar: RMS · Line: 1.5 s peak hold"_js;
        return {};
    }

  private:
    Style &style;
    OriginalPlayer &player;
    double maxBoost;
    AnalysisGrid metrics;
    juce::Viewport metricsView;
    juce::TextButton process{"PROCESS"}, info{"INFO"};
    juce::TextButton loop{"LOOP"};
    std::map<String, AuditionStretch> stretches;
    std::vector<double> parts;
    std::optional<double> dragAnchor;
    double waveTime(int x) const {
        auto a = waveArea();
        return seekFraction(x - a.getX(), a.getWidth() - 1) * player.duration();
    }
    void setStretch(AuditionStretch span, double at) {
        stretches[current->name] = span;
        player.setRange(span.start, span.selected() ? span.end : player.duration());
        player.seek(at);
        repaint(waveBox);
    }
    juce::OwnedArray<ProcessCard> cards;
    juce::Slider monitor;
    std::optional<Track> current;
    Rectangle<int> left, details, graph, waveBox, meters, tagArea;
    std::vector<std::pair<Rectangle<int>,String>> processTips;
    juce::Path average, maximum, wave;
    MeterHold peaks;
    MeterHold::Pair instantaneous{}, rms{}, held{};
    bool wasPlaying = false;
    void layoutMetrics() {
        const int top = 62 + (current && current->fxCopy ? 19 : 0);
        metricsView.setBounds(details.withTrimmedTop(top + processingTags(nullptr, details.withTrimmedTop(top)) + 16));
        int width = metricsView.getWidth();
        if (metrics.heightFor(width) > metricsView.getHeight()) width -= metricsView.getScrollBarThickness();
        width = std::max(0, width);
        metrics.setSize(width, metrics.heightFor(width));
    }
    Rectangle<int> spectrumArea() const {
        return graph.withTrimmedTop(21).withTrimmedBottom(16).withTrimmedLeft(29).withTrimmedRight(9);
    }
    void updatePaths() {
        average.clear();
        maximum.clear();
        wave.clear();
        if (!current) return;
        auto &d = current->data;
        auto box = spectrumArea();
        auto curve = [&](const var &bins, juce::Path &path) {
            double step = d["binHz"];
            if (step <= 0 || box.isEmpty()) return;
            bool first = true;
            for (int x = 0; x < box.getWidth(); ++x) {
                double hz = 20 * std::pow(1000., (double)x / std::max(1, box.getWidth() - 1)), bin = hz / step;
                if (bin >= bins.size() - 1) break;
                int i = (int)bin;
                double db = std::lerp((double)bins[i], (double)bins[i + 1], bin - i);
                auto y =
                    (float)(box.getBottom() - box.getHeight() * std::clamp((tiltedDb(db, hz) + 90.) / 96., 0., 1.));
                if (first)
                    path.startNewSubPath((float)(box.getX() + x), y);
                else
                    path.lineTo((float)(box.getX() + x), y);
                first = false;
            }
        };
        curve(d["spectrum"], average);
        curve(d["spectrumPeak"], maximum);
        auto a = waveArea();
        auto &lo = d["waveMin"];
        auto &hi = d["waveMax"];
        int n = std::min(lo.size(), hi.size());
        if (!n || a.isEmpty()) return;
        for (int x = 0; x < a.getWidth(); ++x) {
            int start = x * n / a.getWidth(), end = std::max(start + 1, (x + 1) * n / a.getWidth());
            double low = 1, high = -1;
            for (int i = start; i < end; ++i) {
                low = std::min(low, (double)lo[i]);
                high = std::max(high, (double)hi[i]);
            }
            auto y = [&](double v) {
                return (float)(a.getCentreY() - std::clamp(v, -1., 1.) * a.getHeight() * .48);
            };
            wave.startNewSubPath((float)(a.getX() + x), y(high));
            wave.lineTo((float)(a.getX() + x), y(low) + .65f);
        }
    }
    void paintSpectrum(Graphics &g) {
        auto a = spectrumArea();
        caption(g, "Spectrum", graph.reduced(9, 1).removeFromTop(19), style.ink, 13, true);
        caption(g, "Average / peak    +4.5 dB/oct", graph.reduced(9, 1).removeFromTop(19), style.muted, 11, false,
                Justification::centredRight);
        for (int f : {20, 100, 1000, 10000, 20000}) {
            int x = a.getX() + juce::roundToInt(spectrumX(f) * (a.getWidth() - 1));
            g.setColour(style.line.withAlpha(.6f));
            g.drawVerticalLine(x, (float)a.getY(), (float)a.getBottom());
            auto num = f >= 1000 ? String(f / 1000) + "k" : String(f);
            caption(g, num,
                    {juce::jlimit(a.getX(), std::max(a.getX(), a.getRight() - 32), x - 16), a.getBottom(), 32, 15},
                    style.muted, 11, false, Justification::centred, true);
        }
        for (int db : {-12, -36, -60, -84}) {
            int y = a.getBottom() - juce::roundToInt(a.getHeight() * (db + 90) / 96.);
            g.setColour(style.line.withAlpha(.5f));
            g.drawHorizontalLine(y, (float)a.getX(), (float)a.getRight());
            caption(g, String(db), {graph.getX() + 2, y - 6, 24, 12}, style.muted, 10, false,
                    Justification::centredRight, true);
        }
        g.setColour(style.muted);
        g.strokePath(maximum, juce::PathStrokeType(1));
        g.setColour(style.accent);
        g.strokePath(average, juce::PathStrokeType(2));
    }
    void paintWave(Graphics &g) {
        auto a = waveArea();
        auto title = waveBox.reduced(9, 1).removeFromTop(18);
        caption(g, "Waveform", title, style.ink, 13, true);
        caption(g, timeLabel(player.position()) + " / " + timeLabel(player.duration()), title, style.muted, 11,
                false, Justification::centredRight, true);
        g.setColour(style.line);
        g.drawHorizontalLine(a.getCentreY(), (float)a.getX(), (float)a.getRight());
        g.setColour(style.accent.withAlpha(.85f));
        g.strokePath(wave, juce::PathStrokeType(1));
        if (current && player.duration() > 0) {
            auto pixel = [&](double at) { return a.getX() + juce::roundToInt(at / player.duration() * (a.getWidth()-1)); };
            g.setColour(style.muted);
            for (double part : parts) g.drawVerticalLine(pixel(part), a.getY(), a.getBottom());
            auto span = stretches[current->name];
            if (span.selected()) {
                auto box = Rectangle<int>::leftTopRightBottom(pixel(span.start), a.getY(), pixel(span.end), a.getBottom());
                g.setColour(style.accent.withAlpha(.20f));
                g.fillRect(box);
                g.setColour(style.accent);
                g.drawRect(box);
                caption(g, String(span.start, 2) + " – "_js + String(span.end, 2) + " s",
                        a.withY(a.getBottom()).withHeight(14), style.ink, 10, false, Justification::centred);
            }
            int x = a.getX() + juce::roundToInt((float)(std::clamp(player.position() / player.duration(), 0., 1.) *
                                                        (a.getWidth() - 1)));
            g.setColour(style.ink);
            g.drawVerticalLine(x, (float)a.getY(), (float)a.getBottom());
            caption(g, "0:00", {a.getX(), a.getBottom(), 38, 14}, style.muted, 10, false,
                    Justification::centredLeft, true);
            caption(g, timeLabel(player.duration()), {a.getRight() - 48, a.getBottom(), 48, 14}, style.muted, 10,
                    false, Justification::centredRight, true);
        }
    }
    void paintMeters(Graphics &g) {
        auto a = meters.reduced(5);
        a.removeFromTop(18);
        a.removeFromBottom(66);
        auto knob = a.removeFromBottom(17);
        caption(g, "Monitor out", knob, style.muted, 11, false, Justification::centred);
        for (int c = 0; c < 2; ++c) {
            auto heading = meterHeaderBounds(meters, c);
            int mid = heading.getCentreX();
            auto name = c ? juce::translate(NEEDS_TRANS("Meter output"), "OUT")
                          : juce::translate(NEEDS_TRANS("Meter input"), "IN");
            caption(g, name, heading, style.ink, 11, true, Justification::centred, false, true);
            Rectangle<int> bar(mid - 7, a.getY() + 2, 14, std::max(1, a.getHeight() - 6));
            auto y = [&](float amplitude) {
                double db = powerDb((double)amplitude * amplitude);
                return bar.getBottom() - juce::roundToInt(bar.getHeight() * std::clamp((db + 60) / 60., 0., 1.));
            };
            g.setColour(style.raised);
            g.fillRect(bar);
            auto fill = [&](float v, Colour colour) {
                g.setColour(colour);
                g.fillRect(bar.withTop(y(v)));
            };
            fill(instantaneous[c], style.accent.withAlpha(.44f));
            fill(rms[c], style.accent);
            float hold = held[c];
            if (hold > 0) {
                g.setColour(hold >= 1 ? style.red : style.ink);
                g.fillRect(bar.getX(), y(hold), bar.getWidth(), 2);
            }
            if (c == 1)
                for (int db : {0, -12, -24, -48, -60}) {
                    auto pos = bar.getBottom() - (db + 60) * bar.getHeight() / 60;
                    caption(g, String(db), {bar.getRight() + 4, pos - 6, 25, 12}, style.muted, 10, false,
                            Justification::centredLeft, true);
                }
        }
    }
    int processingTags(Graphics *g, Rectangle<int> area) {
        if (!current) return 0;
        const int line = 18;
        int x = 74, y = 0;
        if (g) {
            processTips.clear();
            caption(*g, "PROCESSING", area.withHeight(line).withWidth(74), style.muted, 10, true);
        }
        for (const auto &col : columns) {
            auto key = processKey(col.id);
            if (key.isEmpty()) continue;
            auto op = current->plan[juce::Identifier(key)];
            auto state = processState(*current, col.id);
            bool active = state == ProcessState::applied || state == ProcessState::edited;
            String label = displayText(col.name);
            if (active && col.id != polarity && col.id != dc)
                label += " " + opText(key, op, *current, maxBoost);
            int width = std::min(area.getWidth(), juce::GlyphArrangement::getStringWidthInt(font(11, true), label) + 10);
            if (x + width > area.getWidth()) { x = 0; y += line; }
            if (g) {
                Rectangle<int> box(area.getX() + x, area.getY() + y, width, line);
                caption(*g, label, box, active ? style.accent : style.muted, 11, true, Justification::centredLeft, false, true);
                processTips.emplace_back(box, op["reason"].toString());
            }
            x += width;
        }
        return y + line;
    }
    void paintInfo(Graphics &g) {
        auto a = details;
        auto &t = *current;
        auto &d = t.data;
        auto &kind = types()[t.classification.type];
        auto title = a.removeFromTop(21);
        typeIcon(g, kind, title.removeFromLeft(21).toFloat().reduced(1), style.family(kind.family));
        caption(g, t.parent.isEmpty()?t.name:t.copyTag+" · "_js+t.sourceName(), title.withTrimmedLeft(5), style.ink, 15, true,Justification::centredLeft,false,true);
        caption(g,
                displayText(t.classification.label()) + "   ·   "_js + displayText(channelsLabel(t)) + "   ·   "_js + formatLabel(d) + "   ·   "_js +
                    timeLabel(seconds(d)),
                a.removeFromTop(19), style.muted, 12);
        if (t.fxCopy) {
            auto op = t.plan["kuanDu"], v = value(op);
            auto label = enabled(op) ? displayText("Width") + "   " + displayText(v["mode"].toString()) +
                                        " · "_js + String((double)v["amount"],0) + " %"
                                     : displayText("FX copy · Width off"_js);
            caption(g,label,a.removeFromTop(19),style.accent,12);
        }
        auto tag = a.removeFromTop(22);
        tagArea = tag;
        caption(g, "WARNINGS", tag.removeFromLeft(61), style.muted, 10, true);
        if (t.warnings.empty()) caption(g, "None", tag, style.muted, 12);
        for (auto &w : t.warnings) {
            auto label = (w.checked ? "✓ "_js : "") + w.name;
            int width = juce::GlyphArrangement::getStringWidthInt(font(12, true), displayText(label)) + 10;
            caption(g, label, tag.removeFromLeft(width), style.severity(w), 12, true);
        }
        a.removeFromTop(processingTags(&g, a));
        caption(g, "ANALYSIS", a.removeFromTop(16), style.muted, 10, true);
    }
};
} // namespace qianzou::ui
