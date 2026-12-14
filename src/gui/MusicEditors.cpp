#include "Editors.h"
#include "OriginalPlayer.h"
#include "core/HunYinQi.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <future>
#include <map>
#include <optional>
#include <set>

namespace qianzou::ui {
namespace {
class NotesPanel final : public EditorPanel {
    juce::TextEditor documents, message, decisions;
    juce::TextButton read{"Read again"};
    Rectangle<int> documentsTitle, messageTitle, decisionsTitle;
    void update() {
        auto music = musicalDecisions(ctx.session.musicalAnalysis, draft);
        auto notes = music["notes"];
        StringArray lines;
        for (auto [field, label] : {std::pair{"bpm", "Tempo"},
                                    {"key", "Key"},
                                    {"goodTake", "Good take"},
                                    {"excludeTake", "Do not use take"}})
            if (notes.hasProperty(field))
                lines.add(displayText(label) + "   " + displayText(notes[field].toString()));
        for (int i = 0; i < notes["excludeTracks"].size(); ++i)
            lines.add(displayText("Do not use") + "   " + notes["excludeTracks"][i].toString());
        if (notes.hasProperty("numerator"))
            lines.add(displayText("Metre") + "   " + notes["numerator"].toString() + "/" + notes["denominator"].toString());
        for (int i = 0; i < notes["markers"].size(); ++i) {
            auto v = notes["markers"][i];
            lines.add(timeLabel(v["at"]) + "   " + v["name"].toString());
        }
        for (int i = 0; i < notes["changes"].size(); ++i) {
            auto v = notes["changes"][i];
            lines.add((v.hasProperty("at") ? timeLabel(v["at"]) : displayText("Bar") + " " + v["bar"].toString()) + "   " +
                      displayText(v["bpm"].toString()) + " BPM");
        }
        decisions.setText(lines.isEmpty() ? displayText("No musical directions found.") : lines.joinIntoString("\n"),
                          false);
        StringArray texts;
        for (int i = 0; i < music["documents"].size(); ++i) {
            auto d = music["documents"][i];
            texts.add(d["name"].toString() + "\n\n" + d["text"].toString());
        }
        documents.setText(texts.isEmpty() ? displayText("No session documents.") : texts.joinIntoString("\n\n"), false);
    }

