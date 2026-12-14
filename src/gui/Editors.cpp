#include "Editors.h"
#include <cstddef>
#include <exception>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>
#include "core/RenderMedia.h"
#include "HunYinQiPanel.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <future>
#include <optional>
#include <set>

namespace qianzou::ui {
namespace {
struct PageName { const char *key, *label; };
constexpr PageName pageNames[]{
    {"xiaoGuoQiChuanJie","FX chains"}, {"plugins","Installed plugins"}, {"presets","Track Presets"},
    {"quChuJingYin","Strip silence"}, {"names","Output names"}, {"render","Render"},
    {"hunYinQi","Mixer"}, {"notes","Session Notes"}, {"duiQi","Align"}, {"dengHuaQi","EQ"},
    {"xiaoFengQi","Clipper"}, {"tiaoPingQi","Leveler"}, {"cuHun","Rough mix"}};
static_assert(std::size(pageNames) == static_cast<size_t>(Page::cuHun) + 1);
}
String pageTitle(Page p) { return pageNames[static_cast<size_t>(p)].label; }
EditorPanel::EditorPanel(EditorContext c, Page p) : ctx(std::move(c)), page(p), draft((p == Page::hunYinQi || p == Page::cuHun) ? copyObject(ctx.state) : ctx.state.clone()) {
    if (!draft.isObject())
        draft = object();
    for (juce::Component *comp : std::initializer_list<juce::Component *>{&status, &discard, &accept})
        addAndMakeVisible(comp);
    discard.onClick = [this] {
        if (dismiss)
            dismiss();
    };
    accept.onClick = [this] { saveAndClose(); };
    accept.setColour(juce::TextButton::buttonColourId, ctx.style.selection);
    status.setColour(juce::Label::textColourId, ctx.style.muted);
    status.setFont(font(13));
    setWantsKeyboardFocus(true);
}
void EditorPanel::inform(String s) { status.setText(s, juce::dontSendNotification); }
void EditorPanel::write(const String &entry, const String &key, const var &v) {
    auto obj = copyObject(draft.getProperty(entry, var{}));
    if (!obj.isObject())
        obj = object();
    put(obj, key, v);
    put(draft, entry, obj);
}
const Track *EditorPanel::selected() const {
    for (auto &t : ctx.review.tracks)
        if (t.name == ctx.selected)
            return &t;
    return ctx.review.tracks.empty() ? nullptr : &ctx.review.tracks.front();
}
bool EditorPanel::dirty() const {
    return !sameDecision(stateForSave(), ctx.state);
}
bool EditorPanel::apply() {
    auto edited = stateForSave();
    return sameDecision(edited, ctx.state) || !ctx.commit || ctx.commit(ctx.state, edited);
}
bool EditorPanel::save() {
    bool ok = apply();
    if (!ok)
        inform("Changes could not be saved. Check the destination and try again.");
    return ok;
}
void EditorPanel::saveAndClose() {
    if (save() && dismiss) dismiss();
}
void EditorPanel::heading(Graphics &g, String title, Rectangle<int> a) {
    caption(g, title, a, ctx.style.ink, 15, true);
}
void EditorPanel::paint(Graphics &g) {
    g.fillAll(ctx.style.bg);
    auto box = getLocalBounds().reduced(20);
    caption(g, pageTitle(page), box.removeFromTop(42), ctx.style.ink, 27, true);
    auto text = page == Page::presets ? String("Type and version settings") : ctx.session.title(true);
    caption(g, text, box.removeFromTop(20), ctx.style.muted, 14, false, Justification::centredLeft,
            false, page != Page::presets);
    g.setColour(ctx.style.line);
    g.drawHorizontalLine(getHeight() - 58, 16, (float)getWidth() - 16);
}
void EditorPanel::resized() {
    auto a = getLocalBounds().reduced(20, 12);
    a.removeFromTop(77);
    auto foot = a.removeFromBottom(36);
    accept.setBounds(foot.removeFromRight(132).reduced(2));
    discard.setBounds(foot.removeFromRight(95).reduced(2));
    status.setBounds(foot);
    a.removeFromBottom(19);
    layout(a);
}
void paintWave(Graphics &g, Rectangle<int> box, const var &d, Style &s, double start, double end,
               bool db) {
    g.setColour(s.panel);
    g.fillRect(box);
    auto &lo = d["waveMin"], &hi = d["waveMax"];
    auto n = std::min(lo.size(), hi.size());
    if (n < 1)
        return;
    g.setColour(s.accent);
    for (int x = 0; x < box.getWidth(); ++x) {
        auto at = [&](int col) {
            return std::clamp((int)(n * (start + (end - start) * col / box.getWidth())), 0, n - 1);
        };
        int first = at(x), last = at(x + 1);
        double low = 0, high = 0;
        for (int i = first; i <= last; ++i) {
            low = std::min(low, (double)lo[i]);
            high = std::max(high, (double)hi[i]);
        }
        if (db) {
            double level = std::clamp(1 + powerDb(std::max(low * low, high * high)) / 90., 0., 1.);
            g.drawVerticalLine(box.getX() + x, (float)(box.getBottom() - level * box.getHeight()),
                               (float)box.getBottom());
        } else
            g.drawVerticalLine(box.getX() + x, (float)(box.getCentreY() - high * box.getHeight() * .48),
                               (float)(box.getCentreY() - low * box.getHeight() * .48 + 1));
    }
}
namespace {
void options(juce::ComboBox &b, const StringArray &items, String initial) {
    b.clear(juce::dontSendNotification);
    b.addItemList(items, 1);
    b.setText(initial, juce::dontSendNotification);
}
void boundsRow(Rectangle<int> row, std::initializer_list<juce::Component *> controls) {
    int width = row.getWidth() / (int)controls.size();
    for (auto *c : controls)
        c->setBounds(row.removeFromLeft(width).reduced(2, 1));
}
class Rows final : public juce::ListBox, private juce::ListBoxModel {
  public:
    explicit Rows(Style &s) : style(s) {
        setModel(this);
        setRowHeight(26);
    }
    ~Rows() override { setModel(nullptr); }
    std::vector<StringArray> data;
    std::vector<int> widths;
    std::set<int> groups;
    std::function<void(int)> changed;
    int getNumRows() override { return (int)data.size(); }
    void selectedRowsChanged(int i) override {
        if (changed)
            changed(i);
    }
    void paintListBoxItem(int row, Graphics &g, int w, int h, bool selected) override {
        if (!juce::isPositiveAndBelow(row, (int)data.size()))
            return;
        bool group = groups.count(row) != 0;
        g.fillAll(selected ? style.selection : group ? style.raised : row % 2 ? style.bg : style.panel);
        Rectangle<int> box(5, 0, w - 10, h);
        auto &cells = data[row];
        for (int i = 0; i < cells.size(); ++i) {
            auto cell = i + 1 == cells.size() ? box : box.removeFromLeft(i < (int)widths.size() ? widths[i] : 100);
            caption(g, cells[i], cell, group ? style.accent : style.ink, 13, group);
        }
    }

