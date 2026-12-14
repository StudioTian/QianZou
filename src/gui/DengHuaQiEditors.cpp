#include "Editors.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <exception>
#include <future>
#include <memory>
#include <utility>
#include "ResponsePlot.h"
#include "OriginalPlayer.h"

namespace qianzou::ui {
namespace {
class DengHuaQiEditor final : public EditorPanel, private juce::Timer {
  public:
    DengHuaQiEditor(EditorContext c, Page p)
        : EditorPanel(std::move(c), p), clipping(p == Page::xiaoFengQi), plot(ctx.style, clipping, ctx.settings.hpfOrder) {
        for (auto *b : {&loop, &before, &after, &yinLiangPiPei, &play, &reset})
            addAndMakeVisible(b);
        if (clipping)
            addAndMakeVisible(delta);
        loop.setToggleState(true, juce::dontSendNotification);
        loop.setClickingTogglesState(true);
        loop.onClick = [this] { player.setLoop(loop.getToggleState()); };
        after.setToggleState(true, juce::dontSendNotification);
        yinLiangPiPei.setClickingTogglesState(true);
        before.onClick = [this] {
            mode = 0;
            updateMode();
        };
        after.onClick = [this] {
            mode = 1;
            updateMode();
        };
        delta.onClick = [this] {
            mode = 2;
            updateMode();
        };
        yinLiangPiPei.onClick = [this] { updateMode(); };
        play.onClick = [this] {
            if (audio) {
                auto r = player.toggle();
                if (r.failed())
                    inform(r.getErrorMessage());
            }
        };
        play.setEnabled(false);
        reset.onClick = [this] {
            if (auto *t = selected())
                for (auto k : clipping ? StringArray{"xiaoFengQi"} : StringArray{"hpf", "lpf", "dengHuaQi"})
                    update(t->name, k, {});
        };
        addAndMakeVisible(plot);
        for (auto k : clipping ? StringArray{"xiaoFengQi"} : StringArray{"dengHuaQi", "hpf", "lpf"}) {
            auto *card = cards.add(new ProcessCard(ctx.style, k, true));
            card->hideDetails();
            addAndMakeVisible(card);
            card->change = [this](String op, var u) {
                if (auto *t = selected())
                    update(t->name, op, u);
            };
        }
        plot.edit = [this](String op, String key, double x) {
            if (auto *t = selected()) {
                auto u = t->plan[juce::Identifier(op)]["user"].clone();
                if (!u.isObject())
                    u = object();
                put(u, key, x);
                if (op != "dengHuaQi")
                    put(u, "option", "USER");
                update(t->name, op, u);
            }
        };
        plot.reset = [this](String op, String key) {
            if (auto *t = selected()) {
                auto u = t->plan[juce::Identifier(op)]["user"].clone();
                if (!u.isObject())
                    return;
                u.getDynamicObject()->removeProperty(key);
                if (op != "dengHuaQi")
                    u.getDynamicObject()->removeProperty("option");
                else
                    u.getDynamicObject()->removeProperty(key + "Hz");
                update(t->name, op, u);
            }
        };
        auto *t = selected();
        if (!t) {
            pending = false;
            return;
        }
        ctx.selected = t->name;
        player.select(ctx.session.trackRoot.getChildFile(t->sourceName()));
        for (auto k : {"gongZhenYiZhi", "quChiYin", "quPenMai"}) {
            if (clipping)
                break;
            auto *b = dynamicSwitch.add(new juce::TextButton(String(k) == "gongZhenYiZhi"  ? "Resonance control"
                                                             : String(k) == "quChiYin" ? "De-esser"
                                                                                  : "Plosive reduction"));
            addAndMakeVisible(b);
            auto *knob = depths.add(new juce::Slider);
            styleDial(*knob, 0, String(k) == "quChiYin" ? 12 : 24, " dB");
            knob->setName(b->getButtonText() + " maximum cut");
            b->onClick = [this, k, b] { setEQ(k, !b->getToggleState()); };
            knob->onValueChange = [this, k, knob] { setEQ(String(k) + "Db", knob->getValue()); };
        }
        sourceGroup = t->sourceGroup;
        if (!clipping) {
            for (auto &other : ctx.review.tracks)
                if (other.sourceGroup == sourceGroup && other.joinedTo.isEmpty() &&
                    (other.enabled || other.name == ctx.selected))
                    micNames.add(other.name);
            if (micNames.size() > 1) {
                addAndMakeVisible(source);
                source.setClickingTogglesState(true);
                auto monitor = draft["dengHuaQiSource"].getProperty(sourceGroup, {});
                source.setToggleState((bool)monitor["enabled"], juce::dontSendNotification);
                source.onClick = [this] {
                    writeSource("enabled", source.getToggleState());
                    for (auto *k : volumes)
                        k->setEnabled(source.getToggleState());
                };
                for (auto name : micNames) {
                    auto *knob = volumes.add(new juce::Slider);
                    styleDial(*knob, -60, 12, " dB");
                    knob->setDoubleClickReturnValue(true, 0);
                    knob->setValue((double)monitor["levels"].getProperty(name, 0.), juce::dontSendNotification);
                    knob->setName(name + " monitor volume");
                    knob->setEnabled(source.getToggleState());
                    knob->onValueChange = [this, knob, name] {
                        auto levels = draft["dengHuaQiSource"].getProperty(sourceGroup, {})["levels"].clone();
                        if (!levels.isObject())
                            levels = object();
                        put(levels, name, knob->getValue());
                        writeSource("levels", levels);
                    };
                }
            }
        }
        applyPlans(ctx.review, ctx.session, draft);
        refresh();
        startTimerHz(25);
    }
    ~DengHuaQiEditor() override {
        stopTimer();
        ++revision;
        if (job.valid())
            job.wait();
    }
    bool preparing() const override { return pending || job.valid(); }
    bool keyPressed(const juce::KeyPress &k) override {
        if (k == juce::KeyPress::spaceKey) {
            play.onClick();
            return true;
        }
        return EditorPanel::keyPressed(k);
    }
    void paint(Graphics &g) override {
        EditorPanel::paint(g);
        auto *t = selected();
        if (!t)
            return;
        auto &s = ctx.style;
        caption(g, t->name + "   /   " + t->classification.label(), trackLabel, s.ink, 16, true);
        g.setColour(s.panel);
        g.fillRect(wave);
        auto area = wave.reduced(12, 4);
        auto top = area.removeFromTop(19);
        caption(g, "WHOLE TRACK", top, s.muted, 11, true);
        caption(g, timeLabel(std::max(0., start)) + "  /  " + timeLabel(seconds(t->data)), top, s.ink, 11, false,
                Justification::centredRight);
        auto hi = t->data["waveMax"], lo = t->data["waveMin"];
        double total = std::max(.001, seconds(t->data));
        g.setColour(s.selection);
        g.fillRect(area.getX() + (int)(std::max(0., start) / total * area.getWidth()), area.getY(),
                   (int)(std::min(12., total) / total * area.getWidth()), area.getHeight());
        g.setColour(s.accent);
        for (int i = 0; i < area.getWidth() && hi.size() > 0; ++i) {
            int b = i * hi.size() / area.getWidth();
            g.drawVerticalLine(area.getX() + i, (float)(area.getCentreY() - .5 * area.getHeight() * (double)hi[b]),
                               (float)(area.getCentreY() - .5 * area.getHeight() * (double)lo[b] + 1));
        }
        if (!clipping) {
            for (auto key : {"sibilants", "plosives"}) {
                auto marks = t->data[key];
                bool quChiYin = String(key) == "sibilants";
                auto v = value(t->plan["dengHuaQi"]);
                bool applied =
                    enabled(t->plan["dengHuaQi"]) && (double)v["tone"] > 0 && (bool)v[quChiYin ? "quChiYin" : "quPenMai"];
                g.setColour(applied ? s.amber : s.muted);
                for (int i = 0; i < marks.size(); ++i) {
                    int x = area.getX() + (int)((double)marks[i]["start"] / total * area.getWidth());
                    auto y = quChiYin ? area.getY() : area.getBottom() - 12;
                    g.drawVerticalLine(x, y, y + 12);
                    caption(g, quChiYin ? "S" : "P", {x + 2, y, 13, 12}, applied ? s.amber : s.muted, 10, true);
                }
            }
        }
        if (audio) {
            auto field = [&](Rectangle<int> a, String title, String val) {
                g.setColour(s.panel);
                g.fillRect(a.reduced(2));
                a.reduce(11, 4);
                caption(g, title, a.removeFromTop(16), s.muted, 11, true);
                caption(g, val, a, s.ink, 17, true);
            };
            auto a = metrics;
            int w = a.getWidth() / 4;
            auto &r = *audio;
            field(a.removeFromLeft(w), "BEFORE  /  RMS", unitLabel(r.before.rms, " dB"));
            field(a.removeFromLeft(w), "AFTER  /  RMS", unitLabel(r.after.rms, " dB"));
            field(a.removeFromLeft(w), clipping ? "PEAK REDUCTION" : "TRUE PEAK",
                  unitLabel(clipping ? r.clip.reduction : r.after.peak, clipping ? " dB" : " dBTP"));
            field(a, "LOUDNESS MATCH", unitLabel(20 * std::log10(r.sound.yinLiangPiPeiGain), " dB"));
        }
        for (int i = 0; i < dynamicSwitch.size(); ++i) {
            auto a = dynamicSwitch[i]->getBounds();
            auto marks = t->data[i == 0 ? "resonances" : i == 1 ? "sibilants" : "plosives"];
            String text = String(marks.size()) + (i ? " events" : " bands");
            if (marks.size())
                text += "  /  " + unitLabel(marks[0]["hz"], " Hz");
            caption(g, text, a.translated(0, a.getHeight() + 3).withHeight(18), s.muted, 12, false,
                    Justification::centred);
        }
        if (source.isVisible())
            for (int i = 0; i < volumes.size(); ++i)
                caption(g, micNames[i], volumes[i]->getBounds().translated(0, -17).withHeight(16), s.muted, 12,
                        false, Justification::centred);
        if (clipping && audio) {
            auto a = extra.reduced(12, 4);
            caption(g, "REMOVED SIGNAL", a.removeFromTop(20), s.muted, 11, true);
            auto &b = audio->sound.before.front();
            auto &f = audio->sound.after.front();
            double peak = 0;
            for (size_t i = 0; i < f.size(); ++i)
                peak = std::max(peak, std::abs(f[i] - b[i]));
            g.setColour(s.amber);
            for (int x = 0; x < a.getWidth() && !f.empty(); ++x) {
                double max = 0;
                size_t end = (x + 1) * f.size() / a.getWidth();
                for (size_t i = x * f.size() / a.getWidth(); i < end; ++i)
                    max = std::max(max, std::abs(f[i] - b[i]));
                float h = (float)(a.getHeight() * .45 * max / std::max(1.e-8, peak));
                g.drawVerticalLine(a.getX() + x, a.getCentreY() - h, a.getCentreY() + h + 1);
            }
        }
    }
    void mouseDown(const juce::MouseEvent &e) override { moveStretch(e); }
    void mouseDrag(const juce::MouseEvent &e) override { moveStretch(e); }

