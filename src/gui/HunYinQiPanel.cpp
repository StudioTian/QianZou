#include "HunYinQiPanel.h"
#include <cstddef>
#include <exception>
#include <initializer_list>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <numbers>
#include <set>
#include "core/RenderMedia.h"
namespace qianzou::ui {
namespace {
String dbText(double v) { return v <= faderFloor ? "−∞"_js : unitLabel(std::min(v, faderTop), " dB"); }
void box(Graphics &g, Rectangle<int> a, Style &s) {
    g.setColour(s.panel);
    g.fillRoundedRectangle(a.toFloat(), 4);
    g.setColour(s.line);
    g.drawRoundedRectangle(a.toFloat().reduced(.5f), 4, 1);
}
int capY(Rectangle<int> a, double db) {
    return a.getBottom() - 6 - juce::roundToInt(faderPosition(db) * std::max(1, a.getHeight() - 12));
}
void fader(Graphics &g, Rectangle<int> a, double db, Style &s) {
    int x = a.getCentreX(), y = capY(a, db);
    g.setColour(s.bg);
    g.fillRoundedRectangle((float)x - 3, (float)a.getY() + 5, 6, (float)std::max(1, a.getHeight() - 10), 3);
    for (int tick : {-60, -35, -18, -12, -6, 0, 6, 12}) {
        g.setColour(tick == 0 ? s.accent : s.line);
        g.drawHorizontalLine(capY(a, tick), (float)x - 13, (float)x - 6);
    }
    g.setColour(s.muted);
    g.fillRoundedRectangle((float)x - 13, (float)y - 6, 26, 12, 2);
    g.setColour(s.panel);
    for (int d : {-3, 3})
        g.drawHorizontalLine(y + d, (float)x - 9, (float)x + 9);
    g.setColour(s.light ? juce::Colours::black : juce::Colours::white);
    g.drawHorizontalLine(y, (float)x - 12, (float)x + 12);
}
void meterBar(Graphics &g, Rectangle<int> a, const HunYinQiPlayer::Bar &v, Style &s) {
    auto h = [&](float level) {
        return juce::roundToInt(a.getHeight() * std::clamp(1. + powerDb(level * level) / 60., 0., 1.));
    };
    g.setColour(s.bg);
    g.fillRect(a);
    g.setColour(s.accent.withAlpha(.38f));
    g.fillRect(a.withTop(a.getBottom() - h(v.peak)));
    g.setColour(s.accent);
    g.fillRect(a.withTop(a.getBottom() - h(v.rms)));
    if (v.peak >= 1) {
        g.setColour(s.red);
        g.fillRect(a.withHeight(3));
    }
}
} // namespace
class LinkButton final : public juce::TextButton {
  public:
    LinkButton() : TextButton("LINK") {}
    void paintButton(Graphics &g, bool over, bool down) override {
        auto on = getToggleState();
        getLookAndFeel().drawButtonBackground(g, *this, findColour(on ? buttonOnColourId : buttonColourId), over,
                                              down);
        g.setColour(
            findColour(on ? textColourOnId : textColourOffId).withMultipliedAlpha(isEnabled() ? 1.f : .3f));
        juce::Path links;
        links.addRoundedRectangle(-9, -3, 11, 6, 3);
        links.addRoundedRectangle(-2, -3, 11, 6, 3);
        links.applyTransform(
            juce::AffineTransform::rotation(-.55f).translated(getWidth() * .5f, getHeight() * .5f));
        g.strokePath(links, juce::PathStrokeType(1.5f));
    }
};
class HunYinQiPanel::Strip final : public juce::Component, public juce::SettableTooltipClient {
  public:
    Strip(HunYinQiPanel &d, int index) : p(d), i(index) {
        for (auto [key, label] : std::initializer_list<std::pair<String, String>>{{"duiQi", "Align"},
                                                                                  {"lpf", "LPF"},
                                                                                  {"hpf", "HPF"},
                                                                                  {"zaoYinMen", "Gate"},
                                                                                  {"dengHuaQi", "EQ"},
                                                                                  {"quChuJingYin", "Strip silence"},
                                                                                  {"xiaoFengQi", "Clipper"},
                                                                                  {"xiaoGuoQiChuanJie", "FX chain"},
                                                                                  {"quLouYin","Bleed reduction"}}) {
            if(p.cuHun)break;
            if(key=="quLouYin" && (!p.track(i) || !p.track(i)->plan.hasProperty("quLouYin"))) continue;
            if(auto* t=p.track(i);t && t->fxCopy){
                if(String(key)=="hpf"&&t->stereoCopy){key="kuanDu";label="Width";}
                else if(String(key)!="duiQi"&&String(key)!="xiaoGuoQiChuanJie")continue;
            }
            keys.add(key);
            auto *b = ops.add(new juce::TextButton(label));
            addAndMakeVisible(b);
            b->setEnabled(StringArray{"lpf", "hpf", "zaoYinMen", "quChuJingYin","dengHuaQi","xiaoFengQi","xiaoGuoQiChuanJie","kuanDu"}.contains(key));
            b->onClick = [this, key] {
                auto *t = p.track(i);
                if (!t)
                    return;
                auto op = t->plan[juce::Identifier(key)];
                auto u = op["user"].clone();
                if (!u.getDynamicObject())
                    u = object();
                put(u, "enabled", !enabled(op));
                p.modify(t->name, key, u);
            };
        }
        for (auto *b : std::initializer_list<juce::TextButton *>{&solo, &mute, &link})
            addAndMakeVisible(b);
        solo.onClick = [this] { p.listen(i, true); };
        mute.onClick = [this] { p.listen(i, false); };
        link.onClick = [this] {
            p.desk.link(i, juce::ModifierKeys::currentModifiers.isShiftDown());
            p.sync();
        };
        link.setTooltip("Link to the next channel. Shift links a range.");
        setName(p.desk.channels[i].id);
        refresh();
    }
    void refresh() {
        auto &c = p.desk.channels[i];
        auto *t = p.track(i);
        for (int j = 0; j < ops.size(); ++j)
            if (t) {
                auto op = t->plan[juce::Identifier(keys[j])];
                if (keys[j] == "duiQi") {
                    ops[j]->setEnabled((bool)value(op)["offered"]);
                    ops[j]->setButtonText(enabled(op) ? duiQiLabel(op) : String("Align"));
                }
                if(keys[j]=="quLouYin") ops[j]->setEnabled(value(op)["sessionOn"] && value(op)["offered"]);
                if(t->fxCopy&&keys[j]!="xiaoGuoQiChuanJie"&&keys[j]!="kuanDu"){ops[j]->setEnabled(false);ops[j]->setButtonText(keys[j]=="duiQi"?"= v1":dash);}
                else if(keys[j]=="dengHuaQi")ops[j]->setEnabled((bool)value(op)["offered"]);
                ops[j]->setToggleState(enabled(op), juce::dontSendNotification);
                ops[j]->setTooltip(op["reason"].toString());
            }
        solo.setToggleState(c.solo, juce::dontSendNotification);
        mute.setToggleState(c.mute, juce::dontSendNotification);
        link.setEnabled(i + 1 < (int)p.desk.channels.size());
        link.setToggleState(link.isEnabled() && c.link == p.desk.channels[i + 1].id, juce::dontSendNotification);
        repaint();
    }
    int labelWidth(int index, int height) const {
        if (index >= ops.size()) return 0;
        auto& button = *ops[index];
        auto face = p.ctx.style.getTextButtonFont(button,height);
        return juce::GlyphArrangement::getStringWidthInt(face, displayText(button.getButtonText()))
               + 2 * (Style::textButtonInset + 1);
    }
    int minimumWidth() const {
        int width = 87;
        for (int j=0; j<ops.size(); j+=2)
            width = std::max(width, 8 + labelWidth(j,20) + labelWidth(j+1,20));
        return width;
    }
    void resized() override {
        auto a = getLocalBounds().reduced(4);
        head = a.removeFromTop(42);
        auto buttons = a.removeFromTop(p.cuHun?0:std::min(88, a.getHeight() / 3));
        int h = buttons.getHeight() / std::max(4,(ops.size()+1)/2);
        for (int j = 0; j < ops.size(); j += 2) {
            auto row = buttons.removeFromTop(h);
            int split = j+1 == ops.size() ? row.getWidth() :
                juce::jlimit(labelWidth(j,h-2), std::max(labelWidth(j,h-2),row.getWidth()-labelWidth(j+1,h-2)),
                             row.getWidth()/2);
            ops[j]->setBounds(row.removeFromLeft(split).reduced(1));
            if(j+1<ops.size())ops[j + 1]->setBounds(row.reduced(1));
        }
        pan = a.removeFromTop(28).reduced(3, 1);
        auto sm = a.removeFromTop(23);
        solo.setBounds(sm.removeFromLeft(sm.getWidth() / 2).reduced(1));
        mute.setBounds(sm.reduced(1));
        tape = a.removeFromBottom(30).reduced(0, 2);
        auto db = a.removeFromBottom(23);
        link.setBounds(db.removeFromRight(std::min(38, db.getWidth() / 2)).reduced(1));
        dbBox = db;
        a = a.reduced(2, 4);
        meter = a.removeFromRight(std::clamp(a.getWidth() / 5, 8, 18));
        slot = a;
    }
    void paint(Graphics &g) override {
        auto &s = p.ctx.style;
        auto &c = p.desk.channels[i];
        bool selected = p.desk.picked.count(i);
        box(g, getLocalBounds().reduced(1), s);
        auto colour = s.family(c.family);
        if (selected) {
            g.setColour(colour);
            g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1.5f), 4, 2);
        }
        if (auto *t = p.track(i)) {
            auto icon = head.withHeight(23).withSizeKeepingCentre(22, 22);
            typeIcon(g, types()[t->classification.type], icon.toFloat(), colour);
            caption(g, t->copyTag.isEmpty()?c.type:t->copyTag+" · "_js+c.type, head.withTrimmedTop(23), s.ink, 11, true, Justification::centred);
        }
        if (p.section && p.section->preparingAfter) {
            auto processed = p.section->processed.contains(c.id);
            caption(g, processed ? "AFTER" : "BEFORE", head.withHeight(13), processed ? s.accent : s.muted, 9);
        }
        int px = pan.getX() + juce::roundToInt((c.pan + 1) * .5 * (pan.getWidth() - 1));
        caption(g, c.pan == 0 ? "C" : String(juce::roundToInt(std::abs(c.pan) * 100)) + (c.pan < 0 ? " L" : " R"),
                pan.withHeight(16), s.muted, 11, false, Justification::centred);
        g.setColour(s.line);
        g.drawHorizontalLine(pan.getBottom() - 6, (float)pan.getX(), (float)pan.getRight());
        g.setColour(colour);
        g.fillEllipse((float)px - 3, (float)pan.getBottom() - 9, 6, 6);
        fader(g, slot, c.db, s);
        auto bars = p.player.bars[c.id];
        auto m = meter;
        auto *t = p.track(i);
        if (t &&
            (t->plan.hasProperty("joinTrack") || ((int)t->data["channels"] > 1 && !enabled(t->plan["mono"])))) {
            meterBar(g, m.removeFromLeft(m.getWidth() / 2).reduced(1, 0), bars[0], s);
            meterBar(g, m.reduced(1, 0), bars[1], s);
        } else
            meterBar(g, m.reduced(1, 0), bars[0], s);
        caption(g, dbText(c.db), dbBox, s.ink, 11, true, Justification::centred, true);
        auto paper = s.light ? juce::Colour(0xffe7dbb9) : juce::Colour(0xffd9ccaa);
        g.setColour(paper.interpolatedWith(colour, .14f));
        g.fillRect(tape);
        caption(g, c.tape, tape.reduced(3, 0), juce::Colour(0xff282b29), 13, true, Justification::centred,false,true);
    }
    void mouseDown(const juce::MouseEvent &e) override {
        if (e.mods.isPopupMenu()) {
            p.trackMenu(i);
            return;
        }
        auto point = e.getPosition();
        if (!p.desk.picked.count(i) || head.contains(point) || tape.contains(point))
            p.select(i, e.mods);
        if (pan.contains(point)) {
            dragPan = true;
            setPan(e.x);
        }
        if (slot.contains(point) && std::abs(e.y - capY(slot, p.desk.channels[i].db)) <= 8) {
            dragFader = true;
            startPos = faderPosition(p.desk.channels[i].db);
            lastDb = faderDb(startPos);
        }
    }
    void mouseDrag(const juce::MouseEvent &e) override {
        if (dragPan)
            setPan(e.x);
        if (dragFader) {
            auto db =
                faderDb(startPos - e.getDistanceFromDragStartY() / (double)std::max(1, slot.getHeight() - 12));
            p.moveFader(i, db - lastDb, e.mods.isAltDown());
            lastDb = db;
        }
    }
    void mouseUp(const juce::MouseEvent &) override { dragPan = dragFader = false; }
    void mouseDoubleClick(const juce::MouseEvent &e) override {
        if (pan.contains(e.getPosition())) {
            p.pan(i, 0);
        } else if (tape.contains(e.getPosition()))
            renameTape();
        else if (slot.contains(e.getPosition()) && std::abs(e.y - capY(slot, p.desk.channels[i].db)) <= 8) {
            p.moveFader(i, -p.desk.channels[i].db, e.mods.isAltDown());
        }
    }
    void mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &w) override {
        if (!p.desk.picked.count(i))
            p.select(i, e.mods);
        double step = w.deltaY > 0 ? 1 : -1;
        if (pan.contains(e.getPosition())) {
            p.pan(i, p.desk.channels[i].pan + step * .05);
        } else
            p.moveFader(i, step * (e.mods.isCtrlDown() ? .1 : .5), e.mods.isAltDown());
    }
    void renameTape() {
        auto t = p.track(i);
        if (!t)
            return;
        auto id = t->name;
        if (p.cuHun) {
            p.nameAt(p.getLocalArea(this, tape), p.desk.channels[i].output, [&owner = p, index = i](String text) {
                if (text.isEmpty()) return;
                renameCuHunChannel(owner.desk, index, text);
                owner.sync();
            });
            return;
        }
        p.nameAt(p.getLocalArea(this, tape), t->output, [&p = p, id](String text) {
            p.write(id, "handName", text);
            p.refreshReview();
        });
    }

  private:
    HunYinQiPanel &p;
    int i;
    StringArray keys;
    juce::OwnedArray<juce::TextButton> ops;
    juce::TextButton solo{"S"}, mute{"M"};
    LinkButton link;
    Rectangle<int> head, pan, slot, tape, meter, dbBox;
    bool dragFader = false, dragPan = false;
    double startPos = 0, lastDb = 0;
    void setPan(int x) {
        p.pan(i, 2. * (x - pan.getX()) / std::max(1, pan.getWidth() - 1) - 1);
    }
};
class HunYinQiPanel::Overview final : public juce::Component {
  public:
    explicit Overview(HunYinQiPanel &owner) : p(owner) { setName("Song overview and part markers"); }
    void paint(Graphics &g) override {
        auto &d = p.desk;
        auto &s = p.ctx.style;
        box(g, getLocalBounds(), s);
        auto a = getLocalBounds().reduced(4);
        auto wave = a.withTrimmedTop(22).withTrimmedBottom(8);
        double max = *std::max_element(d.overview.begin(), d.overview.end());
        g.setColour(s.muted);
        for (int i = 0; i < wave.getWidth(); ++i) {
            double y =
                std::sqrt(
                    d.overview[std::min(d.overview.size() - 1, i * d.overview.size() / (size_t)wave.getWidth())] /
                    std::max(.00000001, max)) *
                wave.getHeight() * .45;
            g.drawVerticalLine(wave.getX() + i, (float)(wave.getCentreY() - y),
                               (float)(wave.getCentreY() + y + 1));
        }
        auto left = x(d.stretch.start), right = x(d.stretch.start + d.stretch.length);
        auto region = Rectangle<int>::leftTopRightBottom(left, 22, right, getHeight() - 3);
        g.setColour(s.accent.withAlpha(.13f));
        g.fillRect(region);
        g.setColour(s.accent);
        g.drawRect(region);
        plaques.clear();
        for (int i = 0; i < (int)d.parts.size(); ++i) {
            auto &m = d.parts[i];
            auto label = String(i + 1) + (m.name.isEmpty() ? String{} : "  " + m.name);
            int px = x(m.at),
                w = std::clamp(juce::GlyphArrangement::getStringWidthInt(font(12, true), label) + 14, 23, 160);
            auto chip = Rectangle<int>(std::min(px, getWidth() - w), 2, w, 19);
            plaques.push_back(chip);
            g.setColour(s.line);
            g.drawVerticalLine(px, 21, (float)getHeight() - 4);
            g.setColour(s.raised);
            g.fillRoundedRectangle(chip.toFloat(), 3);
            caption(g, label, chip, s.ink, 12, true, Justification::centred);
        }
        if (auto *t = p.track(d.primary);
            t && enabled(t->plan["quChuJingYin"]) && p.section && !p.section->blocks.empty()) {
            g.setColour(s.family(types()[t->classification.type].family));
            for (auto &clip : p.section->clipsFor(t->name))
                g.fillRect(x(clip.start), getHeight() - 6, std::max(1, x(clip.end) - x(clip.start)), 3);
        }
        int at = x(p.player.position());
        g.setColour(s.ink);
        g.drawVerticalLine(at, 22, (float)getHeight() - 4);
    }
    void mouseMove(const juce::MouseEvent &e) override { cursor = time(e.x); }
    void mouseDown(const juce::MouseEvent &e) override {
        cursor = time(e.x);
        part = hit(e.getPosition());
        old = p.desk.stretch;
        mode = 0;
        if (e.mods.isPopupMenu()) {
            juce::PopupMenu menu;
            auto self = SafePointer<Overview>(this);
            int index = part;
            double at = cursor;
            if (index >= 0) {
                menu.addItem("Rename marker…"_js, [self, index] {
                    if (self)
                        self->renamePart(index);
                });
                menu.addItem("Delete marker", [self, index] {
                    if (self && index < (int)self->p.desk.parts.size()) {
                        self->p.desk.parts.erase(self->p.desk.parts.begin() + index);
                        self->p.sync();
                    }
                });
            } else
                menu.addItem("Add marker here", [self, at] {
                    if (self) {
                        self->p.desk.addPart(at);
                        self->p.sync();
                    }
                });
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMousePosition());
            return;
        }
        if (part >= 0)
            mode = 1;
        else if (p.cuHun) {
            p.player.seek(cursor);
            repaint();
        }
        else if (std::abs(e.x - x(old.start)) <= 6)
            mode = 2;
        else if (std::abs(e.x - x(old.start + old.length)) <= 6)
            mode = 3;
        else
            mode = 4;
    }
    void mouseDrag(const juce::MouseEvent &e) override {
        cursor = time(e.x);
        if (mode == 1) {
            p.desk.movePart(part, cursor, e.mods.isShiftDown());
            p.sync();
        } else if (mode >= 2) {
            double delta = time(e.x) - time(e.getMouseDownX());
            auto s = old;
            if (mode == 2) {
                s.start += delta;
                s.length -= delta;
            } else if (mode == 3)
                s.length += delta;
            else
                s.start += delta;
            p.desk.stretch = clampStretch(s, p.desk.duration, p.desk.grid);
            repaint();
        }
    }
    void mouseUp(const juce::MouseEvent &e) override {
        if (p.cuHun && mode == 1 && !e.mouseWasDraggedSinceMouseDown()) {
            p.player.seek(p.desk.parts[part].at);
        } else if (mode >= 2 && e.mouseWasDraggedSinceMouseDown()) {
            p.sync();
            p.request();
        } else if (mode == 4 && e.getNumberOfClicks() == 1) {
            if (cursor >= old.start && cursor < old.start + old.length)
                p.player.seek(cursor);
            else {
                p.desk.stretch = p.desk.stretchAt(cursor);
                p.sync();
                p.request();
            }
        }
        mode = 0;
    }
    void mouseDoubleClick(const juce::MouseEvent &e) override {
        int i = hit(e.getPosition());
        if (i >= 0)
            renamePart(i);
        else {
            p.desk.addPart(time(e.x), {}, e.mods.isShiftDown());
            p.sync();
        }
    }
    double cursor = 0;

  private:
    HunYinQiPanel &p;
    int mode = 0, part = -1;
    Stretch old;
    std::vector<Rectangle<int>> plaques;
    int x(double sec) const {
        return 4 + juce::roundToInt(sec / std::max(.00001, p.desk.duration) * (getWidth() - 8));
    }
    double time(int px) const {
        return p.desk.duration * std::clamp((px - 4.) / std::max(1, getWidth() - 8), 0., 1.);
    }
    int hit(juce::Point<int> pt) const {
        for (int i = (int)plaques.size(); --i >= 0;)
            if (plaques[i].contains(pt))
                return i;
        return -1;
    }
    void renamePart(int i) {
        if (i < 0 || i >= (int)plaques.size())
            return;
        p.nameAt(p.getLocalArea(this, plaques[i]).withWidth(150), p.desk.parts[i].name, [this, i](String s) {
            if (i < (int)p.desk.parts.size()) {
                p.desk.parts[i].name = s;
                p.sync();
            }
        });
    }
};
class HunYinQiPanel::Master final : public juce::Component {
  public:
    explicit Master(HunYinQiPanel &owner) : p(owner) {
        for (auto *b : {&boost0, &boost6, &boost10, &mono, &ref, &clearS, &clearM})
            addAndMakeVisible(b);
        int n = 0;
        for (auto *b : {&boost0, &boost6, &boost10}) {
            int db = n++ == 0 ? 0 : b == &boost6 ? 6 : 10;
            b->setColour(juce::TextButton::textColourOnId, p.ctx.style.amber);
            b->onClick = [this, db] {
                p.monitor.boost = db;
                p.syncMonitor();
            };
        }
        mono.onClick = [this] {
            p.monitor.mono = !p.monitor.mono;
            p.syncMonitor();
        };
        ref.onClick = [this] {
            if (!referenceFile(p.ctx.session, p.review, p.desk).existsAsFile()) {
                p.chooseRef();
                return;
            }
            p.monitor.ref = !p.monitor.ref;
            p.refMatched = false;
            p.syncMonitor();
        };
        ref.addMouseListener(this, false);
        ref.setTooltip("Compare the loudness-matched reference. Right-click to choose a file.");
        clearS.onClick = [this] {
            for (auto &c : p.desk.channels)
                c.solo = false;
            p.sync(false);
        };
        clearM.onClick = [this] {
            if (!p.cuHun)
                for (int i : p.muted) p.rememberMute(i);
            for (auto &c : p.desk.channels)
                c.mute = false;
            p.sync(p.cuHun);
        };
        setName("Master");
    }
    void refresh() {
        for (auto [b, on] :
             std::initializer_list<std::pair<juce::TextButton *, bool>>{{&boost0, p.monitor.boost == 0},
                                                                        {&boost6, p.monitor.boost == 6},
                                                                        {&boost10, p.monitor.boost == 10},
                                                                        {&mono, p.monitor.mono},
                                                                        {&ref, p.monitor.ref}})
            b->setToggleState(on, juce::dontSendNotification);
        refreshListen();
        refreshReference();
        repaint();
    }
    void refreshListen() {
        clearS.setEnabled(!p.soloed.empty());
        clearM.setEnabled(!p.muted.empty());
    }
    void refreshReference() {
        auto file = p.section ? p.section->reference : referenceFile(p.ctx.session, p.review, p.desk);
        if (p.section)
            ref.setTooltip(file.getFileName() + "  " + p.section->referenceInfo + "  Match " +
                           dbLabel(powerDb(p.monitor.refGain * p.monitor.refGain)) + " dB");
        ref.setButtonText(file == File{} ? "REF…"_js : "REF");
    }
    void resized() override {
        auto a = getLocalBounds().reduced(9);
        a.removeFromTop(21);
        screen = a.removeFromTop(std::min(92, a.getHeight() / 3));
        boostTitle = a.removeFromTop(16);
        auto row = a.removeFromTop(23);
        int w = row.getWidth() / 4;
        for (auto *b : {&boost0, &boost6, &boost10, &mono})
            b->setBounds(row.removeFromLeft(w).reduced(1));
        row = a.removeFromTop(25);
        w = row.getWidth() / 3;
        for (auto *b : {&ref, &clearS, &clearM})
            b->setBounds(row.removeFromLeft(w).reduced(1));
        a.removeFromTop(10);
        slot = a.removeFromLeft(std::min(47, a.getWidth() / 4)).withTrimmedBottom(21);
        vu = a;
        refresh();
    }
    void paint(Graphics &g) override {
        auto &s = p.ctx.style;
        box(g, getLocalBounds(), s);
        caption(g, "MASTER", getLocalBounds().reduced(10, 3).withHeight(21), s.ink, 14, true);
        g.setColour(s.bg);
        g.fillRoundedRectangle(screen.toFloat(), 3);
        caption(g, "MONITOR BOOST", boostTitle, s.muted, 10, true);
        auto d = screen.reduced(7, 1);
        auto &m = p.player.meter;
        auto row = d.removeFromTop(18);
        caption(g, "INTEGRATED", row.removeFromLeft(85), s.muted, 11, true);
        caption(g, m.maximum > 0 ? "● OVER"_js : "OVER", row, m.maximum > 0 ? s.red : s.muted, 10, true,
                Justification::centredRight);
        caption(g, dbLabel(m.integrated) + " LUFS", d.removeFromTop(28), s.accent, 23, true,
                Justification::centredLeft, true);
        auto metrics = [&](String l, double v, String r, double w) {
            auto line = d.removeFromTop(14);
            caption(g, l + "  " + dbLabel(v), line.removeFromLeft(line.getWidth() / 2), s.ink, 11, false,
                    Justification::centredLeft, true);
            caption(g, r + "  " + dbLabel(w), line, r == "TRUE PK" && w > 0 ? s.red : s.ink, 11, false,
                    Justification::centredLeft, true);
        };
        metrics("SHORT", m.shortTerm, "RMS", m.rms);
        metrics("PEAK", m.peak, "TRUE PK", m.truePeak);
        caption(g, "MAX  " + dbLabel(m.maximum), d, s.muted, 10, true);
        fader(g, slot, p.desk.master, s);
        caption(g, dbText(p.desk.master), slot.withY(slot.getBottom()).withHeight(20), s.ink, 11, true,
                Justification::centred);
        auto a = vu;
        auto top = a.removeFromTop(a.getHeight() / 2);
        needle(g, top, "MASTER  VU", m.masterVu(p.ctx.settings.vuZero));
        auto *selected = p.track(p.desk.primary);
        needle(g, a, "CHANNEL  VU",
               selected ? m.channelVu(p.cuHun?(double)selected->data["rms"]:estimatedOutput(*selected, p.ctx.settings.maxBoost)) : silenceDb);
    }
    void mouseDown(const juce::MouseEvent &e) override {
        if (e.eventComponent == &ref) {
            if (e.mods.isPopupMenu())
                p.refMenu();
            return;
        }
        if (vu.contains(e.getPosition()) && e.mods.isPopupMenu()) {
            if(!p.cuHun)p.openExportMenu();
            return;
        }
        if (screen.contains(e.getPosition()))
            p.player.resetMeter();
        grab = slot.contains(e.getPosition()) && std::abs(e.y - capY(slot, p.desk.master)) <= 8;
        start = faderPosition(p.desk.master);
    }
    void mouseDrag(const juce::MouseEvent &e) override {
        if (grab) {
            p.desk.master =
                faderDb(start - e.getDistanceFromDragStartY() / (double)std::max(1, slot.getHeight() - 12));
            p.sync();
        }
    }
    void mouseDoubleClick(const juce::MouseEvent &e) override {
        if (slot.contains(e.getPosition())) {
            p.desk.master = 0;
            p.sync();
        }
    }
    void mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &w) override {
        if (slot.contains(e.getPosition())) {
            p.desk.master = std::clamp(p.desk.master + std::copysign(e.mods.isCtrlDown() ? .1 : .5, w.deltaY),
                                       faderFloor, faderTop);
            p.sync();
        }
    }

  private:
    HunYinQiPanel &p;
    juce::TextButton boost0{"0"}, boost6{"+6"}, boost10{"+10"}, mono{"MONO"}, ref{"REF"}, clearS{"CLEAR S"},
        clearM{"CLEAR M"};
    Rectangle<int> screen, slot, vu, boostTitle;
    double start = 0;
    bool grab = false;
    void needle(Graphics &g, Rectangle<int> box, String label, double db) {
        auto &s = p.ctx.style;
        box = box.reduced(2);
        g.setColour(s.raised);
        g.fillRoundedRectangle(box.toFloat(), 4);
        caption(g, label, box.removeFromTop(18), s.muted, 10, true, Justification::centred);
        auto a = box.reduced(5);
        if (a.isEmpty())
            return;
        auto point = [&](double v) {
            double frac = std::clamp((v + 20) / 23., 0., 1.);
            return juce::Point<float>((float)(a.getX() + frac * a.getWidth()),
                                      (float)(a.getY() + a.getHeight() * (.22 + .25 * std::pow(2 * frac - 1, 2))));
        };
        juce::Path scale;
        for (int i = -20; i <= 3; ++i) {
            auto pt = point(i);
            if (i == -20)
                scale.startNewSubPath(pt);
            else
                scale.lineTo(pt);
        }
        g.setColour(s.muted);
        g.strokePath(scale, juce::PathStrokeType(1));
        for (int t : {-20, -10, 0, 3}) {
            auto pt = point(t);
            g.setColour(t > 0 ? s.red : s.muted);
            g.drawVerticalLine((int)pt.x, pt.y - 3, pt.y + 3);
            caption(g, String(t),
                    {(int)std::clamp(pt.x - 11.f, (float)a.getX(), (float)std::max(a.getX(), a.getRight() - 22)),
                     (int)pt.y - 17, 22, 14},
                    s.muted, 9);
        }
        auto pt = point(db);
        g.setColour(s.amber);
        g.drawLine((float)a.getCentreX(), (float)a.getBottom(), pt.x, pt.y, 2);
    }
};
juce::ThreadPool &HunYinQiPanel::workerPool() {
    struct Pool final : juce::DeletedAtShutdown {
        juce::ThreadPool threads{4};
        static Pool *&instance() {
            static Pool *pool = nullptr;
            return pool;
        }
        ~Pool() override {
            threads.removeAllJobs(true, -1);
            instance() = nullptr;
        }
    };
    auto *&pool = Pool::instance();
    if (!pool) pool = new Pool;
    return pool->threads;
}

