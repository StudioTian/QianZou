#include "Editors.h"
#include "OriginalPlayer.h"

namespace qianzou::ui {
namespace {
class LevelEditor final : public EditorPanel, private juce::Timer, public juce::TooltipClient {
  public:
    explicit LevelEditor(EditorContext c) : EditorPanel(std::move(c), Page::tiaoPingQi) {
        const auto *t = selected();
        if (!t)
            return;
        ctx.selected = t->name;
        player.select(ctx.session.trackRoot.getChildFile(t->sourceName()));
        for (auto *b : {&power, &phrases, &words, &phraseView, &wordView, &loop, &before, &after, &yinLiangPiPei, &play,
                        &original, &scale, &reset, &manage})
            addAndMakeVisible(b);
        for (auto *b : {&phraseView, &wordView, &loop, &yinLiangPiPei, &original, &scale}) {
            b->setClickingTogglesState(true);
            b->setToggleState(b != &original && b != &scale, juce::dontSendNotification);
            b->onClick = [this] {
                player.setLoop(loop.getToggleState());
                mode();
            };
        }
        power.onClick = [this] { set("enabled", !enabled(selected()->plan["tiaoPingQi"])); };
        phrases.onClick = [this] { set("phrases", !phrases.getToggleState()); };
        words.onClick = [this] { set("words", !words.getToggleState()); };
        before.onClick = [this] {
            listenAfter = false;
            mode();
        };
        after.onClick = [this] {
            listenAfter = true;
            mode();
        };
        play.onClick = [this] {
            if (audio) {
                auto res = player.toggle();
                if (res.failed())
                    inform(res.getErrorMessage());
            }
        };
        reset.onClick = [this] { update({}); };
        addAndMakeVisible(presets);
        presets.onChange = [this] {
            auto name = presets.getText();
            auto u = tiaoPingQiPresets().contains(name) ? tiaoPingQiSettings(name) : juce::JSON::parse(presetFile(name));
            if (u.isObject()) {
                put(u, "preset", name);
                put(u, "enabled", enabled(selected()->plan["tiaoPingQi"]));
                update(u);
            }
        };
        manage.onClick = [this] { presetMenu(); };
        addChildComponent(nameEntry);
        for (int i = 0; i < 6; ++i) {
            auto v = value(t->plan["tiaoPingQi"]);
            double max = i == 2 ? 24 : i == 5 ? 18 : 100;
            auto *k = knobs.add(new ProposalKnob(ctx.style, labels[i], 0, max, max == 100 ? 1. : .1, v[fields[i]],
                                                 v[fields[i]], max == 100 ? " %" : " dB"));
            addAndMakeVisible(k);
            k->onValueChange = [this, k, i] { set(fields[i], k->getValue()); };
        }
        refresh();
        mode();
        startTimerHz(20);
    }
    bool preparing() const override { return pending || job.valid(); }
    ~LevelEditor() override {
        stopTimer();
        if (job.valid())
            job.wait();
    }
    void layout(Rectangle<int> a) override {
        auto header = Rectangle<int>(getWidth() / 2, 21, getWidth() / 2 - 20, 30);
        for (auto *b : {&loop, &before, &after, &yinLiangPiPei, &play})
            b->setBounds(header.removeFromLeft(std::min(header.getWidth(), b == &yinLiangPiPei ? 106 : 76)).reduced(2));
        title = a.removeFromTop(27);
        overview = a.removeFromTop(std::min(91, a.getHeight() / 8));
        a.removeFromTop(10);
        auto left = a.removeFromLeft(std::clamp(a.getWidth() / 4, 220, 350));
        a.removeFromLeft(14);
        auto presetRow = left.removeFromTop(32);
        manage.setBounds(presetRow.removeFromRight(54).reduced(1));
        presets.setBounds(presetRow.reduced(1));
        nameEntry.setBounds(presets.getBounds());
        auto on = left.removeFromTop(36);
        reset.setBounds(on.removeFromRight(72).reduced(2));
        power.setBounds(on.reduced(2));
        for (int j = 0; j < 2; ++j) {
            left.removeFromTop(12);
            auto row = left.removeFromTop(30);
            (j ? wordView : phraseView).setBounds(row.removeFromRight(57).reduced(1));
            (j ? words : phrases).setBounds(row.reduced(1));
            auto controls = left.removeFromTop(std::clamp(getHeight() / 8, 63, 101));
            for (int i = 0; i < 3; ++i) {
                auto slot = controls.removeFromLeft(controls.getWidth() / (3 - i));
                knobs[j * 3 + i]->setBounds(slot.withTrimmedTop(17).reduced(2));
            }
        }
        vu = left.removeFromTop(std::min(105, left.getHeight()));
        auto row = a.removeFromTop(30);
        scale.setBounds(row.removeFromRight(77).reduced(1));
        original.setBounds(row.removeFromRight(104).reduced(1));
        legend = row;
        plot = a.reduced(0, 8);
    }
    void paint(Graphics &g) override {
        EditorPanel::paint(g);
        if (!selected())
            return;
        auto &s = ctx.style;
        caption(g, selected()->name + "   /   " + selected()->classification.label(), title, s.ink, 16, true);
        g.setColour(s.panel);
        g.fillRect(overview);
        g.fillRect(plot);
        g.fillRect(vu);
        for (auto *k : knobs)
            caption(g, k->text, k->getBounds().translated(0, -16).withHeight(16), s.muted, 12, false,
                    Justification::centred);
        if (!audio || audio->sound.before.empty())
            return;
        auto &ride = audio->ride;
        auto &snd = audio->sound;
        double duration = snd.before[0].size() / snd.rate;
        double span = std::min(duration, 12.);
        start = std::clamp(start, 0., duration - span);
        auto x = [&](double t) { return plot.getX() + float((t - start) * plot.getWidth() / span); };
        auto y = [&](double db) {
            return plot.getCentreY() - float(std::clamp(db, -24., 24.) * plot.getHeight() / 50);
        };
        const auto &samples = (original.getToggleState() ? snd.before : snd.after)[0];
        auto drawWave = [&](Rectangle<int> bounds, double first, double seconds) {
            g.setColour(s.muted.withAlpha(.60f));
            for (int px = 0; px < bounds.getWidth(); ++px) {
                int a = (int)((first + seconds * px / bounds.getWidth()) * snd.rate),
                    b = std::min((int)samples.size(),
                                 (int)((first + seconds * (px + 1) / bounds.getWidth()) * snd.rate));
                double pk = 0;
                for (int n = a; n < b; n += std::max(1, (b - a) / 30))
                    pk = std::max(pk, std::abs(samples[n]));
                if (scale.getToggleState())
                    pk = std::clamp((powerDb(pk * pk) + 55) / 55, 0., 1.);
                float h = float(std::min(1., pk) * bounds.getHeight() * .47);
                g.drawVerticalLine(bounds.getX() + px, bounds.getCentreY() - h, bounds.getCentreY() + h + .5f);
            }
        };
        drawWave(overview, 0, duration);
        g.setColour(s.accent);
        g.drawRect(overview.withX(overview.getX() + int(start / duration * overview.getWidth()))
                       .withWidth(std::max(1, int(span / duration * overview.getWidth()))));
        caption(g, ride.counts().toUpperCase(), legend, s.ink, 14, true);
        juce::Graphics::ScopedSaveState saved(g);
        if (phraseView.getToggleState())
            for (auto &p : ride.phrases) {
                auto a = Rectangle<float>::leftTopRightBottom(x(p.start), float(plot.getY()), x(p.end),
                                                              float(plot.getBottom()))
                             .getIntersection(plot.toFloat());
                if (a.isEmpty())
                    continue;
                g.setColour(s.accent.withAlpha(.085f));
                g.fillRect(a);
                g.setColour(s.accent);
                g.drawHorizontalLine(juce::roundToInt(y(p.db)), a.getX(), a.getRight());
                caption(g, dbLabel(p.db) + " dB", a.toNearestInt().reduced(6).withHeight(20), s.accent, 12, true);
            }
        for (int i = 0; i <= 4; ++i) {
            float px = plot.getX() + i * plot.getWidth() / 4.f;
            g.setColour(s.line.withAlpha(.45f));
            g.drawVerticalLine((int)px, float(plot.getY()), float(plot.getBottom()));
            caption(g, timeLabel(start + span * i / 4.),
                    {int(std::min(px, float(plot.getRight() - 48))) + 2, plot.getBottom() - 19, 46, 17}, s.muted,
                    11);
        }
        drawWave(plot, start, span);
        if (wordView.getToggleState()) {
            juce::Path path;
            for (int i = 0; i < plot.getWidth(); ++i) {
                auto db = powerDb(std::pow(envelopeGain(ride.points, start + i * span / plot.getWidth()), 2));
                auto py = y(db);
                if (i)
                    path.lineTo(float(plot.getX() + i), py);
                else
                    path.startNewSubPath(float(plot.getX()), py);
            }
            g.setColour(s.amber);
            g.strokePath(path, juce::PathStrokeType(2.f));
            for (auto &w : ride.words) {
                auto mid = (w.start + w.end) * .5;
                if (mid < start || mid > start + span)
                    continue;
                float py = y(powerDb(std::pow(envelopeGain(ride.points, mid), 2)));
                g.fillEllipse(x(mid) - 3, py - 3, 6, 6);
                if ((w.end - w.start) * plot.getWidth() / span > 38)
                    caption(g, dbLabel(w.db), {int(x(mid)) - 23, int(py) + 4, 46, 14}, s.amber, 10, false,
                            Justification::centred);
                if (w.breath)
                    g.fillRect(x(w.start), float(plot.getBottom() - 6), x(w.end) - x(w.start), 4.f);
            }
        }
        double pos = player.position();
        if (pos >= start && pos < start + span) {
            g.setColour(s.ink);
            g.drawVerticalLine((int)x(pos), float(plot.getY()), float(plot.getBottom()));
        }
        auto v = vu.reduced(10);
        caption(g, "VOCAL VU    /    0 VU = −18 dBFS"_js, v.removeFromTop(20), s.muted, 11, true);
        size_t at = (size_t)std::clamp(pos * snd.rate, 0., double(samples.size() - 1));
        auto end = std::min(at + (size_t)(snd.rate * .3), samples.size());
        for (int j = 0; j < 2; ++j) {
            auto row = v.removeFromTop(25);
            caption(g, j ? "AFTER" : "BEFORE", row.removeFromLeft(58), s.muted, 11, true);
            auto &ch = (j ? snd.after : snd.before)[0];
            double e = 0;
            for (auto n = at; n < end; n += 8)
                e += ch[n] * ch[n];
            auto db = powerDb(e / std::max(1., std::ceil((end - at) / 8.))) + 18;
            g.setColour(s.line);
            g.drawHorizontalLine(row.getCentreY(), float(row.getX()), float(row.getRight()));
            auto px = row.getX() + row.getWidth() * std::clamp((db + 20) / 23., 0., 1.);
            g.setColour(j ? s.accent : s.amber);
            g.drawLine(float(px - 3), float(row.getBottom() - 3), float(px), float(row.getY() + 3), 2);
        }
    }
    void mouseDown(const juce::MouseEvent &e) override {
        if (!audio)
            return;
        double d = audio->sound.before[0].size() / audio->sound.rate;
        if (overview.contains(e.getPosition())) {
            start = std::clamp((e.x - overview.getX()) * d / overview.getWidth() - 6., 0., std::max(0., d - 12));
            repaint();
            return;
        }
        if (!plot.contains(e.getPosition()))
            return;
        double t = cursor(e.x);
        drag = -1;
        for (int i = 0; i < (int)audio->ride.phrases.size(); ++i) {
            auto p = audio->ride.phrases[i];
            if (t >= p.start && t < p.end) {
                drag = i;
                dragDb = p.db;
                break;
            }
        }
    }
    void mouseUp(const juce::MouseEvent &e) override {
        if (!audio || !plot.contains(e.getMouseDownPosition()))
            return;
        if (drag >= 0 && e.mouseWasDraggedSinceMouseDown()) {
            manual(drag, dragDb - e.getDistanceFromDragStartY() * (e.mods.isCtrlDown() ? .025 : .12));
        } else if (e.getNumberOfClicks() == 1) {
            player.seek(cursor(e.x));
            if (!player.playing())
                play.onClick();
        }
        drag = -1;
    }
    void mouseDoubleClick(const juce::MouseEvent &e) override {
        if (plot.contains(e.getPosition()) && drag >= 0)
            manual(drag, {});
    }
    String getTooltip() override {
        if (audio && plot.contains(getMouseXYRelative()))
            for (auto &w : audio->ride.words) {
                auto t = cursor(getMouseXYRelative().x);
                if (w.start <= t && t < w.end)
                    return String(w.breath ? "Breath" : "Word") + "  " + dbLabel(w.db) + " dB, combined ride " +
                           dbLabel(powerDb(std::pow(envelopeGain(audio->ride.points, t), 2))) + " dB";
            }
        return audio ? audio->ride.summary() : String{};
    }