  private:
    Style &style;
};
class NamesPanel final : public EditorPanel {
  public:
    NamesPanel(EditorContext c) : EditorPanel(std::move(c), Page::names), list(ctx.style) {
        for (juce::Component *p :
             std::initializer_list<juce::Component *>{&list, &format, &formats, &hand, &clear, &paste, &slots})
            addAndMakeVisible(p);
        auto cfg = draft["sessionOptions"];
        format.setText(cfg.getProperty("format", "{n}_{auto}").toString());
        format.setTooltip("Output format");
        options(formats, nameFormats(), format.getText());
        formats.setTextWhenNothingSelected("Built-in formats");
        formats.onChange = [this] { format.setText(formats.getText()); };
        format.onTextChange = [this] {
            write("sessionOptions", "format", format.getText());
            update();
        };
        hand.setTextToShowWhenEmpty(displayText("Hand-typed name for selected track"), ctx.style.muted);
        hand.onTextChange = [this] {
            if (focus.isNotEmpty()) {
                write(focus, "handName", hand.getText());
                update();
            }
        };
        slots.setMultiLine(true);
        slots.setText(cfg["template"].toString());
        slots.setTextToShowWhenEmpty(displayText("One mix template slot per line"), ctx.style.muted);
        slots.onTextChange = [this] {
            write("sessionOptions", "template", slots.getText());
            update();
        };
        paste.onClick = [this] {
            expanded = !expanded;
            slots.setVisible(expanded);
            resized();
            if (expanded)
                slots.grabKeyboardFocus();
        };
        slots.setVisible(false);
        clear.onClick = [this] {
            for (auto &t : ctx.review.tracks)
                write(t.name, "handName", "");
            hand.setText("", false);
            update();
        };
        list.changed = [this](int row) {
            if (juce::isPositiveAndBelow(row, (int)names.size())) {
                focus = names[row];
                hand.setText(draft.getProperty(focus, {})["handName"].toString(), false);
            }
        };
        update();
        list.selectRow(std::max(0, names.indexOf(ctx.selected)));
        inform("Format for all sessions · hand names for this session"_js);
    }
    void layout(Rectangle<int> a) override {
        auto bar = a.removeFromTop(34);
        formats.setBounds(bar.removeFromRight(210).reduced(2));
        format.setBounds(bar.reduced(2));
        a.removeFromTop(8);
        auto foot = a.removeFromBottom(35);
        paste.setBounds(foot.removeFromRight(240).reduced(2));
        clear.setBounds(foot.removeFromRight(165).reduced(2));
        hand.setBounds(foot.reduced(2));
        if (expanded)
            slots.setBounds(a.removeFromRight(std::min(300, a.getWidth() / 3)).reduced(4));
        a.removeFromTop(24);
        list.setBounds(a);
        list.widths = {a.getWidth() / 3, a.getWidth() / 4};
    }
    void paint(Graphics &g) override {
        EditorPanel::paint(g);
        auto a = list.getBounds().translated(0, -24).withHeight(24);
        heading(g, "Original", a.removeFromLeft(list.getWidth() / 3));
        heading(g, "Type", a.removeFromLeft(list.getWidth() / 4));
        heading(g, "Output name", a);
    }