  private:
    bool clipping;
    ResponsePlot plot;
    juce::OwnedArray<ProcessCard> cards;
    juce::OwnedArray<juce::TextButton> dynamicSwitch;
    juce::OwnedArray<juce::Slider> depths, volumes;
    StringArray micNames;
    String sourceGroup;
    juce::TextButton source{"SOURCE"};
    juce::TextButton loop{"LOOP"}, before{"BEFORE"}, after{"AFTER"}, delta{"DELTA"}, yinLiangPiPei{"GAIN MATCH"},
        play{"▶"_js}, reset{"RESET"};
    Rectangle<int> trackLabel, wave, metrics, extra;
    OriginalPlayer player;
    std::future<DengHuaQiAudition> job;
    std::shared_ptr<DengHuaQiAudition> audio;
    std::atomic<unsigned> revision{0};
    unsigned submitted = 0;
    bool pending = true, refreshNeeded = false;
    int mode = 1;
    bool deltaInstalled = false;
    double start = -1;
    void layout(Rectangle<int> a) override {
        auto row = a.removeFromTop(32);
        for (auto *b : {&play, &yinLiangPiPei, &delta, &after, &before, &loop})
            if (b->isVisible())
                b->setBounds(row.removeFromRight(b == &yinLiangPiPei ? 96 : 65).reduced(2));
        trackLabel = row;
        a.removeFromTop(7);
        wave = a.removeFromTop(std::clamp(a.getHeight() / 8, 52, 106));
        a.removeFromTop(7);
        metrics = a.removeFromBottom(60);
        a.removeFromBottom(6);
        auto bottom =
            a.removeFromBottom(clipping ? std::min(126, a.getHeight() / 3) : std::min(170, a.getHeight() / 3));
        extra = bottom;
        a.removeFromBottom(6);
        auto left = a.removeFromLeft(std::clamp(a.getWidth() / 3, 200, 470));
        a.removeFromLeft(8);
        plot.setBounds(a);
        reset.setBounds(left.removeFromBottom(25).removeFromRight(78));
        if (clipping)
            cards[0]->setBounds(left);
        else {
            cards[0]->setBounds(left.removeFromTop(left.getHeight() / 2));
            cards[1]->setBounds(left.removeFromLeft(left.getWidth() / 2));
            cards[2]->setBounds(left);
        }
        if (source.isVisible()) {
            auto mic = bottom.removeFromRight(bottom.getWidth() * 2 / 5);
            source.setBounds(mic.removeFromTop(24).removeFromLeft(98));
            mic.removeFromTop(18);
            int w = mic.getWidth() / volumes.size();
            for (auto *knob : volumes)
                knob->setBounds(mic.removeFromLeft(w).reduced(2));
        }
        int w = bottom.getWidth() / 3;
        for (int i = 0; i < dynamicSwitch.size(); ++i) {
            auto box = bottom.removeFromLeft(w).reduced(3);
            dynamicSwitch[i]->setBounds(box.removeFromTop(24));
            box.removeFromTop(22);
            depths[i]->setBounds(box);
        }
    }
    void styleDial(juce::Slider &dial, double min, double max, String suffix) {
        addAndMakeVisible(dial);
        dial.setSliderStyle(juce::Slider::RotaryVerticalDrag);
        dial.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 80, 18);
        dial.setRange(min, max, .1);
        dial.setNumDecimalPlacesToDisplay(1);
        dial.setTextValueSuffix(suffix);
    }
    void moveStretch(const juce::MouseEvent &e) {
        if (!wave.contains(e.getMouseDownPosition()) || !selected())
            return;
        double total = seconds(selected()->data);
        start = std::clamp((e.x - wave.getX()) * total / std::max(1, wave.getWidth()) - 6., 0.,
                           std::max(0., total - 12));
        request();
    }
    void setEQ(String key, var x) {
        if (auto *t = selected()) {
            auto u = t->plan["dengHuaQi"]["user"].clone();
            if (!u.isObject())
                u = object();
            put(u, key, x);
            update(t->name, "dengHuaQi", u);
        }
    }
    void update(String name, String key, const var &u) {
        for (auto &t : ctx.review.tracks)
            if (t.name == name ||
                (key == "hpf" && t.sourceGroup == sourceGroup && types()[t.classification.type].name != "Kick")) {
                if (u.getDynamicObject() && !u.getDynamicObject()->getProperties().isEmpty())
                    write(t.name, key, u.clone());
                else if (auto *entry = draft.getProperty(t.name, {}).getDynamicObject()) {
                    entry->removeProperty(key);
                    if (entry->getProperties().isEmpty())
                        draft.getDynamicObject()->removeProperty(t.name);
                }
                if (t.name == ctx.selected) {
                    t.plan = t.plan.clone();
                    auto op = t.plan[juce::Identifier(key)];
                    auto v = op["proposed"].clone();
                    overlayProperties(v, u);
                    put(op, "user", u.clone());
                    put(op, "value", v);
                }
            }
        refreshNeeded = true;
        request();
    }
    void writeSource(String key, var v) {
        auto m = draft["dengHuaQiSource"].getProperty(sourceGroup, {}).clone();
        if (!m.isObject())
            m = object();
        put(m, key, v);
        write("dengHuaQiSource", sourceGroup, m);
        request();
    }
    void request() {
        ++revision;
        pending = true;
        repaint();
    }
    void refresh() {
        plot.track = selected();
        if (!plot.track)
            return;
        for (auto *card : cards)
            card->show(plot.track->plan[juce::Identifier(card->getName())]);
        auto v = value(plot.track->plan["dengHuaQi"]);
        int i = 0;
        for (auto *b : dynamicSwitch) {
            String k = i == 0 ? "gongZhenYiZhi" : i == 1 ? "quChiYin" : "quPenMai";
            b->setToggleState((bool)v[juce::Identifier(k)], juce::dontSendNotification);
            b->setEnabled(i == 0 || (bool)v["voice"]);
            depths[i]->setEnabled(b->isEnabled());
            depths[i]->setValue(v[juce::Identifier(k + "Db")], juce::dontSendNotification);
            ++i;
        }
        for (int j = 0; j < dynamicSwitch.size(); ++j) {
            auto name = StringArray{"Resonance", "Sibilance", "Plosives"}[j];
            String detail;
            for (auto &w : plot.track->warnings)
                if (w.name == name)
                    detail = w.detail;
            if (detail.isEmpty())
                detail = "No measured " + name.toLowerCase() + " events";
            dynamicSwitch[j]->setTooltip(detail);
            depths[j]->setTooltip(detail);
        }
        plot.repaint();
        repaint();
    }
    void updateMode(bool newAudio = false) {
        before.setToggleState(mode == 0, juce::dontSendNotification);
        after.setToggleState(mode == 1, juce::dontSendNotification);
        delta.setToggleState(mode == 2, juce::dontSendNotification);
        if (!audio)
            return;
        yinLiangPiPei.setEnabled(mode != 2);
        if (!newAudio && player.prepared() && !deltaInstalled && mode != 2) {
            player.compare(mode == 1, yinLiangPiPei.getToggleState());
            return;
        }
        deltaInstalled = mode == 2;
        if (mode == 2) {
            auto d = std::make_shared<Audition>(audio->sound);
            d->after = difference(d->after, d->before);
            player.install(d, true, false, loop.getToggleState());
        } else
            player.install(std::shared_ptr<const Audition>(audio, &audio->sound), mode == 1,
                           yinLiangPiPei.getToggleState(), loop.getToggleState());
    }
    void timerCallback() override {
        if (refreshNeeded) {
            applyPlans(ctx.review, ctx.session, draft);
            refreshNeeded = false;
            refresh();
        }
        if (job.valid() && job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                auto r = job.get();
                if (submitted == revision) {
                    audio = std::make_shared<DengHuaQiAudition>(std::move(r));
                    start = audio->sound.start;
                    plot.audition = audio.get();
                    plot.repaint();
                    updateMode(true);
                    play.setEnabled(true);
                    inform(timeLabel(start) + " – "_js +
                           timeLabel(start + audio->sound.before.front().size() / audio->sound.rate));
                    repaint();
                }
            } catch (const std::exception &e) {
                if (submitted == revision)
                    inform(e.what());
            }
        }
        if (pending && !job.valid() && selected()) {
            pending = false;
            submitted = revision.load();
            auto s = ctx.session;
            auto r = ctx.review;
            auto prefs = ctx.settings;
            auto t = *selected();
            auto monitor = draft["dengHuaQiSource"].getProperty(sourceGroup, {}).clone();
            inform("Preparing comparison…"_js);
            job = std::async(std::launch::async,
                             [this, s, r, prefs, t, monitor, at = start, clip = clipping, token = submitted] {
                                 return processAudition(s, r, t, prefs, clip, monitor, at, 12,
                                                        [this, token] { return token != revision; });
                             });
        }
    }
};
} // namespace
std::unique_ptr<EditorPanel> makeDengHuaQiEditor(EditorContext ctx, Page p) {
    return std::make_unique<DengHuaQiEditor>(std::move(ctx), p);
}
} // namespace qianzou::ui