  public:
    explicit NotesPanel(EditorContext c) : EditorPanel(std::move(c), Page::notes) {
        for (auto *e : {&documents, &message, &decisions}) {
            addAndMakeVisible(e);
            e->setMultiLine(true);
            e->setReadOnly(e != &message);
            e->setScrollbarsShown(true);
            e->setFont(font(16));
        }
        message.setTextToShowWhenEmpty(displayText("Paste an email or session message"), ctx.style.muted);
        message.setText(draft["notes"]["message"].toString(), false);
        message.onTextChange = [this] {
            write("notes", "message", message.getText());
            update();
        };
        addAndMakeVisible(read);
        read.onClick = [this] {
            auto docs = readDocuments(ctx.session);
            write("notes", "documents", docs);
            write("notes", "baseline", ctx.session.musicalAnalysis["documentId"]);
            update();
        };
        update();
    }
    void layout(Rectangle<int> a) override {
        a.reduce(std::max(0, (a.getWidth() - 1350) / 2), 8);
        auto right = a.removeFromRight(a.getWidth() / 3);
        a.removeFromRight(20);
        auto h = a.removeFromTop(33);
        read.setBounds(h.removeFromRight(105).reduced(0, 2));
        documentsTitle = h;
        auto bottom = a.removeFromBottom(a.getHeight() * 4 / 10);
        documents.setBounds(a.withTrimmedBottom(12));
        messageTitle = bottom.removeFromTop(28);
        message.setBounds(bottom);
        decisionsTitle = right.removeFromTop(33);
        decisions.setBounds(right);
    }
    void paint(Graphics &g) override {
        EditorPanel::paint(g);
        heading(g, "Session documents", documentsTitle);
        heading(g, "Email or message", messageTitle);
        heading(g, "From Notes", decisionsTitle);
    }
};

Audition listenGroup(const EditorContext &ctx, const Review &r, const String &name, bool processed, double at,
                     double length) {
    const Track *selected = nullptr;
    for (auto &t : r.tracks)
        if (t.name == name)
            selected = &t;
    if (!selected)
        return {};
    auto op = value(selected->plan["duiQi"]);
    auto ref = op[(bool)op["vocal"] ? "guide" : "reference"].toString();
    Audition out;
    out.rate = selected->data["rate"];
    out.start = at;
    auto sum = [&](Audio &bus, const Audio &input) {
        if (input.empty())
            return;
        auto first = (size_t)std::llround(at * out.rate);
        if (input.front().size() <= first)
            return;
        auto n = std::min(input.front().size() - first, (size_t)std::ceil(length * out.rate));
        bus.resize(2);
        for (size_t ch = 0; ch < 2; ++ch) {
            auto &dst = bus[ch];
            dst.resize(std::max(n, dst.size()));
            auto &src = input[std::min(ch, input.size() - 1)];
            for (size_t i = 0; i < n; ++i)
                dst[i] += .5 * src[first + i];
        }
    };
    for (bool aligned : {false, true}) {
        auto copy = r;
        for (auto &t : copy.tracks) {
            t.plan = t.plan.clone();
            if (!aligned) {
                if (auto v = value(t.plan["duiQi"]); v.isObject()) put(v, "enabled", false);
                auto polarity = t.plan["invertTrack"];
                if (polarity.isObject() && !polarity["user"].hasProperty("enabled"))
                    { auto v = value(polarity); put(v, "enabled", false); }
            }
        }
        auto &bus = aligned ? out.after : out.before;
        std::set<String> members, rendered;
        for (auto &t : copy.tracks)
            if (t.name == name || t.name == ref ||
                (!(bool)op["vocal"] && t.enabled && !t.removed && t.joinedTo.isEmpty() &&
                 t.sourceGroup == selected->sourceGroup))
                members.insert(t.name);

        for (auto &t : copy.tracks)
            if (members.count(t.name) && !rendered.count(t.name)) {
                if (processed) {
                    for (auto &stem : renderMixGroup(ctx.session, copy, t, ctx.settings, (int)out.rate, {}))
                        if (members.count(stem.id) && rendered.insert(stem.id).second)
                            sum(bus, stem.after);
                } else {
                    double sr = 0;
                    auto audio = readAudio(ctx.session.trackRoot.getChildFile(t.sourceName()), sr);
                    audio = resample(audio, sr, out.rate);
                    applyTrackPolarity(audio, t);
                    auto v = value(t.plan["duiQi"]);
                    if (aligned && enabled(t.plan["duiQi"])) {
                        if (v["vocal"])
                            duiQiSyllables(audio, out.rate, v["map"]);
                        else
                            applyMicDuiQi(audio, out.rate, v);
                    }
                    sum(bus, audio);
                }
            }
    }
    if (!out.before.empty() && !out.after.empty()) {
        out.matchBefore = true;
        double a = measure(out.before, out.rate, false).integrated, b = measure(out.after, out.rate, false).integrated;
        if (a > silenceDb && b > silenceDb)
            out.yinLiangPiPeiGain = std::pow(10., std::clamp(a - b, -18., 18.) / 20);
    }
    return out;
}

class DuiQiPanel final : public EditorPanel, private juce::Timer {
    juce::ComboBox trackBox, guide;
    juce::Component options;
    juce::OwnedArray<juce::TextButton> solutions;
    std::map<String, String> lastOption;
    juce::ToggleButton applyDuiQi{"Apply"}, flip{"Invert polarity"}, reverse{"Reverse phase"}, yinLiangPiPei{"GAIN MATCH"},
        loop{"LOOP"};
    juce::TextButton processed{"PROCESSED"}, raw{"UNPROCESSED"}, before{"BEFORE"}, after{"AFTER"}, play{"Play"};
    juce::Slider shift, phase, amount, tolerance;
    OriginalPlayer player;
    struct Detail {
        Audition audio;
        std::array<double, 4> gain{};
    };
    std::future<Detail> drawing;
    std::future<Audition> task;
    std::optional<double> queuedStart;
    Detail plotted;
    bool redraw = false;
    unsigned drawingEpoch = 0;
    bool afterOn = true, processOn = false, syncing = false;
    unsigned epoch = 0, submitted = 0;
    Rectangle<int> overview, detail, reasonBox, groupLabel, guideLabel, optionLabel;
    std::vector<std::pair<String, Rectangle<int>>> labels;
    double start = 0, length = 1;
    enum class Drag { none, move, left, right, newBox };
    Drag gesture = Drag::none;
    double downTime = 0, savedStart = 0, savedEnd = 0;
    void invalidate() {
        ++epoch;
        redraw = true;
    }
    void updatePlot() {
        if (drawing.valid() && drawing.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                auto d = drawing.get();
                if (drawingEpoch == epoch) {
                    plotted = std::move(d);
                    repaint();
                }
            } catch (const std::exception &ex) {
                inform(String::fromUTF8(ex.what()));
            }
        }
        if (redraw && !drawing.valid() && selected() && length > 0) {
            redraw = false;
            drawingEpoch = epoch;
            drawing = std::async(std::launch::async,
                                 [c = ctx, name = ctx.selected, proc = processOn, at = start, len = length] {
                                     Detail d;
                                     d.audio = listenGroup(c, c.review, name, proc, at, len);
                                     auto energy = [&](const Audio &a) {
                                         std::array<double, 4> power{};
                                         std::array<double, 3> state{};
                                         const double rate = d.audio.rate;
                                         std::array<double, 3> coeff{};
                                         for (int i = 0; i < 3; ++i)
                                             coeff[i] = 1 - std::exp(-2 * juce::MathConstants<double>::pi *
                                                                     std::array{105., 340., 2000.}[i] / rate);
                                         for (auto &ch : a) {
                                             state.fill(0);
                                             for (auto x : ch) {
                                                 double low = 0;
                                                 for (int j = 0; j < 3; ++j) {
                                                     state[j] += coeff[j] * (x - state[j]);
                                                     double band = state[j] - low;
                                                     power[j] += band * band;
                                                     low = state[j];
                                                 }
                                                 power[3] += (x - low) * (x - low);
                                             }
                                         }
                                         return power;
                                     };
                                     auto a = energy(d.audio.before), b = energy(d.audio.after);
                                     for (int i = 0; i < 4; ++i)
                                         d.gain[i] = powerDb(std::max(1e-12, b[i]) / std::max(1e-12, a[i]));
                                     return d;
                                 });
        }
    }
    const Track *find(String name) const {
        for (auto &t : ctx.review.tracks)
            if (t.name == name)
                return &t;
        return nullptr;
    }
    double duration() const {
        auto t = selected();
        return t && (double)t->data["rate"] > 0 ? (double)t->data["samples"] / (double)t->data["rate"] : 0;
    }
    const Track *selected() const { return find(ctx.selected); }
    void edit(String field, var val) {
        if (syncing || !selected())
            return;
        auto op = selected()->plan["duiQi"], u = op["user"].clone();
        if (!u.isObject())
            u = object();
        if (field == "ms" || field == "phaseHz" || field == "reverse" || field == "invert") {
            for (auto f : {"ms", "phaseHz", "reverse", "invert"})
                if (value(op)["option"].toString() != "USER" || !u.hasProperty(f))
                    put(u, f, value(op)[f]);
            put(u, "option", "USER");
        }
        put(u, field, val);
        if (field != "enabled")
            put(u, "enabled", field != "guide" || val.toString().isNotEmpty());
        write(ctx.selected, "duiQi", u);
        applyPlans(ctx.review, ctx.session, draft);
        sync();
        bool playing = player.playing();
        double at = player.position();
        invalidate();
        if (playing)
            audition(at);
    }
    void sync() {
        syncing = true;
        auto t = selected();
        if (!t) {
            syncing = false;
            return;
        }
        auto op = t->plan["duiQi"], v = value(op);
        bool vocal = v["vocal"];
        for (auto *b : solutions) {
            auto name = b->getButtonText();
            bool available = name == "USER" || name == "AUTO" || v["options"].hasProperty(name);
            b->setEnabled(available);
            b->setToggleState(name == v["option"].toString(), juce::dontSendNotification);
            auto candidate = v["options"].getProperty(name, {});
            b->setTooltip(candidate.hasProperty("gainDb")
                              ? "Summed band " + String((double)candidate["gainDb"], 2) + " dB, correlation " +
                                    String((double)candidate["correlation"], 2)
                              : op["reason"].toString());
        }
        guide.clear(juce::dontSendNotification);
        guide.addItem("No guide", 1);
        if (vocal)
            for (auto &other : ctx.review.tracks)
                if (other.name != t->name && types()[other.classification.type].family == "Vocals")
                    guide.addItem(other.name, guide.getNumItems() + 1);
        guide.setText(v["guide"].toString().isEmpty() ? String("No guide") : v["guide"].toString(),
                      juce::dontSendNotification);
        bool only = v["polarityOnly"];
        shift.setEnabled(!only);
        phase.setEnabled(!only);
        reverse.setEnabled(!only);
        for (auto *c : std::initializer_list<juce::Component *>{&guide, &amount, &tolerance})
            c->setVisible(vocal);
        for (auto *c : std::initializer_list<juce::Component *>{&options, &flip, &reverse, &shift, &phase})
            c->setVisible(!vocal);
        applyDuiQi.setToggleState(enabled(op), juce::dontSendNotification);
        flip.setToggleState(v["invert"], juce::dontSendNotification);
        reverse.setToggleState(v["reverse"], juce::dontSendNotification);
        for (auto [slider, k] :
             {std::pair{&shift, "ms"}, {&phase, "phaseHz"}, {&amount, "amount"}, {&tolerance, "tolerance"}})
            slider->setValue(v[k], juce::dontSendNotification);
        processed.setToggleState(processOn, juce::dontSendNotification);
        raw.setToggleState(!processOn, juce::dontSendNotification);
        after.setToggleState(afterOn, juce::dontSendNotification);
        before.setToggleState(!afterOn, juce::dontSendNotification);
        resized();
        repaint();
        syncing = false;
    }
    void audition(double at) {
        if (!selected() || length <= 0)
            return;
        if (task.valid()) {
            queuedStart = at;
            return;
        }
        auto result = player.duration() > 0 ? juce::Result::ok()
                                            : player.select(ctx.session.trackRoot.getChildFile(ctx.selected));
        if (result.failed()) {
            inform(result.getErrorMessage());
            return;
        }
        inform("Preparing group audition…"_js);
        submitted = epoch;
        task = std::async(std::launch::async, [c = ctx, r = ctx.review, name = ctx.selected, on = processOn, at,
                                               len = length] { return listenGroup(c, r, name, on, at, len); });
    }
    void timerCallback() override {
        updatePlot();
        if (task.valid() && task.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                auto a = task.get();
                if (submitted == epoch && !a.before.empty() && !a.after.empty()) {
                    double at = a.start;
                    player.install(std::make_shared<Audition>(std::move(a)), afterOn, yinLiangPiPei.getToggleState(),
                                   loop.getToggleState());
                    player.seek(at);
                    auto ok = player.playing() ? juce::Result::ok() : player.toggle();
                    inform(ok.getErrorMessage());
                }
            } catch (const std::exception &e) {
                inform(String::fromUTF8(e.what()));
            }
        }
        if (!task.valid() && queuedStart) {
            auto next = *queuedStart;
            queuedStart.reset();
            audition(next);
        }
        play.setEnabled(trackBox.getNumItems() > 0);
        play.setButtonText(player.playing() ? "Stop  " + timeLabel(player.position())
                                            : "Play  " + timeLabel(start));
        if (player.playing())
            repaint();
    }
    void choose() {
        invalidate();
        player.stop();
        queuedStart.reset();
        ctx.selected = trackBox.getText();
        player.select(ctx.selected.isEmpty() ? File{} : ctx.session.trackRoot.getChildFile(ctx.selected));
        auto t = selected();
        if (!t)
            return;
        length = std::min(8., duration());
        start = 0;
        auto hi = t->data["waveMax"];
        if (duration() > 0 && hi.size()) {
            auto span = std::clamp(juce::roundToInt(length * hi.size() / duration()), 1, hi.size());
            double sum = 0, best = -1;
            for (int i = 0; i < hi.size(); ++i) {
                sum += std::pow((double)hi[i], 2);
                if (i >= span)
                    sum -= std::pow((double)hi[i - span], 2);
                if (i + 1 >= span && sum > best) {
                    best = sum;
                    start = (i + 1 - span) * duration() / hi.size();
                }
            }
            start = std::clamp(start, 0., duration() - length);
        }
        sync();
    }
    void drawWave(Graphics &g, const Track *t, Rectangle<int> box, double from, double span, juce::Colour colour) {
        if (!t || box.isEmpty() || span <= 0)
            return;
        auto hi = t->data["waveMax"], lo = t->data["waveMin"];
        double dur = (double)t->data["samples"] / (double)t->data["rate"];
        if (!hi.size() || !lo.size() || dur <= 0)
            return;
        g.setColour(colour);
        for (int i = 0; i < box.getWidth(); ++i) {
            int k = (int)((from + span * i / box.getWidth()) / dur * hi.size());
            if (k < 0 || k >= hi.size())
                continue;
            float mid = (float)box.getCentreY(), scale = box.getHeight() * .46f;
            g.drawVerticalLine(box.getX() + i, mid - scale * (float)(double)hi[k],
                               mid - scale * (float)(double)lo[k] + 1);
        }
    }