  private:
    Rows list;
    juce::TextEditor format, hand, slots;
    juce::ComboBox formats;
    juce::TextButton clear{"Clear hand-typed names"}, paste{"Mix template · New from pasted list…"_js};
    bool expanded = false;
    String focus;
    StringArray names;
    void update() {
        auto review = ctx.review;
        applyPlans(review, ctx.session, draft);
        list.data.clear();
        names.clear();
        for (auto &t : review.tracks)
            if (t.output.isNotEmpty()) {
                list.data.push_back({t.copyTag.isEmpty()?t.name:t.copyTag+" · "_js+t.sourceName(), t.classification.label(), t.output});
                names.add(t.name);
            }
        list.updateContent();
        list.repaint();
    }
};
class QuChuJingYinPanel final : public EditorPanel, private juce::Timer {
  public:
    QuChuJingYinPanel(EditorContext c) : EditorPanel(std::move(c), Page::quChuJingYin) {
        auto *t = selected();
        if (!t)
            return;
        ctx.selected = t->name;
        params = value(t->plan["quChuJingYin"]).clone();
        original = params.clone();
        for (juce::Component *p : std::initializer_list<juce::Component *>{&presets, &link, &view, &reset})
            addAndMakeVisible(p);
        options(presets, quChuJingYinPresets(), params["preset"].toString());
        presets.onChange = [this] {
            params = quChuJingYinSettings(presets.getText());
            commitParams();
            controls();
        };
        link.setToggleState((bool)params["link"], juce::dontSendNotification);
        link.onClick = [this] {
            put(params, "link", link.getToggleState());
            if (link.getToggleState())
                put(params, "close", params["open"]);
            commitParams();
            syncKnobs();
        };
        view.onClick = [this] {
            db = !db;
            view.setButtonText(db ? "dB" : "Wave");
            repaint();
        };
        reset.onClick = [this] {
            params = selected()->plan["quChuJingYin"]["proposed"].clone();
            commitParams();
            controls();
        };
        controls();
        inform(t->name + " · this session"_js);
        if (!ctx.session.trackRoot.getChildFile(t->sourceName()).existsAsFile())
            return;
        future = std::async(std::launch::async, [s = ctx.session, t = *t, prefs = ctx.settings] {
            auto rate = (double)t.data["rate"];
            auto a = prepareAudio(s, t, rate, prefs).audio;
            size_t hop = std::max<size_t>(1, (size_t)std::round(rate * .002));
            std::vector<double> peaks((a[0].size() + hop - 1) / hop);
            size_t buckets = std::min<size_t>(2000, a[0].size());
            std::vector<double> lo(buckets), hi(buckets);
            for (auto &ch : a)
                for (size_t i = 0; i < ch.size(); ++i) {
                    peaks[i / hop] = std::max(peaks[i / hop], std::abs(ch[i]));
                    size_t k = i * buckets / ch.size();
                    lo[k] = std::min(lo[k], ch[i]);
                    hi[k] = std::max(hi[k], ch[i]);
                }
            juce::Array<var> lows, highs;
            for (size_t i = 0; i < buckets; ++i) {
                lows.add(lo[i]);
                highs.add(hi[i]);
            }
            auto wave = object();
            put(wave, "waveMin", lows);
            put(wave, "waveMax", highs);
            return std::tuple{Audio{std::move(peaks)}, rate / hop, wave};
        });
        startTimerHz(12);
    }
    bool preparing() const override { return future.valid(); }
    void layout(Rectangle<int> a) override {
        auto bar = a.removeFromTop(32);
        boundsRow(bar, {&presets, &view, &link, &reset});
        a.removeFromTop(13);
        overview = a.removeFromTop(std::clamp(a.getHeight() / 6, 44, 110));
        a.removeFromTop(10);
        auto knobsArea = a.removeFromBottom(std::min(146, a.getHeight() / 2));
        zoom = a.reduced(0, 6);
        int width = knobsArea.getWidth() / 8;
        for (auto *k : knobs)
            k->setBounds(knobsArea.removeFromLeft(width).withTrimmedTop(22).reduced(2));
    }
    void paint(Graphics &g) override {
        EditorPanel::paint(g);
        auto *t = selected();
        if (!t)
            return;
        double duration = std::max(.001, seconds(t->data));
        double start = position, end = start + span;
        for (auto [box, left, right] : {std::tuple{overview, 0., 1.}, std::tuple{zoom, start, end}}) {
            paintWave(g, box, processedWave.isObject() ? processedWave : t->data, ctx.style, left, right, db);
            for (auto &c : clips) {
                auto l = std::max(left, c.start / duration), r = std::min(right, c.end / duration);
                if (r <= l)
                    continue;
                Rectangle<float> area(box.getX() + (float)((l - left) / (right - left) * box.getWidth()),
                                      (float)box.getY(), (float)((r - l) / (right - left) * box.getWidth()),
                                      (float)box.getHeight());
                g.setColour(ctx.style.accent.withAlpha(.13f));
                g.fillRect(area);
                g.setColour(ctx.style.accent);
                g.drawHorizontalLine(box.getBottom() - 2, area.getX(), area.getRight());
                auto at = [&](double time) {
                    return box.getX() + (float)((time / duration - left) / (right - left)) * box.getWidth();
                };
                juce::Graphics::ScopedSaveState keep(g);
                g.reduceClipRegion(box);
                if (c.start / duration >= left)
                    g.drawLine(at(c.start), (float)box.getBottom(), at(c.start + c.fadeIn), (float)box.getY());
                if (c.end / duration <= right)
                    g.drawLine(at(c.end - c.fadeOut), (float)box.getY(), at(c.end), (float)box.getBottom());
            }
        }
        g.setColour(ctx.style.ink);
        g.drawRect(overview.withX(overview.getX() + (int)(start * overview.getWidth()))
                       .withWidth((int)(overview.getWidth() * span)),
                   2);
        for (auto key : {"open", "close"}) {
            if ((bool)params["link"] && String(key) == "close")
                continue;
            int y = lineY(params[key]);
            g.setColour(String(key) == "open" ? ctx.style.amber : ctx.style.muted);
            g.drawHorizontalLine(y, (float)zoom.getX(), (float)zoom.getRight());
            if (!db)
                g.drawHorizontalLine(2 * zoom.getCentreY() - y, (float)zoom.getX(), (float)zoom.getRight());
            int labelY = String(key) == "open" ? y - 22 : y + 4;
            g.setColour(ctx.style.panel);
            g.fillRect(zoom.getX() + 6, labelY, 133, 18);
            caption(g,
                    ((bool)params["link"] ? String("Open / Close") : String(key)) + " " +
                        String((double)params[key], 1) + " dB",
                    {zoom.getX() + 9, labelY, 130, 18}, ctx.style.ink, 11);
        }
        for (auto *k : knobs)
            caption(g, k->text, k->getBounds().translated(0, -19).withHeight(18), ctx.style.muted, 12, false,
                    Justification::centred);
    }
    void mouseDown(const juce::MouseEvent &e) override {
        if (overview.contains(e.getPosition()))
            drag = "zoom";
        else if (zoom.contains(e.getPosition()))
            drag = lineDistance(e.y, params["open"]) <= lineDistance(e.y, params["close"]) ? "open" : "close";
        else
            return;
        mouseDrag(e);
    }
    void mouseDrag(const juce::MouseEvent &e) override {
        if (drag == "zoom")
            position = std::clamp((e.x - overview.getX()) / (double)std::max(1, overview.getWidth()) - span * .5,
                                  0., 1. - span);
        else if (drag.isNotEmpty()) {
            double fraction = std::clamp((zoom.getBottom() - e.y) / (double)std::max(1, zoom.getHeight()), 0., 1.);
            double level = db ? (fraction - 1) * 90
                              : 20 * std::log10(std::max(.00001, std::abs(e.y - zoom.getCentreY()) /
                                                                     (.48 * std::max(1, zoom.getHeight()))));
            adjust(drag, std::clamp(level, -100., 0.));
            syncKnobs();
        }
        repaint();
    }
    void mouseDoubleClick(const juce::MouseEvent &e) override {
        if (overview.contains(e.getPosition())) {
            position = 0;
            span = 1;
            repaint();
        }
    }
    void mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &w) override {
        if (!zoom.contains(e.getPosition()) && !overview.contains(e.getPosition()))
            return;
        if (e.mods.isShiftDown())
            position = std::clamp(position - w.deltaY * span * .5, 0., 1. - span);
        else {
            double point = std::clamp((e.x - zoom.getX()) / (double)std::max(1, zoom.getWidth()), 0., 1.),
                   old = span;
            span = std::clamp(span * std::pow(2., -w.deltaY * 3), .005, 1.);
            position = std::clamp(position + point * (old - span), 0., 1. - span);
        }
        repaint();
    }
    void mouseUp(const juce::MouseEvent &) override { drag.clear(); }