HunYinQiPanel::HunYinQiPanel(EditorContext c, Page kind, Ask prompt)
    : EditorPanel(std::move(c), kind), desk(kind == Page::cuHun ? Review{} : ctx.review, ctx.state["hunYinQi"]),
      ask(std::move(prompt)), review(ctx.review), reflected(ctx.state) {
    cuHun = kind == Page::cuHun;
    if (cuHun) {
        renderedDesk = background([dir = ctx.rendered, source = ctx.review, state = ctx.state] {
            auto manifest = juce::JSON::parse(dir.getChildFile("Report/report.json"));
            if (!manifest.hasProperty("lengthSamples")) {
                auto rows = manifest["outputs"];
                juce::AudioFormatManager fm;
                fm.registerBasicFormats();
                for (int i = 0; i < rows.size(); ++i) {
                    auto row = rows[i];
                    auto path = row["path"].toString();
                    auto f = dir.getChildFile(path);
                    if (!f.isAChildOf(dir)) continue;
                    if (row["reference"] && !manifest.hasProperty("referencePath"))
                        put(manifest, "referencePath", path);
                    if (!manifest.hasProperty("lengthSamples"))
                        if (std::unique_ptr<juce::AudioFormatReader> reader{fm.createReaderFor(f)})
                            put(manifest, "lengthSamples", reader->lengthInSamples);
                }
                put(manifest, "desk", state["hunYinQi"]);
                put(manifest, "markers", sessionMarkers(source.music, state["hunYinQi"]));
                auto options = state["sessionOptions"]["render"];
                put(manifest, "quChuJingYinBaked",
                    options["quChuJingYin"].toString().contains("udio") ||
                        !(bool)options.getProperty("reaper", true));
            }
            auto review = cuHunTracks(manifest, source);
            auto saved = juce::JSON::parse(dir.getChildFile("Report/mix.json"));
            auto prior = saved["sessionId"] == manifest["sessionId"] ? saved : state["cuHun"];
            auto deskManifest = object();
            overlayProperties(deskManifest, manifest);
            auto mini = state["hunYinQi"];
            if (mini.hasProperty("started") || (bool)mini["opened"]) put(deskManifest, "desk", mini);
            auto desk = cuHunDesk(review, deskManifest, prior);
            if (prior.hasProperty("monitorReference") && prior["renderReference"] == manifest["referencePath"])
                desk.reference = prior["monitorReference"].toString();
            return std::tuple{std::move(manifest), std::move(review), std::move(desk)};
        });
        monitor.after = true;
        monitor.yinLiangPiPei = false;
        monitor.loop = false;
        addAndMakeVisible(sendDesk);
        addAndMakeVisible(addMarker);
        addMarker.onClick = [this] {
            desk.addPart(player.position());
            sync();
        };
        sendDesk.setEnabled(false);
        sendDesk.onClick = [this] { confirmCuHunSave(true, false); };
    }
    master = std::make_unique<Master>(*this);
    overview = std::make_unique<Overview>(*this);
    for (auto *comp : std::initializer_list<juce::Component *>{master.get(), overview.get(), &viewport, &loop,
                                                               &before, &after, &yinLiangPiPei, &play, &cancel, &showFile})
        addAndMakeVisible(comp);
    for (auto *b : {&before, &after, &yinLiangPiPei})
        b->setVisible(!cuHun);
    viewport.setViewedComponent(&rack, false);
    viewport.setScrollBarsShown(false, true);
    for (String k : {"lpf", "hpf", "zaoYinMen", "quChuJingYin", "tiaoPingQi", "dengHuaQi", "xiaoFengQi","xiaoGuoQiChuanJie","kuanDu"}) {
        if (cuHun)
            break;
        auto *card = cards.add(new ProcessCard(ctx.style, k));
        addAndMakeVisible(card);
        card->change = [this](String op, var u) {
            if (auto *t = track(desk.primary))
                modify(t->name, op, u);
        };
        card->details = [this,k] { quChuJingYinDetails(detailPage(k)); };
    }
    for (String k : {"Align"}) {
        if(cuHun)break;
        auto *b = bypass.add(new juce::TextButton(k));
        addAndMakeVisible(b);
        if (k == "Align")
            b->onClick = [this] { quChuJingYinDetails(Page::duiQi); };
        else
            b->setEnabled(false);
    }
    loop.onClick = [this] {
        monitor.loop = !monitor.loop;
        syncMonitor();
    };
    before.onClick = [this] {
        monitor.after = false;
        syncMonitor();
    };
    after.onClick = [this] {
        monitor.after = true;
        syncMonitor();
    };
    yinLiangPiPei.onClick = [this] {
        monitor.yinLiangPiPei = !monitor.yinLiangPiPei;
        syncMonitor();
    };
    play.onClick = [this] { togglePlay(); };
    cancel.onClick = [this] {
        ++jobs->generation;
        if (dismiss)
            dismiss();
    };
    showFile.onClick = [this] {
        if (lastFile.existsAsFile())
            lastFile.revealToUser();
    };
    showFile.setVisible(false);
    needsProposal = !cuHun && !ctx.state["hunYinQi"].hasProperty("length");
    overviewDeferred = !cuHun && !needsProposal;
    if (needsProposal) startOverview();
    addChildComponent(progressDot);
    addAndMakeVisible(openingBar);
    openingBar.setName(TRANS("Preparing the mixer"));
    openingBar.setPercentageDisplay(false);
    play.setEnabled(false);
    response = std::make_unique<ResponsePlot>(ctx.style, false, ctx.settings.hpfOrder);
    response->compact = true;
    addAndMakeVisible(*response);
    response->edit = [this](String op, String field, double x) {
        if (auto *t = track(desk.primary)) {
            auto u = t->plan[juce::Identifier(op)]["user"].clone();
            if (!u.isObject())
                u = object();
            put(u, field, x);
            if (op != "dengHuaQi")
                put(u, "option", "USER");
            modify(t->name, op, u);
        }
    };
    response->reset = [this](String op, String field) {
        if (auto *t = track(desk.primary)) {
            auto u = t->plan[juce::Identifier(op)]["user"].clone();
            if (!u.isObject())
                return;
            u.getDynamicObject()->removeProperty(field);
            u.getDynamicObject()->removeProperty(op == "dengHuaQi" ? field + "Hz" : String("option"));
            modify(t->name, op, u);
        }
    };
    addChildComponent(curveSolo);
    curveSolo.onClick = [this] {
        if (desk.primary >= 0) {
            listen(desk.primary, true);
        }
    };
    curveSolo.setTooltip("Solo the selected channel");
    progressDot.setText("●"_js, juce::dontSendNotification);
    progressDot.setJustificationType(Justification::centred);
    progressDot.setTooltip("Calculating the rest of the section…"_js);
    cancel.toFront(false);
    buildStrips();
    sync(false);
    request();
    startTimerHz(24);
}
HunYinQiPanel::~HunYinQiPanel() {
    stopTimer();
    jobs->stopping = true;
    ++jobs->generation;
    jobs->cancelExport = true;
    player.stop();
    if (liveEdits && ctx.live)
        ctx.live(nullptr);
    viewport.setViewedComponent(nullptr, false);
}
const Track *HunYinQiPanel::track(int i) const {
    return juce::isPositiveAndBelow(i, int(stripTracks.size())) ? stripTracks[i] : nullptr;
}
void HunYinQiPanel::buildStrips() {
    rebuildListen();
    std::map<String, const Track *> tracks;
    for (auto &track : review.tracks)
        tracks.emplace(track.name, &track);
    stripTracks.clear();
    for (auto &channel : desk.channels)
        stripTracks.push_back(tracks[channel.id]);
    strips.clear();
    minStripWidth = 87;
    lastStripX = -1;
    updateCards();
    resized();
}
void HunYinQiPanel::updateCards() {
    auto *t = track(desk.primary);
    if(response){response->track=t;response->repaint();}
    for (auto *c : cards) {
        bool show=t && (c->getName()=="kuanDu" ? t->fxCopy && t->stereoCopy : !t->fxCopy || c->getName()=="xiaoGuoQiChuanJie");
        c->setVisible(show);c->setEnabled(show);
        c->show(t ? t->plan[juce::Identifier(c->getName())] : var{});
        if(t&&section&&section->monoChanges.count(t->name))c->kuanDuReading(section->monoChanges.at(t->name));
    }
    repaint();
}
void HunYinQiPanel::select(int i, const juce::ModifierKeys &mods, bool pass) {
    if (!juce::isPositiveAndBelow(i, int(desk.channels.size()))) return;
    bool ctrl = mods.isCtrlDown() || mods.isCommandDown(), shift = mods.isShiftDown();
    std::set<int> changed;
    if (pass && !ctrl && !shift && i != desk.primary && soloed.size() == 1) {
        auto prior = *soloed.begin();
        rememberMute(i);
        desk.channels[prior].solo = false;
        desk.channels[i].solo = true;
        desk.channels[i].mute = false;
        changed = {prior, i};
    }
    desk.select(i, ctrl, shift, false);
    updateCards();resized();
    changeChannels(changed, false);
    updatePriority();
}
void HunYinQiPanel::moveFader(int i, double delta, bool alt) {
    changeChannels(desk.moveFader(i, delta, alt), true);
}
void HunYinQiPanel::pan(int i, double value) {
    auto &channel = desk.channels[i];
    channel.panEdited = true;
    if (!channel.panLocked) channel.pan = std::clamp(value, -1., 1.);
    changeChannels({i}, true);
}
void HunYinQiPanel::listen(int i, bool solo) {
    auto prior = desk.primary;
    bool persist = cuHun || (!solo && desk.channels[i].copy);
    if (!persist && pendingDesk) {
        if (desk.picked.contains(i)) {
            for (auto j : desk.picked) rememberMute(j);
        } else rememberMute(i);
    }
    desk.listen(i, solo);
    changeChannels(desk.picked, persist);
    if (prior != desk.primary) {
        updateCards();
        resized();
        updatePriority();
    }
}
void HunYinQiPanel::changeChannels(const std::set<int> &changed, bool persist) {
    bool priorityChanged = false;
    for (int i : changed) {
        auto &channel = desk.channels[i];
        if (channel.solo) priorityChanged |= soloed.insert(i).second;
        else priorityChanged |= soloed.erase(i) != 0;
        if (channel.mute) muted.insert(i);
        else muted.erase(i);
        if (auto it = strips.find(i); it != strips.end()) it->second->refresh();
    }
    if (priorityChanged) updatePriority();
    pendingDesk |= persist;
    if (persist) savedMutes.clear();
    player.updateChannels(section, desk, changed, !soloed.empty(), ctx.settings.panLaw, listening());
    curveSolo.setToggleState(soloed.contains(desk.primary), juce::dontSendNotification);
    master->refreshListen();
    scheduleReferenceMatch();
}
void HunYinQiPanel::rememberMute(int i) {
    // A temporary solo can unmute a copy without changing its saved mute.
    if (pendingDesk && (cuHun || desk.channels[i].copy)) savedMutes.try_emplace(i, desk.channels[i].mute);
}
var HunYinQiPanel::stateForSave() const {
    if (!pendingDesk) return draft;
    auto state = copyObject(draft);
    auto mix = cuHun ? cuHunState(desk) : desk.save();
    for (auto [i, mute] : savedMutes) {
        auto entry = mix["channels"].getProperty(desk.channels[i].id, {});
        put(entry, "mute", mute);
    }
    put(state, cuHun ? "cuHun" : "hunYinQi", mix);
    return state;
}
void HunYinQiPanel::flushDesk() {
    if (!pendingDesk) return;
    draft = stateForSave();
    pendingDesk = false;
    savedMutes.clear();
}
bool HunYinQiPanel::apply() {
    if (cuHun) return saveRough(false);
    flushDesk();
    return EditorPanel::apply();
}
void HunYinQiPanel::saveAndClose() {
    if (!cuHun) return EditorPanel::saveAndClose();
    if (initial) return;
    if (!sendDesk.isEnabled() || !cuHunLevelsChanged(openedMix, cuHunState(desk)))
        return confirmCuHunSave(false, true);
    auto question = juce::MessageBoxOptions::makeOptionsYesNoCancel(juce::MessageBoxIconType::QuestionIcon,
        displayText("Rough mix"), displayText("Also send the changed mix to the DAW project?"),
        displayText("Send to the DAW project"), displayText("Save mix only"), displayText("Cancel"), this);
    ask(question, [self = SafePointer<HunYinQiPanel>(this)](int answer) {
        if (self && answer != 0) self->confirmCuHunSave(answer == 1, true);
    });
}
void HunYinQiPanel::confirmCuHunSave(bool send, bool close) {
    auto complete = [self = SafePointer<HunYinQiPanel>(this), send, close] {
        if (self && self->saveRough(send)) {
            if (close && self->dismiss) self->dismiss();
            else if (send) self->inform("Updated the rendered DAW projects.");
        }
    };
    auto mix = cuHunState(desk);
    bool rewrite = send || !sameDecision(mix["parts"], openedMix["parts"]);
    for (const auto &c : desk.channels)
        rewrite |= c.output != openedMix["channels"].getProperty(c.id, {})["output"].toString();
    if (rewrite && cuHunProjectsEdited(ctx.rendered, manifest)) {
        auto question = juce::MessageBoxOptions::makeOptionsOkCancel(juce::MessageBoxIconType::WarningIcon,
            displayText("Rough mix"), displayText("A project was edited in the DAW. Update the rendered projects?"),
            displayText("Update projects"), displayText("Cancel"), this);
        ask(question, [complete](int answer) { if (answer == 1) complete(); });
    } else complete();
}
bool HunYinQiPanel::saveRough(bool send) {
    if (initial) return false;
    flushDesk();
    auto beforeSave = copyObject(draft);
    auto mix = cuHunState(desk);
    put(mix, "sessionId", manifest["sessionId"]);
    put(mix, "renderReference", manifest["referencePath"]);
    put(mix, "monitorReference", desk.reference);
    put(draft, "cuHun", mix);
    bool renamed = false;
    for (const auto &c : desk.channels)
        if (openedMix["channels"].getProperty(c.id, {})["output"].toString() != c.output) {
            write(c.id, "handName", c.output);
            renamed = true;
        }
    if (!sameDecision(mix["parts"], openedMix["parts"])) {
        write("hunYinQi", "markers", mix["parts"]);
        write("hunYinQi", "markerBasis", manifest["projectMusic"]["markers"]);
        write("hunYinQi", "markersEdited", true);
    }
    if (referenceEdited)
        write("hunYinQi", "reference", desk.reference);
    if (renamed) player.stop();
    String error;
    if (!saveCuHun(ctx.rendered, mix, send, error, [this] { return EditorPanel::apply(); }, diskManifest)) {
        draft = std::move(beforeSave);
        inform(error);
        return false;
    }
    openedMix = mix;
    ctx.state = copyObject(draft);
    diskManifest = juce::JSON::parse(ctx.rendered.getChildFile("Report/report.json"));
    if (diskManifest.hasProperty("lengthSamples")) manifest = diskManifest;
    if (renamed) request();
    return true;
}
void HunYinQiPanel::updatePriority() {
    StringArray names;
    for (int i : soloed) names.add(desk.channels[i].id);
    if (auto *t = track(desk.primary)) names.add(t->name);
    for (auto &[i, strip] : strips)
        if (auto *t = track(i)) names.add(t->name);
    jobs->preferred.store(std::make_shared<StringArray>(std::move(names)));
}
void HunYinQiPanel::rebuildListen() {
    soloed.clear();
    muted.clear();
    for (int i = 0; i < int(desk.channels.size()); ++i) {
        if (desk.channels[i].solo) soloed.insert(i);
        if (desk.channels[i].mute) muted.insert(i);
    }
}
void HunYinQiPanel::sync(bool persist) {
    rebuildListen();
    updatePriority();
    curveSolo.setToggleState(desk.primary >= 0 && desk.channels[desk.primary].solo, juce::dontSendNotification);
    if (persist) {
        put(draft, cuHun?"cuHun":"hunYinQi", cuHun?cuHunState(desk):desk.save());
        pendingDesk = false;
        savedMutes.clear();
    }
    if (section) player.update(section, desk, ctx.settings.panLaw, listening());
    for (auto &[index, strip] : strips) strip->refresh();
    refreshMonitor();
}
void HunYinQiPanel::syncMonitor() {
    player.updateChannels(section, desk, {}, !soloed.empty(), ctx.settings.panLaw, listening());
    refreshMonitor();
}
void HunYinQiPanel::refreshMonitor() {
    master->refresh();
    for (auto [btn, on] : std::initializer_list<std::pair<juce::TextButton *, bool>>{
             {&loop, monitor.loop}, {&before, !monitor.after}, {&after, monitor.after}, {&yinLiangPiPei, monitor.yinLiangPiPei}})
        btn->setToggleState(on, juce::dontSendNotification);
    scheduleReferenceMatch();
    repaint();
}
MonitorSettings HunYinQiPanel::listening() const {
    auto result = monitor;
    result.ref = monitor.ref && (realReference || refMatched);
    if (realReference) result.refGain = 1;
    return result;
}
void HunYinQiPanel::scheduleReferenceMatch() {
    if (monitor.ref && !realReference) {
        ++refRevision;
        refDue = juce::Time::getMillisecondCounterHiRes() + 180;
    }
}
void HunYinQiPanel::modify(String name, String key, var u) {
    auto group =
        std::find_if(review.tracks.begin(), review.tracks.end(), [&](auto &tr) { return tr.name == name; });
    if (group == review.tracks.end())
        return;
    if(key=="tiaoPingQi")editTiaoPingQi(draft,review,*group,u);
    else for (auto &tr : review.tracks) {
        if (tr.name != name && !(key == "hpf" && tr.sourceGroup == group->sourceGroup &&
                                 types()[group->classification.type].name != "Kick"))
            continue;
        auto entry = draft.getProperty(tr.name, {}).clone();
        if (!entry.getDynamicObject())
            entry = object();
        if (u.getDynamicObject())
            put(entry, key, u.clone());
        else
            entry.getDynamicObject()->removeProperty(key);
        put(draft, tr.name, entry);
    }
    refreshReview();
}
void HunYinQiPanel::setRemoved(const String &id, bool removed) {
    flushDesk();
    write(id, "removed", removed);
    for (auto &t : review.tracks)
        if (t.name == id) t.removed = removed;
    auto saved = desk.save();
    auto focus = desk.primary >= 0 ? desk.channels[desk.primary].id : String{};
    std::map<String, std::pair<bool, bool>> listening;
    for (auto &c : desk.channels)
        listening[c.id] = {c.mute, c.solo};
    HunYinQiDesk revised(review, saved);
    for (auto &c : revised.channels)
        if (auto i = listening.find(c.id); i != listening.end()) std::tie(c.mute, c.solo) = i->second;
    for (int i = 0; i < int(revised.channels.size()); ++i)
        if (revised.channels[i].id == focus) revised.select(i, false, false, false);
    revised.overview = std::move(desk.overview);
    desk = std::move(revised);
    buildStrips();
    sync(false);
    refreshReview();
}
void HunYinQiPanel::refreshReview() {
    flushDesk();
    reflectReview(review, reflected, draft);
    reflected = copyObject(draft);
    updateCards();
    for (auto &[index, strip] : strips)
        strip->refresh();
    if (ctx.live) {
        liveEdits = true;
        ctx.live(&review);
    }
    reviewDue = juce::Time::getMillisecondCounterHiRes() + 120;
}
void HunYinQiPanel::beginReview() {
    reviewDue = 0;
    std::map<String, var> data;
    for (auto &t : review.tracks)
        data[t.name] = t.data;
    auto build = [s = ctx.session, aliases = ctx.settings.aliases, state = copyObject(stateForSave()),
                  data = std::move(data)] { return qianzou::review(s, data, aliases, state); };
    pendingReview = background(std::move(build));
}
void HunYinQiPanel::installReview(Review rebuilt) {
    auto saved = desk.save();
    String focus = desk.primary >= 0 ? desk.channels[desk.primary].id : String{};
    review = std::move(rebuilt);
    auto stored=draft["hunYinQi"]["channels"];if(auto* values=stored.getDynamicObject()){
        auto entries=saved["channels"];for(auto& p:values->getProperties())if(!entries.hasProperty(p.name))put(entries,p.name,p.value);}
    HunYinQiDesk revised(review, saved);
    std::map<String, const HunYinQiChannel *> oldChannels;
    for (auto &channel : desk.channels) oldChannels.emplace(channel.id, &channel);
    for (int i = 0; i < (int)revised.channels.size(); ++i) {
        auto &c = revised.channels[i];
        if (auto it = oldChannels.find(c.id); it != oldChannels.end()) {
            c.mute = it->second->mute;
            c.solo = it->second->solo;
        }
        if (c.id == focus)
            revised.select(i, false, false, false);
    }
    revised.overview = std::move(desk.overview);
    desk = std::move(revised);
    put(draft, "hunYinQi", desk.save());
    if (ctx.live) {
        liveEdits = true;
        ctx.live(&review);
    }
    buildStrips();
    sync();
    request();
}
void HunYinQiPanel::request() {
    if (generation > 0)
        needsProposal = false;
    ++jobs->generation;
    preparationError.clear();
    inform(cuHun?"Loading rendered tracks…"_js:"Preparing AFTER…"_js);
}
bool HunYinQiPanel::filling() const {
    return preparationError.isEmpty() && section && (published != generation || !section->complete());
}
void HunYinQiPanel::Jobs::publish(unsigned version, std::shared_ptr<const HunYinQiSection> next) {
    std::lock_guard guard(updatesMutex);
    if (version != generation) return;
    pendingVersion = version;
    pendingSection.swap(next);
}
bool HunYinQiPanel::Jobs::take(unsigned version, std::shared_ptr<const HunYinQiSection> &current) {
    std::unique_lock guard(updatesMutex, std::try_to_lock);
    if (!guard || pendingVersion != version) return false;
    // Give the previous snapshot back to the producer for disposal outside the lock.
    current.swap(pendingSection);
    pendingVersion.reset();
    return true;
}
void HunYinQiPanel::startOverview() {
    overviewDeferred = false;
    overviewWork = background([jobs = jobs, r = review, s = ctx.session] {
        return songOverview(s, r, [&jobs] { return jobs->stopping.load(); });
    });
}
void HunYinQiPanel::startPrepare() {
    auto version = generation.load();
    launched = version;
    reportedChannels = jobs->channelsPrepared = 0;
    auto rate = mixSampleRate(review);
    if (desk.channels.empty() || desk.stretch.length <= 0) {
        initial = false;
        section.reset();
        player.stop();
        inform("Choose channels in the main table.");
        cancel.setVisible(false);
        return;
    }
    preparation = background([jobs = jobs, version, r = review, d = desk, s = ctx.session, prefs = ctx.settings,
                              rate, rough = cuHun, dir = ctx.rendered, manifest = manifest] {
        auto publish = [&jobs, version](auto result) { jobs->publish(version, std::move(result)); };
        auto cancel = [&jobs, version] { return jobs->stopping || version != jobs->generation; };
        if (rough)
            prepareCuHunSection(dir, manifest, publish, cancel, {}, d.reference, &prefs);
        else
            prepareSection(
                s, r, d, prefs, rate, d.stretch, publish, cancel, {},
                [&jobs](int count) { jobs->channelsPrepared += count; }, true,
                [&jobs] {
                    auto names = jobs->preferred.load();
                    return names ? *names : StringArray{};
                });
    });
}
void HunYinQiPanel::timerCallback() {
    double now = juce::Time::getMillisecondCounterHiRes();
    auto measure = juce::ScopeGuard{[this, now, preparing = initial || filling()] {
        if (preparing)
            longestPreparationTickMs = std::max(longestPreparationTickMs, juce::Time::getMillisecondCounterHiRes() - now);
    }};
    player.tick(lastTick ? (now - lastTick) / 1000. : .04, ctx.settings.vuMs);
    lastTick = now;
    if (renderedDesk.valid()) {
        if (renderedDesk.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        try {
            std::tie(manifest, review, desk) = renderedDesk.get();
            openedMix = cuHunState(desk);
            diskManifest = manifest;
            if (!diskManifest.hasProperty("projectTimeline"))
                diskManifest = juce::JSON::parse(ctx.rendered.getChildFile("Report/report.json"));
            ctx.settings.panLaw = manifest.getProperty("panLaw", ctx.settings.panLaw);
            ctx.session.trackRoot = ctx.rendered;
            ctx.session.references.clear();
            if (auto file = manifest["referencePath"].toString(); file.isNotEmpty())
                ctx.session.references.add(file);
            buildStrips();
            sync(false);
        } catch (const std::exception &e) {
            initial = false;
            launched = generation;
            preparationError = String::fromUTF8(e.what());
            inform(preparationError);
        }
    }
    if (overviewWork.valid() && overviewWork.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try {
            desk.overview = overviewWork.get();
            if (needsProposal) {
                auto stretch = proposeStretch(desk.overview, desk.duration, desk.grid);
                if (stretch.start != desk.stretch.start || stretch.length != desk.stretch.length) {
                    desk.stretch = stretch;
                    request();
                }
            }
            overview->repaint();
        } catch (const std::exception &err) {
            inform(String::fromUTF8(err.what()));
        }
        needsProposal = false;
    }
    if (pendingReview.valid() && pendingReview.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try {
            auto result = pendingReview.get();
            if (!reviewDue) installReview(std::move(result));
        } catch (const std::exception &e) {
            preparationError = String::fromUTF8(e.what());
            inform(preparationError);
        }
    }
    if (reviewDue && now >= reviewDue && !pendingReview.valid()) beginReview();
    auto prepared = jobs->channelsPrepared.load();
    if (launched == generation && prepared != reportedChannels) {
        reportedChannels = prepared;
        inform(TRANS("Preparing the mixer") + "  " + String(prepared) + " / " + String(desk.channels.size()));
    }
    auto version = generation.load();
    bool samePreparation = published == version;
    bool newSection = jobs->take(version, section);
    if (newSection) {
        auto start = juce::Time::getMillisecondCounterHiRes();
        published = version;
        if (auto *t = track(desk.primary); t && enabled(t->plan["kuanDu"]))
            if (auto change = section->monoChanges.find(t->name); change != section->monoChanges.end())
                for (auto *c : cards)
                    if (c->getName() == "kuanDu") c->kuanDuReading(change->second);
        bool playable = section->canStart(cuHun || desk.started);
        bool complete = section->complete();
        if(cuHun && !section->renderedOverview.empty())desk.overview=section->renderedOverview;
        if (complete) {
            bool needs = !desk.started || std::any_of(desk.channels.begin(), desk.channels.end(),
                                                      [](auto &c) { return c.needsStart; });
            if (needs && !cuHun) {
                desk.startFaders(section->levels);
                put(draft, "hunYinQi", desk.save());
                pendingDesk = false;
                savedMutes.clear();
            }
            inform(section->xiaoGuoQiChuanJieNotice.isNotEmpty()?section->xiaoGuoQiChuanJieNotice:cuHun?"Rendered audio":section->referenceInfo.isNotEmpty()?section->referenceInfo:String("This session"));
        }
        if (initial && playable) { initial = false; repaint(); }
        if (samePreparation && section->preparingAfter) {
            player.updateMatches(section);
            master->refreshReference();
            scheduleReferenceMatch();
        } else
            sync(false);
        longestPublicationMs = std::max(longestPublicationMs, juce::Time::getMillisecondCounterHiRes() - start);
    }
    if (preparation.valid() && preparation.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try {
            preparation.get();
        } catch (const std::exception &e) {
            if (launched == generation) {
                initial = false;
                preparationError = String::fromUTF8(e.what());
                inform(preparationError);
            }
        }
    }
    if (!preparation.valid() && launched != generation && !(initial && needsProposal && overviewWork.valid()))
        startPrepare();
    // A saved stretch can start playback without a full-song scan.
    if (overviewDeferred && (!preparation.valid() || (section && !section->processed.empty())))
        startOverview();
    openingFraction = prepared > 0 && !desk.channels.empty() ? std::min(.99, double(prepared) / desk.channels.size()) : -1.;
    openingBar.setVisible(initial);
    cancel.setVisible(initial);
    accept.setEnabled(!initial);
    addMarker.setEnabled(!initial);
    if (cuHun) sendDesk.setEnabled(!initial && (manifest["project"].toString().isNotEmpty() ||
                                                manifest["writtenProjects"].size() > 0));
    progressDot.setVisible(!initial && filling());
    progressDot.setColour(juce::Label::textColourId, ctx.style.red);
    progressDot.setAlpha((float)(.65 + .35 * std::sin(lastTick / 190.)));
    play.setEnabled(section && !initial && preparationError.isEmpty());
    play.setButtonText((player.playing() ? "■  "_js : "▶  "_js) + timeLabel(player.position()));
    workTick();
    if (section && section->pages && section->pages->failed()) {
        player.stop();
        preparationError = "Cannot read mixer playback cache";
        inform(preparationError);
    }
    if (lastStripX != viewport.getViewPositionX()) layoutStrips();
    if (player.playing()) meterDecayUntil = now + 2000;
    if (now < meterDecayUntil || newSection) {
        master->repaint();
        overview->repaint();
        if (!imageBox.isEmpty()) repaint(imageBox);
        for (auto &[index, strip] : strips)
            strip->repaint();
    }
}
void HunYinQiPanel::togglePlay() {
    if (player.playing())
        player.stop();
    else if (section && !initial && preparationError.isEmpty()) {
        auto ok = player.play();
        if (ok.failed())
            inform(ok.getErrorMessage());
    }
}
bool HunYinQiPanel::keyPressed(const juce::KeyPress &k) {
    if (initial)
        return false;
    if (rename && rename->hasKeyboardFocus(true))
        return false;
    if (k == juce::KeyPress::spaceKey) {
        togglePlay();
        return true;
    }
    auto code = k.getKeyCode();
    if (code == 'M') {
        desk.addPart(overview->isMouseOver() ? overview->cursor : player.position());
        sync();
        return true;
    }
    if (code >= '1' && code <= '9' && code - '1' < (int)desk.parts.size()) {
        if(cuHun){player.seek(desk.parts[code-'1'].at);return true;}
        desk.stretch = desk.stretchAt(desk.parts[code - '1'].at);
        sync();
        request();
        return true;
    }
    if (k == juce::KeyPress::escapeKey && menu) {
        menu.reset();
        return true;
    }
    return false;
}
void HunYinQiPanel::layout(Rectangle<int> a) {
    auto header = Rectangle<int>(getWidth() - std::min(555, getWidth() * 2 / 3) - 18, 20,
                                 std::min(555, getWidth() * 2 / 3), 35);
    for (auto *btn : {&loop, &before, &after, &yinLiangPiPei, &play}) {
        if(!btn->isVisible())continue;
        int w = btn == &yinLiangPiPei ? 113 : btn == &play ? 104 : std::min(78, header.getWidth());
        btn->setBounds(header.removeFromLeft(w).reduced(2, 1));
    }
    if (cuHun) {
        addMarker.setBounds(header.removeFromLeft(110).reduced(2, 1));
        sendDesk.setBounds(header.reduced(2, 1));
    }
    overview->setBounds(a.removeFromTop(std::clamp(a.getHeight() / 7, 65, 120)));
    a.removeFromTop(7);
    auto lower = a.removeFromBottom(cuHun?0:std::clamp(a.getHeight() / 3, 110, 245));
    a.removeFromBottom(7);
    auto masterBox = a.removeFromRight(std::clamp(getWidth() / 6, 186, 296));
    master->setBounds(masterBox);
    viewport.setBounds(a.withTrimmedRight(6));
    stripSplit = cuHun ? cuHunRowBreak(desk.channels) : int(desk.channels.size());
    layoutStrips();
    curve = getWidth() >= 1080 ? lower.removeFromRight(std::clamp(getWidth() / 4, 214, 440)) : Rectangle<int>{};
    imageBox={};
    if(auto* t=track(desk.primary);t && t->fxCopy && t->stereoCopy && !cuHun)imageBox=lower.removeFromRight(lower.getWidth()/2).reduced(3);
    if (response) {
        response->setVisible(!curve.isEmpty());
        response->setBounds(curve);
    }
    curveSolo.setVisible(!curve.isEmpty() && desk.primary >= 0);
    curveSolo.setBounds(curve.reduced(6, 2).removeFromTop(21).removeFromRight(50));
    controls = lower;
    lower.removeFromTop(23);
    auto disabled = lower.removeFromBottom(24);
    int dw = disabled.getWidth() / std::max(1,bypass.size());
    for (auto *b : bypass)
        b->setBounds(disabled.removeFromLeft(dw).reduced(2));
    int visibleCards=0;for(auto* c:cards)if(c->isVisible())++visibleCards;
    if(auto* t=track(desk.primary);t && t->fxCopy){
        int w=lower.getWidth()/std::max(1,visibleCards);
        for(auto* c:cards)if(c->isVisible())c->setBounds(lower.removeFromLeft(w).reduced(2));
    }else{
    auto *selected = track(desk.primary);
    bool sidechain = selected && value(selected->plan["zaoYinMen"]).hasProperty("scRange");
    int zaoYinMenWidth = std::min(lower.getWidth() / 3, sidechain ? 440 : 350);
    int cw = (lower.getWidth() - zaoYinMenWidth) / std::max(1,visibleCards-1);
    for (auto *c : cards)
        if(c->isVisible())c->setBounds(lower.removeFromLeft(c->getName() == "zaoYinMen" ? zaoYinMenWidth : cw).reduced(2));
    }
    progressDot.setBounds(getWidth() - 19, getHeight() - 43, 18, 26);
    openingBar.setBounds(status.getBounds().withHeight(6).withY(status.getBottom() - 3).withTrimmedRight(110));
    cancel.setBounds(std::max(0, accept.getX() - 200), accept.getY(), 80, accept.getHeight());
    showFile.setBounds(std::max(0, getWidth() - 510), getHeight() - 45, 126, 27);
    if (menu)
        menu->setBounds(
            getLocalBounds()
                .reduced(20)
                .removeFromRight(std::min(getWidth() - 40, 480))
                .withSizeKeepingCentre(std::min(getWidth() - 40, 480), std::min(getHeight() - 50, 495)));
}

void HunYinQiPanel::layoutStrips() {
    int size = int(desk.channels.size());
    int columns = std::max({1, stripSplit, size - stripSplit});
    stripWidth = std::max(minStripWidth, std::clamp(viewport.getWidth() / columns, 87, 190));
    int x = viewport.getViewPositionX();
    int first = std::max(0, x / stripWidth - 1);
    int end = std::min(columns, 2 + (x + viewport.getWidth()) / stripWidth);
    std::erase_if(strips, [&](auto &entry) {
        int col = entry.first < stripSplit ? entry.first : entry.first - stripSplit;
        return col < first || col >= end || entry.first >= size;
    });
    for (int col = first; col < end; ++col) {
        for (int row = 0; row < (stripSplit < size ? 2 : 1); ++row) {
            if (!row && col >= stripSplit) continue;
            int i = row * stripSplit + col;
            if (i >= size || strips.contains(i)) continue;
            auto strip = std::make_unique<Strip>(*this, i);
            minStripWidth = std::max(minStripWidth, strip->minimumWidth());
            rack.addAndMakeVisible(*strip);
            strips.emplace(i, std::move(strip));
        }
    }
    stripWidth = std::max(stripWidth, minStripWidth);
    bool scrolling = stripWidth * columns > viewport.getWidth();
    rack.setSize(std::max(viewport.getWidth(), stripWidth * columns),
                 std::max(1, viewport.getHeight() - (scrolling ? viewport.getScrollBarThickness() : 0)));
    int h = rack.getHeight() / (size > stripSplit ? 2 : 1);
    for (auto &[i, strip] : strips) {
        bool second = i >= stripSplit;
        strip->setBounds((second ? i - stripSplit : i) * stripWidth, second ? h : 0, stripWidth, h);
    }
    player.setVisibleStrips(first, end, stripSplit);
    lastStripX = x;
    updatePriority();
}

void HunYinQiPanel::paint(Graphics &g) {
    EditorPanel::paint(g);
    auto *t = track(desk.primary);
    if (t && !cuHun)
        caption(g, t->output + "   ·   PROCESS"_js, controls.withHeight(21), ctx.style.ink, 14, true);
}
void HunYinQiPanel::paintStereo(Graphics& g){
    auto a=imageBox;auto& style=ctx.style;box(g,a,style);a.reduce(9,5);
    caption(g,"FX   /   Correlation",a.removeFromTop(24),style.ink,15,true);
    auto scope=a.removeFromRight(std::min(a.getWidth()/2,a.getHeight())).reduced(5).toFloat();
    g.setColour(style.line);g.drawEllipse(scope,1);auto centre=scope.getCentre();g.drawLine(scope.getX(),centre.y,scope.getRight(),centre.y);g.drawLine(centre.x,scope.getY(),centre.x,scope.getBottom());
    auto* t=track(desk.primary);if(!section||!t)return;
    double pos=std::max(section->stretch.start,player.position());const HunYinQiBlock* b=nullptr;
    int slot = -1;
    if (section->pages && section->ready) {
        auto offset = std::min(size_t((pos - section->stretch.start) * section->rate), section->ready - 1);
        b = section->pages->acquire(offset / section->pages->pageFrames, slot, !player.playing());
    } else {
        for (auto &block : section->blocks)
            if (pos >= block->start && pos < block->start + block->frames / block->rate) {
                b = block.get();
                break;
            }
        if (!b && !section->blocks.empty()) b = section->blocks.front().get();
    }
    if (!b || !b->frames) {
        if (section->pages) section->pages->release(slot);
        return;
    }
    double rate = b->rate;
    size_t from=std::min((size_t)std::max(0.,(pos-b->start)*b->rate),b->frames-1);
    auto slice=[&](const Audio& src){Audio out;for(auto& ch:src){auto start=std::min(from,ch.size());out.emplace_back(ch.begin()+start,ch.begin()+std::min(ch.size(),start+2048));}return out;};
    Audio copy,original;for(auto& stem:b->stems){if(stem.id==t->name)copy=slice(stem.after);if(stem.id==t->parent)original=slice(stem.after);}
    if (section->pages) section->pages->release(slot);
    auto image=stereoImage(copy,enabled(t->plan["kuanDu"])?&original:nullptr,rate);
    caption(g,String(image.correlation,2)+"     Playhead mono "+String(image.monoLoss,1)+" dB",a.removeFromBottom(25),style.muted,12);
    auto chart=a.toFloat().reduced(3);g.drawHorizontalLine((int)chart.getCentreY(),chart.getX(),chart.getRight());
    float step=chart.getWidth()/20;for(int i=0;i<(int)image.bands.size();++i){double y=image.bands[i];g.setColour(y>=0?style.accent:style.amber);float h=(float)(y*chart.getHeight()*.48);g.fillRect(chart.getX()+i*step,chart.getCentreY()-std::max(0.f,h),std::max(1.f,step-2),std::max(1.f,std::abs(h)));}
    double scale=.001;for(size_t i=0;i<image.x.size();++i)scale=std::max(scale,std::hypot(image.x[i],image.y[i]));
    g.setColour(style.accent);for(size_t i=0;i<image.x.size();++i)g.fillEllipse(centre.x+(float)(image.x[i]/scale)*scope.getWidth()*.46f,centre.y-(float)(image.y[i]/scale)*scope.getHeight()*.46f,2,2);
}
void HunYinQiPanel::paintOverChildren(Graphics &g) {
    if(!imageBox.isEmpty())paintStereo(g);
    if(section && section->xiaoGuoQiChuanJieNotice.isNotEmpty()){
        auto a=getLocalBounds().reduced(20,6).removeFromTop(28);g.setColour(ctx.style.panel);g.fillRect(a);
        caption(g,section->xiaoGuoQiChuanJieNotice,a,ctx.style.red,14,true,Justification::centred);}

}
void HunYinQiPanel::nameAt(Rectangle<int> bounds, String text, std::function<void(String)> done) {
    rename = std::make_unique<juce::TextEditor>();
    addAndMakeVisible(*rename);
    rename->setBounds(bounds);
    rename->setText(text, false);
    rename->selectAll();
    rename->grabKeyboardFocus();
    auto self = SafePointer<HunYinQiPanel>(this);
    rename->onReturnKey = [self, done] {
        if (self) {
            auto value = self->rename->getText().trim();
            juce::MessageManager::callAsync([self, value, done] {
                if (self) {
                    self->rename.reset();
                    done(value);
                }
            });
        }
    };
    rename->onEscapeKey = [self] {
        juce::MessageManager::callAsync([self] {
            if (self)
                self->rename.reset();
        });
    };
}
void HunYinQiPanel::trackMenu(int i) {
    auto *t = track(i);
    if (!t)
        return;
    auto self = SafePointer<HunYinQiPanel>(this);
    juce::PopupMenu m;
    auto renameTape = [self, i] {
        if (self && self->strips.contains(i)) self->strips[i]->renameTape();
    };
    if (cuHun) {
        m.addItem("Rename…"_js, renameTape);
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(strips[i].get()));
        return;
    }
    for(bool fx:{false,true})for(bool stereo:{true,false})m.addItem(String(fx?"FX ":"Duplicate ")+(stereo?"stereo":"mono"),[self,i,fx,stereo]{
        if(!self)return;auto* t=self->track(i);if(!t)return;auto saved=self->desk.save();put(self->draft,"hunYinQi",saved);
        self->review.mix=saved;addCopy(self->draft,self->review,*t,fx,stereo);self->refreshReview();
    });
    m.addItem(t->parent.isEmpty()?"Remove track":"Remove this copy",[self,key=t->name]{if(self){self->setRemoved(key,true);}});
    juce::PopupMenu restore;
    for(auto& tr:review.tracks)if(tr.removed)restore.addItem(tr.copyTag.isEmpty()?tr.name:tr.output,[self,key=tr.name]{if(self){self->setRemoved(key,false);}});
    if(restore.getNumItems())m.addSubMenu("Restore removed track",restore);
    m.addSeparator();
    m.addItem("Rename…"_js, renameTape);
    m.addSubMenu("Change type", typeMenu(t->classification, [self, id=t->sourceName()](int type, String version) {
                     if (!self) return;
                     for (auto &track : self->review.tracks)
                         if (track.name == id) {
                             setTrackType(self->draft, track, type, version);
                             self->refreshReview();
                             break;
                         }
                 }));
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(strips.at(i).get()).withMousePosition());
}
void HunYinQiPanel::quChuJingYinDetails(Page page) {
    auto *t = track(desk.primary);
    if (!t)
        return;
    auto c = ctx;
    c.review = review;
    c.state = copyObject(stateForSave());
    c.selected = t->name;
    c.commit = [self = SafePointer<HunYinQiPanel>(this),page](const var &base, const var &edited) {
        if (!self)
            return false;
        if (!sameDecision(base["dengHuaQiSource"], edited["dengHuaQiSource"]))
            put(self->draft, "dengHuaQiSource", edited["dengHuaQiSource"].clone());
        std::map<String, var> previous;
        if (auto *root = base.getDynamicObject())
            for (auto &p : root->getProperties())
                previous.emplace(p.name.toString(), p.value);
        if (auto *root = edited.getDynamicObject())
            for (auto &p : root->getProperties()) {
                auto name = p.name.toString();
                auto &prior = previous[name];
                if (sameDecision(prior, p.value)) continue;
                for (auto key : {"quChuJingYin", "duiQi", "hpf", "lpf", "dengHuaQi", "xiaoFengQi", "tiaoPingQi",
                                 "xiaoGuoQiChuanJie", "kuanDu"})
                    if (!sameDecision(p.value[key], prior[key])) self->modify(name, key, p.value[key]);
            }
        return true;
    };
    auto content = makeEditor(c, page);
    content->setLookAndFeel(&ctx.style);
    quChuJingYinEditor = std::make_unique<EditorWindow>(std::move(content), ctx.settings, page,
                                                 [self = SafePointer<HunYinQiPanel>(this)] {
                                                     if (self)
                                                         self->quChuJingYinEditor.reset();
                                                 });
}
void HunYinQiPanel::chooseRef() {
    chooser = std::make_unique<juce::FileChooser>(displayText("Choose reference mix"), ctx.session.trackRoot,
                                                  "*.wav;*.flac;*.aif;*.aiff;*.mp3;*.ogg");
    auto self = SafePointer<HunYinQiPanel>(this);
    chooser->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [self](const auto &fc) {
            if (!self || !fc.getResult().existsAsFile())
                return;
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(fc.getResult()));
            if (!reader) {
                self->inform("Cannot decode reference");
                return;
            }
            self->desk.reference = fc.getResult().getFullPathName();self->referenceEdited=true;
            self->monitor.ref = true;
            self->refMatched = false;
            self->sync();
            self->request();
        });
}
void HunYinQiPanel::refMenu() {
    juce::PopupMenu menu;
    auto self = SafePointer<HunYinQiPanel>(this);
    menu.addItem("Hear reference at original level",true,realReference,[self]{
        if(self){self->realReference=!self->realReference;++self->refRevision;self->sync(false);}
    });
    menu.addItem("Choose reference…"_js, [self] {
        if (self)
            self->chooseRef();
    });
    menu.addItem("Session reference", [self] {
        if (self) {
            self->desk.reference.clear();self->referenceEdited=true;
            self->refMatched = false;
            self->sync();
            self->request();
        }
    });
    menu.addItem("Remove reference", [self] {
        if (self) {
            self->desk.reference = "-";self->referenceEdited=true;
            self->monitor.ref = false;
            self->sync();
            self->request();
        }
    });
    menu.showMenuAsync(juce::PopupMenu::Options().withMousePosition());
}
} // namespace qianzou::ui