  public:
    explicit DuiQiPanel(EditorContext c) : EditorPanel(std::move(c), Page::duiQi) {
        for (auto *v : std::initializer_list<juce::Component *>{
                 &trackBox, &guide, &options, &applyDuiQi, &flip, &reverse, &shift, &phase, &amount, &tolerance,
                 &processed, &raw, &before, &after, &play, &yinLiangPiPei, &loop})
            addAndMakeVisible(v);
        std::map<String, StringArray> groups;
        for (auto &t : ctx.review.tracks)
            if ((bool)value(t.plan["duiQi"])["offered"] && !t.removed)
                groups[types()[t.classification.type].family == "Vocals" ? String("Vocals") : t.sourceGroup].add(
                    t.name);
        for (auto &[name, members] : groups) {
            trackBox.addSectionHeading(name);
            for (auto &id : members)
                trackBox.addItem(id, trackBox.getNumItems() + 1);
        }
        trackBox.setTextWhenNothingSelected("No related microphones or vocals");
        if (!trackBox.getNumItems())
            inform("No related microphones or vocals in the session.");
        if (trackBox.getNumItems()) {
            trackBox.setSelectedId(1, juce::dontSendNotification);
            for (int i = 0; i < trackBox.getNumItems(); ++i)
                if (trackBox.getItemText(i) == ctx.selected)
                    trackBox.setSelectedItemIndex(i, juce::dontSendNotification);
        }
        trackBox.onChange = [this] { choose(); };
        for (String name : {"USER", "AUTO", "A", "B", "C", "D"}) {
            auto *b = solutions.add(new juce::TextButton(name));
            options.addAndMakeVisible(b);
            b->onClick = [this, name] {
                if (!selected())
                    return;
                auto current = value(selected()->plan["duiQi"])["option"].toString();
                auto pick =
                    current == name && lastOption[ctx.selected].isNotEmpty() ? lastOption[ctx.selected] : name;
                lastOption[ctx.selected] = current;
                edit("option", pick);
            };
        }
        guide.onChange = [this] { edit("guide", guide.getSelectedId() == 1 ? String{} : guide.getText()); };
        applyDuiQi.onClick = [this] { edit("enabled", applyDuiQi.getToggleState()); };
        flip.onClick = [this] { edit("invert", flip.getToggleState()); };
        reverse.onClick = [this] { edit("reverse", reverse.getToggleState()); };
        for (auto [s, k, lo, hi, step] : {std::tuple{&shift, "ms", -100., 100., .01},
                                          {&phase, "phaseHz", 0., 1200., 1.},
                                          {&amount, "amount", 0., 100., 1.},
                                          {&tolerance, "tolerance", 0., 160., 1.}}) {
            s->setRange(lo, hi, step);
            s->setSliderStyle(juce::Slider::LinearHorizontal);
            s->setTextBoxStyle(juce::Slider::TextBoxRight, false, 86, 24);
            s->setTextValueSuffix(String(k) == "phaseHz" ? " Hz" : String(k) == "amount" ? " %" : " ms");
            s->onValueChange = [this, s, k] {
                if (!s->isMouseButtonDown())
                    edit(k, s->getValue());
            };
            s->onDragEnd = [this, s, k] { edit(k, s->getValue()); };
        }
        for (auto *b : {&processed, &raw})
            b->onClick = [this, b] {
                processOn = b == &processed;
                bool was = player.playing();
                double at = player.position();
                invalidate();
                sync();
                if (was)
                    audition(at);
            };
        for (auto *b : {&before, &after})
            b->onClick = [this, b] {
                afterOn = b == &after;
                player.compare(afterOn, yinLiangPiPei.getToggleState());
                sync();
            };
        yinLiangPiPei.onClick = [this] { player.compare(afterOn, yinLiangPiPei.getToggleState()); };
        loop.onClick = [this] { player.setLoop(loop.getToggleState()); };
        play.onClick = [this] {
            if (player.playing())
                player.stop();
            else
                audition(start);
        };
        choose();
        startTimerHz(12);
    }
    bool preparing() const override { return (redraw && length > 0 && selected()) || drawing.valid(); }
    bool keyPressed(const juce::KeyPress &key) override {
        if (key == juce::KeyPress::spaceKey) {
            play.triggerClick();
            return true;
        }
        return false;
    }
    void layout(Rectangle<int> a) override {
        a.reduce(std::max(0, (a.getWidth() - 1480) / 2), 6);
        auto toolbar = a.removeFromTop(34);
        for (auto *b :
             std::initializer_list<juce::Button *>{&processed, &raw, &loop, &before, &after, &yinLiangPiPei, &play})
            b->setBounds(toolbar.removeFromLeft(std::min(111, toolbar.getWidth())).reduced(1));
        a.removeFromTop(12);
        groupLabel = a.removeFromTop(21);
        trackBox.setBounds(a.removeFromTop(30));
        a.removeFromTop(10);
        overview = a.removeFromTop(std::min(125, a.getHeight() / 5));
        a.removeFromTop(6);
        detail = a.removeFromTop(std::min(230, a.getHeight() / 3));
        a.removeFromTop(12);
        auto opts = a.removeFromTop(46);
        optionLabel = guideLabel = opts.removeFromTop(16);
        applyDuiQi.setBounds(opts.removeFromLeft(85));
        options.setBounds(opts.removeFromLeft(285));
        auto row = options.getLocalBounds();
        int width = row.getWidth() / 6;
        for (auto *b : solutions)
            b->setBounds(row.removeFromLeft(width).reduced(1, 0));
        guide.setBounds(options.getBounds());
        flip.setBounds(opts.removeFromLeft(145));
        reverse.setBounds(opts.removeFromLeft(145));
        labels.clear();
        auto sliders = a.removeFromTop(53);
        for (auto [s, n] : {std::pair{&shift, "Mic shift"},
                            {&phase, "All-pass frequency"},
                            {&amount, "Syllable alignment"},
                            {&tolerance, "Timing tolerance"}})
            if (s->isVisible()) {
                auto col = sliders.removeFromLeft(std::min(385, sliders.getWidth()));
                labels.push_back({n, col.removeFromTop(18)});
                s->setBounds(col);
            }
        reasonBox = a.removeFromTop(70);
    }
    void paint(Graphics &g) override {
        EditorPanel::paint(g);
        auto t = selected();
        if (!t)
            return;
        auto op = t->plan["duiQi"], v = value(op);
        auto ref = v[(bool)v["vocal"] ? "guide" : "reference"].toString();
        heading(g, ref.isEmpty() ? String("Track") : String("Track   /   Reference  ") + ref, groupLabel);
        for (auto box : {overview, detail}) {
            g.setColour(ctx.style.panel);
            g.fillRect(box);
            g.setColour(ctx.style.line);
            g.drawRect(box);
        }
        auto reference = find(ref);
        drawWave(g, reference ? reference : t, overview, 0, duration(), ctx.style.muted);
        if (duration() > 0) {
            auto parts = sessionMarkers(ctx.review.music, ctx.state["hunYinQi"]);
            for (int i = 0; i < parts.size(); ++i) {
                int x =
                    overview.getX() + juce::roundToInt(overview.getWidth() * (double)parts[i]["at"] / duration());
                if (x >= overview.getRight())
                    continue;
                g.setColour(ctx.style.line);
                g.drawVerticalLine(x, overview.getY(), overview.getBottom());
                caption(g, String(i + 1) + " " + parts[i]["name"].toString(), {x + 3, overview.getY() + 2, 90, 16},
                        ctx.style.ink, 11);
            }
            auto x = overview.getX() + (int)(overview.getWidth() * start / duration());
            auto r =
                Rectangle<int>(x, overview.getY(), std::max(1, (int)(overview.getWidth() * length / duration())),
                               overview.getHeight());
            g.setColour(ctx.style.accent.withAlpha(.15f));
            g.fillRect(r);
            g.setColour(ctx.style.accent);
            g.drawRect(r);
        }
        auto lanes = detail.reduced(6);
        auto gains = lanes.removeFromRight(lanes.getWidth() / 4);
        int band = 0;
        for (auto zone : {"Lows", "Low mids", "Mids", "Highs"}) {
            auto line = gains.removeFromTop(std::max(18, detail.getHeight() / 5));
            caption(g, String(zone) + "   " + String(plotted.gain[band++], 1) + " dB", line, ctx.style.ink);
        }
        for (auto *audio : {&plotted.audio.before, &plotted.audio.after}) {
            auto box = lanes.removeFromTop((detail.getHeight() - 12) / 2);
            const bool after = audio == &plotted.audio.after;
            caption(g, after ? "AFTER" : "BEFORE", box.removeFromTop(16), ctx.style.muted, 11, true);
            if (audio->empty() || (*audio)[0].empty() || box.getWidth() < 1)
                continue;
            auto &samples = audio->front();
            g.setColour(after ? ctx.style.accent : ctx.style.muted);
            for (int x = 0; x < box.getWidth(); ++x) {
                auto lo = samples.begin() + x * samples.size() / box.getWidth(),
                     hi = samples.begin() + (x + 1) * samples.size() / box.getWidth();
                if (lo == hi)
                    continue;
                auto [a, b] = std::minmax_element(lo, hi);
                float y = box.getCentreY(), h = box.getHeight() * .45f;
                g.drawVerticalLine(box.getX() + x, y - h * (float)*b, y - h * (float)*a + 1);
            }
        }
        heading(g, (bool)v["vocal"] ? String("Guide vocal") : String("Solution"), optionLabel);
        for (auto &[name, box] : labels)
            caption(g, name, box, ctx.style.muted);
        g.setColour(ctx.style.ink);
        g.setFont(font(15));
        g.drawFittedText(displayText(op["reason"].toString()), reasonBox, Justification::centredLeft, 3);
    }
    double timeAt(int x) const {
        return std::clamp(duration() * (x - overview.getX()) / std::max(1, overview.getWidth()), 0., duration());
    }
    void mouseDown(const juce::MouseEvent &e) override {
        gesture = Drag::none;
        if (!overview.contains(e.getPosition()) || duration() <= 0)
            return;
        downTime = timeAt(e.x);
        savedStart = start;
        savedEnd = start + length;
        double edge = 6 * duration() / std::max(1, overview.getWidth());
        gesture = std::abs(downTime - start) < edge         ? Drag::left
                  : std::abs(downTime - savedEnd) < edge    ? Drag::right
                  : downTime > start && downTime < savedEnd ? Drag::move
                                                            : Drag::newBox;
    }
    void mouseDrag(const juce::MouseEvent &e) override {
        if (gesture == Drag::none || !e.mouseWasDraggedSinceMouseDown())
            return;
        double t = timeAt(e.x), min = std::min(.25, duration()), max = std::min(40., duration());
        if (gesture == Drag::move)
            start = std::clamp(savedStart + t - downTime, 0., std::max(0., duration() - length));
        else if (gesture == Drag::left) {
            start = std::clamp(t, std::max(0., savedEnd - max), savedEnd - min);
            length = savedEnd - start;
        } else if (gesture == Drag::right)
            length = std::clamp(t - start, min, std::min(max, duration() - start));
        else {
            length = std::clamp(std::abs(t - downTime), min, max);
            start = std::clamp(t < downTime ? downTime - length : downTime, 0., duration() - length);
        }
        repaint();
    }
    void mouseUp(const juce::MouseEvent &e) override {
        if (gesture != Drag::none && e.mouseWasDraggedSinceMouseDown()) {
            auto grid = beatGrid(ctx.review.music);
            if (grid.bpm > 0 && length >= grid.bar() / 2 && !e.mods.isShiftDown()) {
                double end = std::clamp(grid.nearest(start + length), 0., duration());
                double snapped = std::clamp(grid.nearest(start), 0., duration());
                if (end - snapped >= .25 && end - snapped <= 40) {
                    start = snapped;
                    length = end - start;
                }
            }
            invalidate();
        } else if (gesture == Drag::newBox)
            audition(downTime);
        gesture = Drag::none;
    }
    void mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &w) override {
        if (overview.contains(e.getPosition()) || detail.contains(e.getPosition())) {
            length =
                std::clamp(length * std::exp(-w.deltaY), std::min(duration(), .25), std::min(duration(), 40.));
            start = std::min(start, duration() - length);
            invalidate();
            repaint();
        }
    }
};
} // namespace
std::unique_ptr<EditorPanel> makeMusicEditor(EditorContext c, Page page) {
    if (page == Page::notes)
        return std::make_unique<NotesPanel>(std::move(c));
    return std::make_unique<DuiQiPanel>(std::move(c));
}
} // namespace qianzou::ui