  private:
    juce::ComboBox presets;
    juce::ToggleButton link{"LINK"};
    juce::TextButton view{"Wave"}, reset{"RESET"};
    juce::OwnedArray<ProposalKnob> knobs;
    var params, original;
    Audio envelope;
    double rate = 500, position = 0, span = .25;
    std::future<std::tuple<Audio, double, var>> future;
    var processedWave;
    std::vector<Clip> clips;
    bool db = false;
    String drag;
    Rectangle<int> overview, zoom;
    const StringArray keys{"open", "close", "minOpen", "minClosed", "pre", "post", "fadeIn", "fadeOut"};
    void timerCallback() override {
        if (future.valid() && future.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            stopTimer();
            try {
                auto [audio, hz, wave] = future.get();
                envelope = std::move(audio);
                rate = hz;
                processedWave = std::move(wave);
                clips = quChuJingYinClips(envelope, rate, params);
                repaint();
            } catch (const std::exception &e) {
                inform(e.what());
            }
        }
    }
    int lineDistance(int y, double d) const {
        auto top = lineY(d);
        return db ? std::abs(y - top) : std::min(std::abs(y - top), std::abs(y - 2 * zoom.getCentreY() + top));
    }
    int lineY(double d) const {
        if (!db)
            return zoom.getCentreY() - juce::roundToInt(.48 * zoom.getHeight() * std::pow(10., d / 20));
        double p = std::clamp(1 + d / 90., 0., 1.);
        return zoom.getBottom() - (int)(p * zoom.getHeight());
    }
    void commitParams() {
        put(params, "enabled", true);
        write(ctx.selected, "quChuJingYin", params.clone());
        clips = quChuJingYinClips(envelope, rate, params);
        repaint();
    }
    void adjust(String key, double v) {
        if ((key == "open" || key == "close") && (bool)params["link"]) {
            auto other = key == "open" ? "close" : "open";
            put(params, other, v);
        }
        put(params, key, v);
        commitParams();
    }
    void syncKnobs() {
        for (int i = 0; i < knobs.size(); ++i)
            knobs[i]->setValue(params[juce::Identifier(keys[i])], juce::dontSendNotification);
    }
    void controls() {
        knobs.clear();
        StringArray labels{"Open",     "Close",     "Min open", "Min closed",
                           "Pre-roll", "Post-roll", "Fade in",  "Fade out"};
        for (int i = 0; i < keys.size(); ++i) {
            auto id = juce::Identifier(keys[i]);
            auto *k = knobs.add(new ProposalKnob(ctx.style, labels[i], i < 2 ? -100 : 0, i < 2 ? 0 : 2000,
                                                 i < 2 ? .5 : 1, original[id], params[id], i < 2 ? " dB" : " ms"));
            addAndMakeVisible(k);
            k->onValueChange = [this, k, id] {
                adjust(id.toString(), k->getValue());
                syncKnobs();
            };
        }
        link.setToggleState((bool)params["link"], juce::dontSendNotification);
        resized();
    }
};
class RenderPanel final : public EditorPanel {
  public:
    RenderPanel(EditorContext c) : EditorPanel(std::move(c), Page::render) {
        accept.setButtonText("RENDER");
        discard.setButtonText("CANCEL");
        for (juce::Component *p : std::initializer_list<juce::Component *>{
                 &destination, &browse, &rate,   &bits,  &quChuJingYin, &pan,    &mode, &reaper, &grid,   &level,
                 &click,       &midi,   &spikes, &parts, &daw,   &cubase, &live, &aaf,    &target, &protect,
                 &originals, &liveChains, &htmlReport})
            addAndMakeVisible(p);
        auto saved = ctx.state["sessionOptions"]["render"];
        destination.setText(saved["destination"].toString());
        destination.setTextToShowWhenEmpty(displayText("Choose the parent output folder"), ctx.style.muted);
        options(rate, {"Original", "44100", "48000", "88200", "96000"},
                saved.getProperty("rate", "Original").toString());
        options(bits, {"32 float", "24", "16"}, saved.getProperty("bits", "32 float").toString());
        options(quChuJingYin, {"Clips", "Audio", "Clips + audio"}, saved.getProperty("quChuJingYin", "Clips").toString());
        options(mode, {"Only what changed", "Everything again", "Another folder…"_js}, "Only what changed");
        options(pan, {"0", "-3", "-4.5", "-6"}, String(ctx.settings.panLaw, 1).replace(".0", ""));
        reaper.setToggleState(saved.getProperty("reaper", true), juce::dontSendNotification);
        options(level,{"Curve in the DAW","Printed"},(bool)saved.getProperty("levelEnvelope",true)?"Curve in the DAW":"Printed");
        daw.setToggleState(saved.getProperty("dawProject", true), juce::dontSendNotification);
        cubase.setToggleState(saved.getProperty("cubase", RenderOptions{}.cubase), juce::dontSendNotification);
        live.setToggleState(saved["liveSet"], juce::dontSendNotification);
        aaf.setToggleState(saved["aaf"], juce::dontSendNotification);
        protect.setToggleState(saved.getProperty("protectEdits", true), juce::dontSendNotification);
        originals.setToggleState(saved["originals"], juce::dontSendNotification);
        htmlReport.setToggleState(saved.getProperty("htmlReport", true), juce::dontSendNotification);
        requestedLiveChains = saved["liveChains"];
        liveChains.onClick = [this] { requestedLiveChains = liveChains.getToggleState(); };
        options(target, {"For Pro Tools", "For Logic"},
                (bool)saved.getProperty("logic", RenderOptions{}.logic) ? "For Logic" : "For Pro Tools");
        requestedBits = bits.getSelectedId();
        requestedLevel = level.getSelectedId();
        for (auto *item : {&reaper, &daw, &cubase, &live, &aaf})
            item->onClick = [this] { updateFormats(); };
        target.onChange = [this] { updateFormats(); };
        bits.onChange = [this] {
            if (bits.isEnabled())
                requestedBits = bits.getSelectedId();
        };
        level.onChange = [this] {
            if (level.isEnabled())
                requestedLevel = level.getSelectedId();
        };
        aaf.setTooltip("External WAVs plus a tempo and drum MIDI file. Beta: native import of the edit slots, "
                       "gain and pan is unverified.");
        updateFormats();
        midi.setToggleState(saved.getProperty("drumMidi",true),juce::dontSendNotification);
        spikes.setToggleState(saved["spikes"],juce::dontSendNotification);
        parts.setToggleState(saved.getProperty("splitParts",ctx.review.music["fixed"]),juce::dontSendNotification);
        click.setEnabled(clickAvailable(ctx.review.music));click.setToggleState(click.isEnabled()&&(bool)saved["click"],juce::dontSendNotification);
        click.setTooltip("Requires a steady measured tempo or its half or double.");
        grid.setEnabled((double)ctx.review.music["measuredBpm"]>0 && !ctx.review.music["changes"].size());
        grid.setToggleState(grid.isEnabled() &&
                                (bool)saved.getProperty("snapToGrid", (bool)ctx.review.music["fixed"]),
                            juce::dontSendNotification);
        grid.setTooltip(
            grid.isEnabled()
                ? "Lead-in " + String(renderGrid(ctx.review.music).leadIn(), 6) +
                      ((bool)ctx.review.music["measuredFixed"]
                           ? " s to place the first downbeat on the DAW grid."
                           : " s. Variable pulse: the first downbeat is squared up using the average tempo.")
            : ctx.review.music["changes"].size() ? "Tempo changes keep their original timeline."
                                                 : "Requires a measurable session pulse.");
        browse.onClick = [this] { choose(); };
        mode.onChange = [this] {
            if (mode.getSelectedId() == 3)
                choose();
        };
        inform("The session folder contains Audio, Reference and Report.");
    }
    void layout(Rectangle<int> a) override {
        a = a.withSizeKeepingCentre(std::min(840, a.getWidth()), a.getHeight());
        fields.clear();
        auto line = [&](String name, juce::Component &c) {
            auto row = a.removeFromTop(std::clamp((getHeight()-290)/7,29,43));
            fields.emplace_back(name, row.removeFromLeft(165));
            c.setBounds(row.reduced(3, 5));
        };
        line("Destination", destination);
        auto d = destination.getBounds();
        browse.setBounds(d.removeFromRight(90));
        destination.setBounds(d.withTrimmedRight(4));
        line("Sample rate", rate);
        line("Bit depth", bits);
        line("Strip silence", quChuJingYin);
        line("Leveler",level);
        line("Pan law (dB)", pan);
        line("Re-render", mode);
        boundsRow(a.removeFromTop(28), {&grid, &parts, &click});
        boundsRow(a.removeFromTop(28), {&midi, &spikes, &protect});
        boundsRow(a.removeFromTop(28), {&reaper, &daw, &cubase});
        boundsRow(a.removeFromTop(28), {&live, &aaf, &target});
        boundsRow(a.removeFromTop(28), {&originals, &liveChains, &htmlReport});
        info = a.removeFromTop(60);
    }
    void paint(Graphics &g) override {
        EditorPanel::paint(g);
        for (auto &[name, box] : fields)
            caption(g, name, box, ctx.style.ink, 14, true);
        caption(g, grid.getTooltip(), info, ctx.style.muted, 13);
    }
    bool apply() override {
        auto path = destination.getText().trim();
        if (!File::isAbsolutePath(path)) {
            inform("Choose an absolute destination folder.");
            return false;
        }
        RenderOptions o;
        o.destination = File(path);
        o.rate = rate.getText().getIntValue();
        o.bits = bits.getText().getIntValue();
        o.panLaw = pan.getText().getDoubleValue();
        if (o.panLaw != ctx.settings.panLaw) {
            ctx.settings.panLaw = o.panLaw;
            if (ctx.saveHunYinQiSettings && !ctx.saveHunYinQiSettings(ctx.settings))
                return false;
        }
        o.onlyChanged = mode.getSelectedId() != 2;
        o.quChuJingYinMode = quChuJingYin.getText();
        o.reaper = reaper.getToggleState();
        auto cfg = object();
        for (auto [key, b] : {std::pair{"rate", &rate}, {"bits", &bits}, {"quChuJingYin", &quChuJingYin}, {"pan", &pan}})
            put(cfg, key, b->getText());
        put(cfg, "destination", path);
        o.snapToGrid = grid.getToggleState();
        o.levelEnvelope=level.getSelectedId()==1;o.click=click.isEnabled()&&click.getToggleState();
        o.drumMidi=midi.getToggleState();o.spikes=spikes.getToggleState();o.splitParts=parts.getToggleState();
        put(cfg,"levelEnvelope",o.levelEnvelope);put(cfg,"click",o.click);put(cfg,"drumMidi",o.drumMidi);put(cfg,"spikes",o.spikes);put(cfg,"splitParts",*o.splitParts);
        put(cfg,"snapToGrid",o.snapToGrid);
        put(cfg, "reaper", o.reaper);
        o.dawProject = daw.getToggleState();
        o.cubase = cubase.getToggleState();
        o.liveSet = live.getToggleState();
        o.aaf = aaf.getToggleState();
        o.logic = target.getSelectedId() == 2;
        o.protectEdits = protect.getToggleState();
        put(cfg, "dawProject", o.dawProject);
        put(cfg, "cubase", o.cubase);
        put(cfg, "liveSet", o.liveSet);
        put(cfg, "aaf", o.aaf);
        put(cfg, "logic", o.logic);
        put(cfg, "protectEdits", o.protectEdits);
        o.originals = originals.getToggleState();
        o.liveChains = liveChains.getToggleState();
        put(cfg, "originals", o.originals);
        o.htmlReport = htmlReport.getToggleState();
        put(cfg, "htmlReport", o.htmlReport);
        put(cfg, "liveChains", requestedLiveChains);
        put(cfg, "bits", bits.getItemText(requestedBits - 1));
        put(cfg, "levelEnvelope", requestedLevel == 1);
        write("sessionOptions", "render", cfg);
        if (!EditorPanel::apply())
            return false;
        if (ctx.render)
            ctx.render(o);
        return true;
    }