  private:
    juce::TextButton power{"LEVELER"}, phrases{"PHRASES"}, words{"WORDS"}, phraseView{"VIEW"}, wordView{"VIEW"},
        before{"BEFORE"}, after{"AFTER"}, loop{"LOOP"}, yinLiangPiPei{"GAIN MATCH"}, play{"Play"}, original{"Leveled"},
        scale{"Wave"}, reset{"RESET"}, manage{"More…"_js};
    juce::ComboBox presets;
    juce::TextEditor nameEntry;
    juce::OwnedArray<ProposalKnob> knobs;
    static constexpr const char *fields[]{"up", "down", "range", "wordUp", "wordDown", "breaths"};
    static constexpr const char *labels[]{"Up", "Down", "Range", "Up", "Down", "Breaths"};
    Rectangle<int> title, overview, plot, vu, legend;
    OriginalPlayer player;
    bool listenAfter = true, pending = false;
    double start = 0, dragDb = 0;
    int drag = -1;
    std::future<TiaoPingQiAudition> job;
    std::shared_ptr<TiaoPingQiAudition> audio;
    File presetFile(String name) const {
        return ctx.settings.home.getChildFile("tiaoPingQi_presets").getChildFile(safeName(name) + ".yaml");
    }
    void mode() {
        before.setToggleState(!listenAfter, juce::dontSendNotification);
        after.setToggleState(listenAfter, juce::dontSendNotification);
        player.compare(listenAfter, yinLiangPiPei.getToggleState());
        original.setButtonText(original.getToggleState() ? "Original" : "Leveled");
        scale.setButtonText(scale.getToggleState() ? "dB" : "Wave");
        repaint();
    }
    double cursor(int x) const {
        double d = audio->sound.before[0].size() / audio->sound.rate;
        return std::clamp(start + std::min(d, 12.) * (x - plot.getX()) / std::max(1, plot.getWidth()), 0., d);
    }
    void update(var u) {
        editTiaoPingQi(draft, ctx.review, *selected(), u);
        applyPlans(ctx.review, ctx.session, draft);
        refresh();
    }
    void set(String key, var v) {
        auto u = selected()->plan["tiaoPingQi"]["user"].clone();
        if (!u.isObject())
            u = object();
        put(u, key, v);
        if (key != "enabled" && key != "preset")
            put(u, "preset", "Custom");
        update(u);
    }
    void manual(int index, var db) {
        auto m = value(selected()->plan["tiaoPingQi"])["manual"].clone();
        if (!m.isObject())
            m = object();
        auto id = "p" + String(index);
        if (db.isVoid())
            m.getDynamicObject()->removeProperty(id);
        else {
            auto edit = object();
            put(edit,"db",std::clamp((double)db,-24.,24.));
            put(edit,"strength",value(selected()->plan["tiaoPingQi"])[(double)db>0?"up":"down"]);
            put(m,id,edit);
        }
        set("manual", m);
    }
    void refresh() {
        auto op = selected()->plan["tiaoPingQi"], v = value(op);
        presets.clear(juce::dontSendNotification);
        auto list = tiaoPingQiPresets();
        for (auto f :
             ctx.settings.home.getChildFile("tiaoPingQi_presets").findChildFiles(File::findFiles, false, "*.yaml"))
            list.addIfNotAlreadyThere(f.getFileNameWithoutExtension());
        presets.addItemList(list, 1);
        presets.setText(v["preset"].toString(), juce::dontSendNotification);
        power.setToggleState(enabled(op), juce::dontSendNotification);
        phrases.setToggleState(v["phrases"], juce::dontSendNotification);
        words.setToggleState(v["words"], juce::dontSendNotification);
        for (int i = 0; i < knobs.size(); ++i)
            knobs[i]->setValue(v[fields[i]], juce::dontSendNotification);
        pending = true;
        inform("Preparing vocal…"_js);
    }
    void presetMenu() {
        auto name = presets.getText();
        bool own = presetFile(name).existsAsFile() && !tiaoPingQiPresets().contains(name);
        juce::PopupMenu m;
        m.addItem(1, "Save", own);
        m.addItem(2, "Save as…"_js);
        m.addItem(3, "Rename…"_js, own);
        m.addItem(4, "Delete", own);
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&manage),
                        [self = SafePointer<LevelEditor>(this), name](int action) {
                            if (!self || !action)
                                return;
                            if (action == 4) {
                                if (self->presetFile(name).moveToTrash())
                                    self->set("preset", "Custom");
                                return;
                            }
                            auto store = [self, name, action](String n) {
                                if (!self || n.isEmpty() || n != safeName(n) ||
                                    tiaoPingQiPresets().contains(n, true) || n == "Custom")
                                    return;
                                auto dest = self->presetFile(n);
                                if (action != 1 && dest.exists()) {
                                    self->inform("A preset with that name exists.");
                                    return;
                                }
                                auto v = value(self->selected()->plan["tiaoPingQi"]).clone();
                                v.getDynamicObject()->removeProperty("manual");
                                put(v, "preset", n);
                                bool ok =
                                    action == 3 ? self->presetFile(name).moveFileTo(dest) : saveJson(dest, v);
                                if (ok) {
                                    put(v, "preset", n);
                                    self->update(v);
                                } else
                                    self->inform("Could not save preset.");
                            };
                            if (action == 1) {
                                store(name);
                                return;
                            }
                            self->nameEntry.setVisible(true);
                            self->nameEntry.toFront(true);
                            self->nameEntry.setText(action == 3 ? name : String{});
                            self->nameEntry.grabKeyboardFocus();
                            self->nameEntry.onReturnKey = [self, store] {
                                if (self) {
                                    auto n = self->nameEntry.getText().trim();
                                    self->nameEntry.setVisible(false);
                                    store(n);
                                }
                            };
                            self->nameEntry.onEscapeKey = [self] {
                                if (self)
                                    self->nameEntry.setVisible(false);
                            };
                        });
    }
    void timerCallback() override {
        if (job.valid() && job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                auto result = job.get();
                if (!pending) {
                    audio = std::make_shared<TiaoPingQiAudition>(std::move(result));
                    player.install(std::shared_ptr<const Audition>(audio, &audio->sound), listenAfter,
                                   yinLiangPiPei.getToggleState(), loop.getToggleState());
                    inform(audio->ride.points.empty() ? "Nothing to even out." : audio->ride.summary());
                }
            } catch (const std::exception &e) {
                inform(String::fromUTF8(e.what()));
            }
        }
        if (pending && !job.valid()) {
            pending = false;
            job = std::async(std::launch::async, [r = ctx.review, s = ctx.session, p = ctx.settings,
                                                  t = *selected()] { return tiaoPingQiAudition(s, r, t, p); });
        }
        play.setEnabled(bool(audio));
        play.setButtonText((player.playing() ? "■ "_js : "▶ "_js) + timeLabel(player.position()));
        repaint();
    }
};
} // namespace
std::unique_ptr<EditorPanel> makeTiaoPingQiEditor(EditorContext c) {
    return std::make_unique<LevelEditor>(std::move(c));
}
} // namespace qianzou::ui