  private:
    juce::TextEditor destination;
    juce::ComboBox rate, bits, quChuJingYin, mode, pan, level, target;
    juce::ToggleButton daw{"DAWproject"}, cubase{"For Cubase (Track Archive)"}, live{"Ableton Live Set"},
        aaf{"AAF + MIDI (beta)"}, protect{"Protect DAW edits"};
    int requestedBits = 1, requestedLevel = 1;
    bool requestedLiveChains = false;
    juce::ToggleButton originals{"Copy originals to muted folder"}, liveChains{"Live FX chains in DAWproject"};
    juce::ToggleButton htmlReport{"HTML report"};
    void updateFormats() {
        liveChains.setEnabled(daw.getToggleState() && !aaf.getToggleState() && !live.getToggleState());
        liveChains.setToggleState(liveChains.isEnabled() && requestedLiveChains, juce::dontSendNotification);
        cubase.setEnabled(daw.getToggleState());
        target.setEnabled(aaf.getToggleState());
        bool force24 = aaf.getToggleState() && target.getSelectedId() == 1;
        bits.setEnabled(!force24);
        bits.setSelectedId(force24 ? 2 : requestedBits, juce::dontSendNotification);
        bool editable = !aaf.getToggleState() && !live.getToggleState() &&
                        (reaper.getToggleState() || (daw.getToggleState() && cubase.getToggleState()));
        level.setEnabled(editable);
        level.setSelectedId(editable ? requestedLevel : 2, juce::dontSendNotification);
    }
    juce::ToggleButton click{"Click track (muted)"},parts{"Split tracks at each part"},midi{"Drum MIDI"},spikes{"Drum spikes"};
    juce::TextButton browse{"Browse…"_js};
    juce::ToggleButton reaper{"Write Reaper project"}, grid{"Snap to bar grid"};
    std::unique_ptr<juce::FileChooser> chooser;
    std::vector<std::pair<String, Rectangle<int>>> fields;
    Rectangle<int> info;
    void choose() {
        chooser = std::make_unique<juce::FileChooser>(displayText("Render destination"));
        chooser->launchAsync(juce::FileBrowserComponent::openMode |
                                 juce::FileBrowserComponent::canSelectDirectories,
                             [self = juce::Component::SafePointer<RenderPanel>(this)](auto &fc) {
                                 if (self && fc.getResult().isDirectory())
                                     self->destination.setText(fc.getResult().getFullPathName());
                             });
    }
};
class PresetPanel final : public EditorPanel {
  public:
    PresetPanel(EditorContext c) : EditorPanel(std::move(c), Page::presets), list(ctx.style) {
        for (juce::Component *p :
             std::initializer_list<juce::Component *>{&list, &selector, &store, &storeAs, &del, &undo, &up, &down,
                                                      &same, &before, &after, &yinLiangPiPei, &loop, &typePreset})
            addAndMakeVisible(p);
        preset = draft["sessionOptions"]["preset"].clone();
        if (!preset.isObject())
            preset = presetData("Standard");
        baseline = preset.clone();
        refreshChoices();
        list.setMultipleSelectionEnabled(true);
        selector.onChange = [this] {
            preset = loadPreset(ctx.settings, selector.getText());
            baseline = preset.clone();
            changed();
            rows();
        };
        store.onClick = [this] {
            if (factoryPresets().contains(preset["title"].toString()))
                askName(false);
            else
                saveNamed(preset["title"].toString());
        };
        storeAs.onClick = [this] { askName(false); };
        del.onClick = [this] {
            auto name = preset["title"].toString();
            if (factoryPresets().contains(name, true))
                return;
            if (ctx.settings.home.getChildFile("level_presets")
                    .getChildFile(safeName(name) + ".yaml")
                    .moveToTrash()) {
                preset = presetData("Standard");
                baseline = preset.clone();
                refreshChoices();
                changed();
                rows();
            }
        };
        undo.onClick = [this] {
            preset = baseline.clone();
            changed();
            rows();
        };
        up.onClick = [this] { reorder(-1); };
        down.onClick = [this] { reorder(1); };
        same.onClick = [this] {
            put(preset, "sameGain", same.getToggleState());
            changed();
        };
        typePreset.onClick = [this] {
            juce::PopupMenu menu;
            menu.addItem("Save type preset…"_js, [this] { askName(true); });
            for (auto f :
                 ctx.settings.home.getChildFile("type_presets").findChildFiles(File::findFiles, false, "*.yaml"))
                menu.addItem(f.getFileNameWithoutExtension(),
                             [self = juce::Component::SafePointer<PresetPanel>(this), f] {
                                 if (self)
                                     self->applyType(juce::JSON::parse(f));
                             });
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&typePreset));
        };
        for (String key : {"gain", "lpf", "hpf", "zaoYinMen", "quChuJingYin", "tiaoPingQi", "dc", "dengHuaQi", "xiaoFengQi","xiaoGuoQiChuanJie"}) {
            auto *card = cards.add(new ProcessCard(ctx.style, key, true));
            if(key=="xiaoGuoQiChuanJie"){card->xiaoGuoQiChuanJieChoices=xiaoGuoQiChuanJieNames(ctx.settings);card->xiaoGuoQiChuanJieChoices.insert(0,"None");}
            addAndMakeVisible(card);
            card->change = [this](String op, var changes) { editTypes(op, changes); };
            card->details = [this,key] { editDetails(detailPage(key)); };
        }
        for (auto stage : processingPath)
            if (stage.bypassed) {
                auto *b = placeholders.add(new juce::TextButton(stage.label));
                addAndMakeVisible(b);
                b->setEnabled(false);
            }
        yinLiangPiPei.setClickingTogglesState(true);
        yinLiangPiPei.setToggleState(true, juce::dontSendNotification);
        loop.setClickingTogglesState(true);
        before.onClick = [this] { audition(false); };
        after.onClick = [this] { audition(true); };
        yinLiangPiPei.onClick = [this] { audition(after.getToggleState()); };
        loop.onClick = yinLiangPiPei.onClick;
        list.changed = [this](int row) {
            if (!juce::isPositiveAndBelow(row, keys.size()))
                return;
            if (keys[row].isEmpty())
                ++row;
            if (row < keys.size()) {
                current = keys[row];
                showCards();
            }
        };
        current = selected() ? selected()->classification.label() : "Kick";
        rows();
        inform("Track preset · all sessions"_js);
    }
    void layout(Rectangle<int> a) override {
        auto top = a.removeFromTop(32);
        selector.setBounds(top.removeFromLeft(std::min(280, a.getWidth() / 3)).reduced(2));
        for (auto *b : {&store, &storeAs, &del, &undo})
            b->setBounds(top.removeFromLeft(78).reduced(2));
        a.removeFromTop(12);
        same.setBounds(a.removeFromBottom(27));
        auto left = a.removeFromLeft(std::clamp(a.getWidth() * 38 / 100, 260, 620));
        auto header = left.removeFromTop(22);
        listHead = header;
        auto arrows = left.removeFromBottom(30);
        up.setBounds(arrows.removeFromLeft(40));
        down.setBounds(arrows.removeFromLeft(40));
        typePreset.setBounds(arrows.reduced(4, 0));
        list.setBounds(left);
        list.widths = {std::max(90, left.getWidth() - 260), 38, 50, 46, 40, 40};
        a.removeFromLeft(12);
        path = a.removeFromTop(58);
        auto listen = a.removeFromBottom(85);
        wave = listen.removeFromTop(48);
        boundsRow(listen, {&before, &after, &yinLiangPiPei, &loop});
        auto unused = a.removeFromBottom(23);
        auto width = unused.getWidth() / std::max(1,placeholders.size());
        for (auto *b : placeholders)
            b->setBounds(unused.removeFromLeft(width).reduced(2));
        auto w = a.getWidth() / 2, h = a.getHeight() / ((cards.size()+1)/2);
        for (int i = 0; i < cards.size(); ++i)
            cards[i]->setBounds(Rectangle<int>(a.getX() + i % 2 * w, a.getY() + i / 2 * h, w, h).reduced(3));
    }
    void paint(Graphics &g) override {
        EditorPanel::paint(g);
        auto header = listHead.reduced(5, 0);
        int col = 0;
        for (auto label : {"Type / version", "Tracks", "Level", "HPF", "Gate", "Strip", "FX chain"}) {
            auto cell = col < (int)list.widths.size() ? header.removeFromLeft(list.widths[col]) : header;
            caption(g, label, cell, ctx.style.muted, 11, true);
            ++col;
        }
        auto a = path;
        heading(g, current, a.removeFromTop(24));
        auto line = a.removeFromTop(15);
        for (auto stage : processingPath) {
            String label = displayText(stage.label) + (String(stage.key) == "wav" ? String{} : " › "_js);
            int w = juce::GlyphArrangement::getStringWidthInt(font(11), label) + 2;
            if (line.getWidth() < w)
                line = a.removeFromTop(15);
            String key(stage.key);
            bool active = key == "wav" || key == "format" || (example && enabled(example->plan[stage.key]));
            if (key == "dc") active = active && ctx.settings.dcMode == "filter";
            if (String(stage.key) == "ultrasonic")
                active = example && (double)example->data["rate"] > 44100;
            caption(g, label, line.removeFromLeft(w), active ? ctx.style.ink : ctx.style.muted.withAlpha(.55f),
                    11);
        }
        if (example)
            paintWave(g, wave, example->data, ctx.style);
    }

  private:
    Rows list;
    juce::ComboBox selector;
    juce::TextButton store{"Save"}, storeAs{"Save as…"_js}, del{"Delete"}, undo{"Undo"}, up{"↑"_js}, down{"↓"_js},
        before{"BEFORE"}, after{"AFTER"}, yinLiangPiPei{"GAIN MATCH"}, loop{"LOOP"}, typePreset{"Type preset…"_js};
    juce::ToggleButton same{"Same gain for the mics of one source"};
    juce::OwnedArray<juce::TextButton> placeholders;
    juce::OwnedArray<ProcessCard> cards;
    String current;
    StringArray keys;
    var preset, baseline;
    std::optional<Track> example;
    Rectangle<int> listHead, path, wave;
    std::unique_ptr<juce::DocumentWindow> quChuJingYinEditor;
    void refreshChoices() {
        selector.clear(juce::dontSendNotification);
        selector.addSectionHeading("Factory");
        selector.addItemList(factoryPresets(), 1);
        selector.addSectionHeading("Yours");
        int id = 10;
        for (auto f :
             ctx.settings.home.getChildFile("level_presets").findChildFiles(File::findFiles, false, "*.yaml"))
            selector.addItem(f.getFileNameWithoutExtension(), id++);
        selector.setText(preset["title"].toString(), juce::dontSendNotification);
    }
    void changed() {
        write("sessionOptions", "preset", preset.clone());
        same.setToggleState(preset["sameGain"], juce::dontSendNotification);
        juce::MessageManager::callAsync([self = juce::Component::SafePointer<PresetPanel>(this)] {
            if (self)
                self->showCards();
        });
    }
    StringArray order() const {
        StringArray names;
        if (auto *a = preset["order"].getArray())
            for (auto &v : *a)
                names.addIfNotAlreadyThere(v.toString());
        for (auto &t : types())
            names.addIfNotAlreadyThere(t.name);
        return names;
    }
    void rows() {
        keys.clear();
        list.data.clear();
        list.groups.clear();
        String family;
        for (auto name : order()) {
            int index = findType(name);
            if (index < 0)
                continue;
            auto &type = types()[index];
            if (type.family != family) {
                family = type.family;
                list.groups.insert(keys.size());
                keys.add("");
                list.data.push_back({family});
            }
            StringArray variants{""};
            variants.addArray(type.versions);
            for (auto version : variants) {
                String key = name + (version.isEmpty() ? String{} : " · "_js + version);
                keys.add(key);
                int count = 0;
                for (auto &t : ctx.review.tracks)
                    if (t.classification.type == index &&
                        (version.isEmpty() || version == t.classification.version))
                        ++count;
                auto cfg = preset["types"].getProperty(key, {});
                auto state = [&](const char *op) {
                    return cfg[op].hasProperty("enabled")
                               ? ((bool)cfg[op]["enabled"] ? String("On") : String("Off"))
                               : String("Auto");
                };
                list.data.push_back({version.isEmpty() ? name : "     " + version, String(count),
                                     unitLabel(cfg["gain"].getProperty("target", -18), " dB"), state("hpf"),
                                     state("zaoYinMen"), state("quChuJingYin"),cfg["xiaoGuoQiChuanJie"].getProperty("preset",dash).toString()});
            }
        }
        for (int i = 0; i < keys.size(); ++i)
            if (keys[i].isNotEmpty())
                updateRow(i);
        list.updateContent();
        list.selectRow(std::max(0, keys.indexOf(current)));
        same.setToggleState(preset["sameGain"], juce::dontSendNotification);
        showCards();
    }
    void reorder(int dir) {
        auto names = order();
        std::set<String> selectedTypes;
        eachSelected(
            [&](String type) { selectedTypes.insert(type.upToFirstOccurrenceOf(" · "_js, false, false)); });
        for (int k = 0; k < names.size(); ++k) {
            int i = dir < 0 ? k : names.size() - 1 - k, j = i + dir;
            if (j >= 0 && j < names.size() && selectedTypes.count(names[i]) && !selectedTypes.count(names[j]))
                names.move(i, j);
        }
        put(preset, "order", var(names));
        changed();
        rows();
    }
    void showCards() {
        if (current.isEmpty())
            return;
        auto type = current.upToFirstOccurrenceOf(" · "_js, false, false);
        int id = findType(type);
        if (id < 0)
            return;
        const Track *found = nullptr;
        for (auto &t : ctx.review.tracks)
            if (t.classification.type == id &&
                (!current.contains(" · "_js) || t.classification.label() == current)) {
                found = &t;
                break;
            }
        Track exampleTrack;
        if (found)
            exampleTrack = *found;
        else {
            exampleTrack.name = type + ".wav";
            exampleTrack.data = object();
            put(exampleTrack.data, "rms", -24.);
            put(exampleTrack.data, "activity", 50.);
        }
        exampleTrack.classification.type = id;
        exampleTrack.classification.version =
            current.contains(" · "_js) ? current.fromFirstOccurrenceOf(" · "_js, false, false) : String{};
        Review sample;
        sample.tracks.push_back(exampleTrack);
        auto local = object(), opts = object();
        put(opts, "preset", preset);
        put(local, "sessionOptions", opts);resolveChains(local,ctx.settings);
        applyPlans(sample, ctx.session, local);
        example = sample.tracks[0];
        auto inherited = local.clone();
        auto config = inherited["sessionOptions"]["preset"]["types"];
        if (auto *types = config.getDynamicObject())
            types->removeProperty(current);
        applyPlans(sample, ctx.session, inherited);
        for (auto *card : cards) {
            auto key = juce::Identifier(card->getName());
            auto op = example->plan[key].clone();
            put(op, "proposed", value(sample.tracks[0].plan[key]));
            put(op, "user", preset["types"].getProperty(current, {})[key]);
            card->show(op);
        }
        before.setEnabled(found);
        after.setEnabled(found);
        repaint();
    }
    template <class F> void eachSelected(F fn) {
        auto selectedRows = list.getSelectedRows();
        for (int i = 0; i < selectedRows.size(); ++i) {
            int row = selectedRows[i];
            if (!juce::isPositiveAndBelow(row, keys.size()))
                continue;
            if (keys[row].isNotEmpty())
                fn(keys[row]);
            else
                for (++row; row < keys.size() && keys[row].isNotEmpty(); ++row)
                    if (!keys[row].contains(" · "_js))
                        fn(keys[row]);
        }
    }
    void editTypes(String op, var u) {
        auto cfg = preset["types"].clone();
        if (!cfg.isObject())
            cfg = object();
        auto previous = cfg.getProperty(current, {}).getProperty(op, {});
        eachSelected([&](String key) {
            auto t = cfg.getProperty(key, {}).clone();
            if (!t.isObject())
                t = object();
            auto settings = t.getProperty(op, {}).clone();
            if (!settings.isObject())
                settings = object();
            if (u.isObject()) {
                for (auto &p : u.getDynamicObject()->getProperties())
                    if (previous[p.name] != p.value)
                        put(settings, p.name, p.value);
                if (auto *old = previous.getDynamicObject())
                    for (auto &p : old->getProperties())
                        if (!u.hasProperty(p.name))
                            settings.getDynamicObject()->removeProperty(p.name);
                put(t, op, settings);
            } else
                t.getDynamicObject()->removeProperty(op);
            put(cfg, key, t);
        });
        put(preset, "types", cfg);
        changed();
        for (int i = 0; i < keys.size(); ++i)
            if (keys[i].isNotEmpty())
                updateRow(i);
        list.repaint();
    }
    void updateRow(int row) {
        auto key = keys[row], parent = key.upToFirstOccurrenceOf(" · "_js, false, false);
        auto cfg = preset["types"].getProperty(parent, {}), version = preset["types"].getProperty(key, {});
        auto setting = [&](const char *op, const char *param, var fallback) {
            return version[op].getProperty(param, cfg[op].getProperty(param, fallback));
        };
        bool raw = preset["base"].toString() == "As recorded";
        auto &cells = list.data[row];
        cells.set(2, raw ? "Off" : unitLabel(setting("gain", "target", -18), " dB"));
        int column = 3;
        for (auto op : {"hpf", "zaoYinMen", "quChuJingYin"}) {
            auto on = setting(op, "enabled", var{});
            cells.set(column++, on.isVoid() ? (raw ? "Off" : "Auto") : (bool)on ? "On" : "Off");
        }
    }
    void applyType(var data) {
        if (!data.isObject())
            return;
        auto cfg = preset["types"].clone();
        eachSelected([&](String key) { put(cfg, key, data.clone()); });
        put(preset, "types", cfg);
        changed();
    }
    void saveNamed(String name) {
        if (storePreset(ctx.settings, name, preset)) {
            put(preset, "title", name);
            baseline = preset.clone();
            refreshChoices();
            changed();
            inform("Saved " + name);
        } else
            inform("Choose a new preset name.");
    }
    void askName(bool type) {
        auto *a = new juce::AlertWindow(displayText(type ? "Save type preset" : "Save track preset"), "",
                                        juce::MessageBoxIconType::NoIcon, this);
        a->addTextEditor("name", "");
        a->addButton("Cancel", 0);
        a->addButton("Save", 1);
        a->enterModalState(
            true,
            juce::ModalCallbackFunction::create([self = juce::Component::SafePointer<PresetPanel>(this), a,
                                                 type](int id) {
                if (!self || !id)
                    return;
                auto name = a->getTextEditorContents("name").trim();
                if (name.isEmpty() || safeName(name) != name)
                    return;
                if (type) {
                    auto cfg = object();
                    for (auto *c : self->cards) {
                        auto key = juce::Identifier(c->getName());
                        put(cfg, key, value(self->example->plan[key]));
                    }
                    if (saveJson(self->ctx.settings.home.getChildFile("type_presets").getChildFile(name + ".yaml"),
                                 cfg))
                        self->inform("Saved " + name);
                } else
                    self->saveNamed(name);
            }),
            true);
    }
    void audition(bool processed) {
        if (!ctx.listen || !example)
            return;
        auto r = ctx.review;
        auto state = draft.clone();
        auto cfg = state.getProperty("sessionOptions", {});
        if (!cfg.isObject())
            cfg = object();
        put(cfg, "preset", preset);
        put(state, "sessionOptions", cfg);
        applyPlans(r, ctx.session, state);
        before.setToggleState(!processed, juce::dontSendNotification);
        after.setToggleState(processed, juce::dontSendNotification);
        for (auto &t : r.tracks)
            if (t.name == example->name) {
                ctx.listen(t, r, processed, yinLiangPiPei.getToggleState(), loop.getToggleState());
                break;
            }
    }
    void editDetails(Page p) {
        if (!example)
            return;
        auto c = ctx;
        c.review.tracks = {*example};
        c.selected = example->name;
        c.state = object();
        auto inherited = preset.clone();
        auto types = inherited["types"];
        auto entry = types.getProperty(current, {}).clone();
        if (types.getDynamicObject())
            types.getDynamicObject()->removeProperty(current);
        auto options = object();
        put(options, "preset", inherited);
        put(c.state, "sessionOptions", options);
        put(c.state, example->name, entry.isObject() ? entry : object());
        c.commit = [this, name = example->name](const var &base, const var &d) {
            auto entry = d.getProperty(name, {});
            auto previous = base.getProperty(name, {});
            for (auto k : {"dengHuaQi", "xiaoFengQi", "hpf", "lpf", "quChuJingYin","tiaoPingQi","xiaoGuoQiChuanJie"})
                if (juce::JSON::toString(entry[k]) != juce::JSON::toString(previous[k]))
                    editTypes(k, entry[k]);
            return true;
        };
        auto panel = makeEditor(c, p);
        quChuJingYinEditor = std::make_unique<EditorWindow>(std::move(panel), ctx.settings, p,
                                                     [self = juce::Component::SafePointer<PresetPanel>(this)] {
                                                         if (self)
                                                             self->quChuJingYinEditor.reset();
                                                     });
    }
};
} // namespace
std::unique_ptr<EditorPanel> makeEditor(EditorContext c, Page p) {
    if(p==Page::xiaoGuoQiChuanJie || p==Page::plugins)return makeXiaoGuoQiChuanJieEditor(std::move(c),p);
    if(p==Page::tiaoPingQi)return makeTiaoPingQiEditor(std::move(c));
    if(p==Page::dengHuaQi || p==Page::xiaoFengQi)return makeDengHuaQiEditor(std::move(c),p);
    if (p == Page::notes || p == Page::duiQi) return makeMusicEditor(std::move(c),p);
    switch (p) {
    case Page::hunYinQi:
        case Page::cuHun:
        return std::make_unique<HunYinQiPanel>(std::move(c),p);
    case Page::presets:
        return std::make_unique<PresetPanel>(std::move(c));
    case Page::quChuJingYin:
        return std::make_unique<QuChuJingYinPanel>(std::move(c));
    case Page::names:
        return std::make_unique<NamesPanel>(std::move(c));
    default:
        return std::make_unique<RenderPanel>(std::move(c));
    }
}
EditorWindow::EditorWindow(std::unique_ptr<EditorPanel> p, const Settings &settings, Page page,
                           std::function<void()> done)
    : DocumentWindow(displayText(pageTitle(page)), p->getLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId),
                     closeButton),
      panel(p.get()), boundsFile(settings.home.getChildFile("windows").getChildFile(
                                     String(pageNames[static_cast<size_t>(page)].key) + ".json")),
      close(std::move(done)) {
    setUsingNativeTitleBar(true);
    setResizable(true, false);
    setResizeLimits(640, 480, 12000, 8000);
    setContentOwned(p.release(), false);
    bool wide=page==Page::xiaoGuoQiChuanJie || page==Page::tiaoPingQi || page==Page::presets || page==Page::dengHuaQi || page==Page::xiaoFengQi;
    centreWithSize(wide?1180:860,wide?760:610);
    restoreWindowStateFromString(boundsFile.loadFileAsString());
    panel->dismiss = [self = SafePointer<EditorWindow>(this)] {
        juce::MessageManager::callAsync([self] {
            if (self)
                self->close();
        });
    };
    if (page == Page::hunYinQi || page==Page::cuHun)
        setFullScreen(true);
    setVisible(true);
}
EditorWindow::~EditorWindow() {
    if (boundsFile.getParentDirectory().createDirectory().wasOk())
        boundsFile.replaceWithText(getWindowStateAsString());
}
void EditorWindow::closeButtonPressed() {
    if (!panel->dirty()) {
        panel->dismiss();
        return;
    }
    auto *question =
        new juce::AlertWindow(getName(), displayText("Keep these changes?"), juce::MessageBoxIconType::QuestionIcon, this);
    question->addButton("DISCARD", 1);
    question->addButton("STAY HERE", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    question->addButton("SAVE CHANGES", 2, juce::KeyPress(juce::KeyPress::returnKey));
    question->enterModalState(
        true, juce::ModalCallbackFunction::create([self = SafePointer<EditorWindow>(this)](int answer) {
            if (!self) return;
            if (answer == 1) self->panel->dismiss();
            if (answer == 2) self->panel->saveAndClose();
        }),
        true);
}
} // namespace qianzou::ui
