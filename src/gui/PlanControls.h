#pragma once
#include "Style.h"
#include "core/Music.h"
#include "core/XiaoGuoQiChuanJie.h"
#include "core/DengHuaQi.h"
#include "core/TiaoPingQi.h"
#include <algorithm>
#include <cmath>
#include <functional>

namespace qianzou::ui {
inline String processKey(int id) {
    switch (id) {
    case dc: return "dc";
    case hum: return "hum";
    case polarity: return "invertTrack";
    case tiaoPingQi: return "tiaoPingQi";
    case chain:return "xiaoGuoQiChuanJie";
    case dengHuaQi: return "dengHuaQi";
    case xiaoFengQi: return "xiaoFengQi";
    case duiQi:
        return "duiQi";
    case gain:
        return "gain";
    case hpf:
        return "hpf";
    case lpf:
        return "lpf";
    case zaoYinMen:
        return "zaoYinMen";
    case quChuJingYin:
        return "quChuJingYin";
    default:
        return {};
    }
}
inline bool hasColumnEditor(int id) {
    return id == dengHuaQi || id == quChuJingYin || id == xiaoFengQi || id == tiaoPingQi ||
           id == duiQi || id == chain || id == output;
}
enum class ProcessState { unavailable, off, applied, edited };
inline ProcessState processState(const Track &t, int id) {
    auto key = processKey(id);
    if (key.isEmpty() || (t.fxCopy && id != chain) || (t.parent.isNotEmpty() && id == duiQi))
        return ProcessState::unavailable;
    auto op = t.plan[juce::Identifier(key)], v = value(op);
    if (!op.isObject()) return ProcessState::unavailable;
    bool applicable = enabled(op) || (bool)v["offered"];
    if (id == dc) applicable = warningOf(t, "DC") || (t.parent.isNotEmpty() && (bool)v["offered"]);
    if (id == hum) applicable = (int)v["hz"] > 0;
    if (id == chain) applicable = v["plugins"].size() > 0;
    if (id == quChuJingYin && t.joinedTo.isNotEmpty()) applicable = false;
    if (!applicable) return ProcessState::unavailable;
    if (!enabled(op)) return ProcessState::off;
    if (auto *user = op["user"].getDynamicObject())
        for (auto &p : user->getProperties()) {
            auto proposed = op["proposed"][p.name], actual = v[p.name];
            bool numeric = (proposed.isInt() || proposed.isDouble() || proposed.isInt64()) &&
                           (actual.isInt() || actual.isDouble() || actual.isInt64());
            if (p.name != juce::Identifier("enabled") &&
                !(numeric ? (double)proposed == (double)actual : sameDecision(proposed, actual)))
                return ProcessState::edited;
        }
    return ProcessState::applied;
}
inline String levelUnit(const Track &t) {
    auto mode = value(t.plan["gain"])["measure"].toString();
    return mode == "LUFS" ? "LUFS" : mode == "PEAK" ? "TP" : "RMS";
}
inline double measuredLevel(const Track &t) {
    auto unit = levelUnit(t);
    return t.data[unit == "LUFS" ? "lufs" : unit == "TP" ? "truePeak" : "rms"];
}
inline double estimatedGain(const Track &t, double maxBoost) {
    auto op = t.plan["gain"], v = value(op);
    auto mode = v["measure"].toString();
    double ceiling = (double)v["ceiling"] - (double)t.data["truePeak"];
    if (!enabled(op) || mode == "Off")
        return std::min(0., ceiling);
    double measured = t.data[mode == "LUFS" ? "lufs" : mode == "PEAK" ? "truePeak" : "rms"];
    return measured <= silenceDb ? 0. : std::min({maxBoost, (double)v["target"] - measured, ceiling});
}
inline double estimatedOutput(const Track &t, double maxBoost) {
    auto mode = value(t.plan["gain"])["measure"].toString();
    return (double)t.data[mode == "LUFS"   ? "lufs"
                          : mode == "PEAK" ? "truePeak"
                                           : "rms"] +
           estimatedGain(t, maxBoost);
}
struct OutReading {
    double level;
    String reason;
};
inline OutReading outReading(const Track &t, const Review &review, double maxBoost) {
    auto op = t.plan["gain"], v = value(op);
    double measured = measuredLevel(t), ceiling = double(v["ceiling"]) - double(t.data["truePeak"]);
    double target = v["target"];
    if (!enabled(op) || v["measure"] == "Off") return {estimatedOutput(t, maxBoost), {}};
    auto fx = t.plan["xiaoGuoQiChuanJie"];
    if (enabled(fx) && value(fx)["plugins"].size()) return {target, {}};
    double gain = std::min(maxBoost, target - measured);
    auto link = gainLink(t);
    bool shared = false;
    if (link.isNotEmpty()) {
        bool first = true;
        for (const auto &mic : review.tracks) {
            if (!mic.enabled || mic.removed || mic.joinedTo.isNotEmpty() || mic.sourceGroup != t.sourceGroup || gainLink(mic) != link)
                continue;
            double limit = double(value(mic.plan["gain"])["ceiling"]) - double(mic.data["truePeak"]);
            double reference = first ? estimatedGain(mic, maxBoost) : std::min(gain, limit);
            if (mic.name != t.name && reference < gain) shared = true;
            gain = reference;
            first = false;
        }
    }
    double out = measured <= silenceDb ? silenceDb : measured + std::min(gain, ceiling);
    String reason;
    if (out < target - .05)
        reason = measured <= silenceDb ? "No measurable signal" : ceiling <= gain ? "Limited by the peak ceiling"
                     : shared ? "Shared gain of the source microphones" : "Limited by maximum boost";
    return {out, reason};
}

inline bool editedFx(const var &op) {
    if (auto *u = op["user"].getDynamicObject())
        for (auto &p : u->getProperties())
            if (p.name != juce::Identifier("preset") && p.name != juce::Identifier("enabled"))
                return true;
    return false;
}
inline String opText(const String &key, const var &op, const Track &t, double maxBoost) {
    auto v = value(op);
    if(t.parent.isNotEmpty() && key=="duiQi")return "= v1";
    if(t.fxCopy && key!="xiaoGuoQiChuanJie")return dash;
    if(key=="xiaoGuoQiChuanJie")return v["plugins"].size()?v["name"].toString()+(editedFx(op)?" (edited)":""):dash;
    if (key == "dengHuaQi") return String(juce::roundToInt((double)v["tone"]))+" %";
    if (key == "xiaoFengQi") return unitLabel(v["shave"]," dB");
    if (key == "duiQi") return duiQiLabel(op);
    if (key == "gain")
        return String(estimatedGain(t, maxBoost), 1) + " dB";
    if (key == "zaoYinMen")
        return unitLabel(0. - double(v["range"]), " dB") + ((bool)v["sc"] ? " · SC"_js : String{});
    if (key == "quChuJingYin")
        return t.stripClips == -2 ? displayText("Unavailable") : t.stripClips < 0 ? "…"_js
            : displayMessage(t.stripClips == 1 ? "{0} clip" : "{0} clips", {String(t.stripClips)});
    if (key == "invertTrack") return "Ø"_js;
    if (key == "dc") return "DC";
    if (key == "tiaoPingQi") return (double)op["movement"] < .05 ? String("0 dB") : "±"_js + String((double)op["movement"], 1) + " dB";
    return unitLabel(v["hz"], " Hz");
}
class ProposalKnob final : public juce::Slider {
  public:
    ProposalKnob(Style &s, String caption, double min, double max, double step, double proposal, double current,
                 String unit)
        : style(s), text(caption), suggested(std::clamp(proposal, min, max)) {
        setName(text);
        setSliderStyle(RotaryVerticalDrag);
        setTextBoxStyle(TextBoxBelow, false, 66, 16);
        setRange(min, max, step);
        if (max > 1000 && min > 0)
            setSkewFactorFromMidPoint(std::sqrt(min * max));
        setDoubleClickReturnValue(true, suggested);
        setValue(current, juce::dontSendNotification);
        getProperties().set("proposalKnob", true);
        textFromValueFunction = [unit](double x) { return displayText(unitLabel(x, unit)); };
        valueFromTextFunction = [](String s){return (activeLanguage()=="es"?s.replaceCharacter(',', '.'):s).getDoubleValue();};
        updateText();
        setTooltip(text + " · Proposal "_js + unitLabel(suggested, unit));
    }
    void mouseWheelMove(const juce::MouseEvent &, const juce::MouseWheelDetails &wheel) override {
        auto delta = wheel.deltaY != 0 ? wheel.deltaY : wheel.deltaX;
        if (delta != 0)
            setValue(getValue() + std::copysign(getInterval(), delta), juce::sendNotificationSync);
    }
    void mouseDown(const juce::MouseEvent &e) override {
        setMouseDragSensitivity(e.mods.isCtrlDown() ? 1200 : 180);
        Slider::mouseDown(e);
    }
    void paint(Graphics &g) override {
        Slider::paint(g);
        auto a = getLookAndFeel().getSliderLayout(*this).sliderBounds.toFloat();
        if (a.getHeight() < 5)
            return;
        auto rotation = getRotaryParameters();
        double angle = std::lerp((double)rotation.startAngleRadians, (double)rotation.endAngleRadians,
                                 valueToProportionOfLength(suggested));
        float r = std::max(2.f, std::min(a.getWidth(), a.getHeight()) * .38f);
        auto centre = a.getCentre().getPointOnCircumference(r, (float)angle);
        g.setColour(style.accent);
        g.fillEllipse(centre.x - 2, centre.y - 2, 4, 4);
    }
    String text;

  private:
    Style &style;
    double suggested;
};
class SlopeButton final : public juce::TextButton {
  public:
    StringArray values;
    std::function<void(int)> select;
    int index = 0;
    SlopeButton() {
        setName("Filter slope");
        onClick = [this] { step(1); };
    }
    void step(int n) {
        if (select && !values.isEmpty())
            select((index + n + values.size()) % values.size());
    }
    void mouseWheelMove(const juce::MouseEvent &, const juce::MouseWheelDetails &w) override {
        if (w.deltaY != 0)
            step(w.deltaY > 0 ? 1 : -1);
    }
    void mouseDown(const juce::MouseEvent &e) override {
        if (!e.mods.isPopupMenu()) {
            TextButton::mouseDown(e);
            return;
        }
        juce::PopupMenu menu;
        for (int i = 0; i < values.size(); ++i)
            menu.addItem(i + 1, values[i], true, i == index);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),
                           [self = SafePointer<SlopeButton>(this)](int id) {
                               if (self && id && self->select)
                                   self->select(id - 1);
                           });
    }
};
class ProcessCard final : public juce::Component {
  public:
    using Change = std::function<void(String, var)>;
    ProcessCard(Style &s, String k, bool expanded = false) : style(s), key(k), full(expanded) {
        setName(k);
        for (juce::Button *b : {&power, &reset, &more})
            addAndMakeVisible(b);
        power.setButtonText(key == "gain" ? String("LEVEL") : stageName(key).toUpperCase());
        reset.setButtonText("↺"_js);
        reset.setTooltip("Restore proposal");
        reset.onClick = [this] {
            if (!change) return;
            if (key == "xiaoGuoQiChuanJie" && editedFx(op) && value(op)["preset"].toString().isNotEmpty()) {
                auto named = object();
                put(named, "preset", value(op)["preset"]);
                change(key, named);
            } else change(key, {});
        };
        power.onClick = [this] { set("enabled", !enabled(op)); };
        more.setButtonText("···"_js);
        more.setVisible(StringArray{"quChuJingYin","duiQi","lpf","hpf","dengHuaQi","xiaoFengQi","tiaoPingQi","xiaoGuoQiChuanJie"}.contains(key));
        more.onClick = [this] {
            if (details)
                details();
        };
    }
    void kuanDuReading(double mono) {
        if (key == "kuanDu") power.setButtonText(displayMessage("Width · Track mono {0} dB"_js,
                                                                {displayText(String(mono, 1))}));
    }
    void hideDetails(){more.setVisible(false);}
    StringArray xiaoGuoQiChuanJieChoices;
    Change change;
    std::function<void()> details;
    void show(const var &operation) {
        auto nextSignature = juce::JSON::toString(operation, true);
        if (nextSignature == signature) return;
        signature = std::move(nextSignature);
        op = operation;
        invert.setVisible(false);
        switches.clear();
        knobs.clear();
        choices.clear();
        auto v = value(op);
        power.setToggleState(enabled(op), juce::dontSendNotification);
        if(key=="dengHuaQi")power.setEnabled((bool)v["offered"]);
        power.setTooltip(op["reason"].toString());
        if (key == "hpf" || key == "lpf") {
            knob("hz", "Freq", key == "hpf" ? 10 : 100, key == "hpf" ? 1200 : 22000, 1, " Hz");
            for (auto *button : {&user, &optionA, &optionB}) {
                addAndMakeVisible(button);
                auto label = button->getButtonText();
                button->setToggleState(v["option"].toString() == label, juce::dontSendNotification);
                button->setTooltip(op["reason"].toString());
                button->onClick = [this, label] {
                    String pick = label;
                    if (value(op)["option"].toString() == label && lastOption.isNotEmpty())
                        pick = lastOption;
                    lastOption = value(op)["option"].toString();
                    set("option", pick);
                };
            }
            addAndMakeVisible(slope);
            slope.values = key == "hpf" ? StringArray{"Auto", "12", "18", "24", "48"}
                                        : StringArray{"Auto", "12", "24", "36", "48"};
            slope.index = std::max(0, slope.values.indexOf(String(juce::roundToInt((double)v["slope"]))));
            slope.setButtonText(slope.values[slope.index] + " dB/oct");
            slope.setTooltip("Filter slope. Click or scroll to change, right-click for the list.");
            slope.select = [this](int i) { set("slope", slope.values[i].getIntValue()); };
            if (full && key == "hpf") {
                choice("phase", {"Auto", "Zero", "Min"});
                choice("mode", {"Auto", "Always", "Fixed", "Never"});
            }
        } else if(key=="quLouYin"){
            power.setButtonText("Bleed reduction");
            power.setEnabled(v["sessionOn"] && v["offered"]);
            knob("amount","Amount",0,100,1," %");
            auto before=(double)v["beforeDb"];
            double left=enabled(op)?1.-.86*(double)v["amount"]/100.:1.;
            auto* reading=switches.add(new juce::TextButton(before<=silenceDb?dash:
                 dbLabel(before)+" → "_js+dbLabel(before+powerDb(left*left))+" dBFS"));
            reading->setTooltip(TRANS("Estimated bleed before and after"));
            reading->setWantsKeyboardFocus(false);addAndMakeVisible(reading);
        } else if(key=="xiaoGuoQiChuanJie"){
            power.setButtonText(editedFx(op) ? "FX chain (edited)" : "FX chain");
            knob("mix","Mix",0,100,1," %");knob("gainIn","Gain in",-36,24,.1," dB");
            if(full && !xiaoGuoQiChuanJieChoices.isEmpty())choice("preset",xiaoGuoQiChuanJieChoices);
            auto macros = v["macros"];
            for(int i = 0; i < std::min(6, macros.size()); ++i) {
                auto id = "macro" + String(i + 1);
                if (i < 4) knob(id, "M" + String(i + 1), 0, 1, .01, "");
                else {
                    auto* sw = switches.add(new juce::TextButton("Switch " + String(i - 3)));
                    addAndMakeVisible(sw);
                    sw->setClickingTogglesState(true);
                    sw->setToggleState((double)v.getProperty(id, macros[i]["value"]) >= .5, juce::dontSendNotification);
                    sw->onClick = [this, sw, id] { set(id, sw->getToggleState() ? 1. : 0.); };
                }
            }
            if (full)
                for (int i = 0; i < std::min(2,v["bands"].size()); ++i)
                    knob("bandDb" + String(i + 1), "Band " + String(i + 1), -18, 18, .5, " dB");
        } else if(key=="kuanDu"){
            choice("mode",{"Diffuse","Haas","Chorus"});knob("amount","Width",0,100,1," %");
            knob("low","Low cut",20,1000,1," Hz");knob("high","High cut",1000,20000,1," Hz");
            knob("delay","Delay",2,45,1," ms");
            if(v["mode"].toString()=="Chorus"){knob("rate","Rate",.1,2,.05," Hz");knob("depth","Depth",1,8,.1," ct");knob("voices","Voices",1,3,1,"");}
            if(v["mode"].toString()=="Diffuse")knob("variation","Variation",1,8,1,"");
        } else if (key == "dengHuaQi") {
            knob("tone", "Tone", 0, 150, 1, " %");
            for (auto k : {"low", "mid", "high"})
                knob(k, String(k).substring(0, 1).toUpperCase() + String(k).substring(1), -15, 15, .1, " dB");
            if (full)
                knob("fix", "Fix", 0, 150, 1, " %");
            if (full)
                knob("gongZhenYiZhiDb", "Resonance control", 0, 24, .1, " dB");
        } else if (key=="tiaoPingQi"){
            choice("preset",tiaoPingQiPresets());
        } else if (key == "xiaoFengQi") {
            knob("shave", "Shave", 0, 10, .1, " dB");
            choice("character", {"Soft", "Medium", "Hard", "Tube"});
            if (full)
                choice("peakMatch", {"Keep shaved peak", "Match input peak"});
        } else if (key == "duiQi") {
            if ((bool)v["vocal"]) {
                StringArray guides{"No guide"};
                if(auto *names=v["guides"].getArray())for(auto &n:*names)guides.add(n.toString());
                choice("guide",guides);
                knob("amount", "Amount", 0, 100, 1, "%");
                knob("tolerance", "Tolerance", 0, 160, 1, " ms");
            } else if ((bool)v["offered"]) {
                StringArray options{"USER", "AUTO"};
                for (auto k : {"A", "B", "C", "D"})
                    if (v["options"].hasProperty(k))
                        options.add(k);
                choice("option", options);
                addAndMakeVisible(invert);
                invert.setTooltip("Invert microphone polarity");
                invert.setToggleState(v["invert"], juce::dontSendNotification);
                invert.onClick = [this] { set("invert", !(bool)value(op)["invert"]); };
                if (!(bool)v["polarityOnly"])
                    knob("ms", "Shift", -100, 100, .01, " ms");
            }
        } else if (key == "zaoYinMen") {
            knob("threshold", "Threshold", -100, 0, .5, " dB");
            knob("range", "Range", 0, 90, 1, " dB");
            if (v.hasProperty("scRange")) {
                knob("scRange", "SC Range", 0, 90, 1, " dB");
                auto *sc = switches.add(new juce::TextButton("SC"));
                addAndMakeVisible(sc);
                sc->setClickingTogglesState(true);
                sc->setToggleState(v["sc"], juce::dontSendNotification);
                sc->setEnabled((bool)v["scAvailable"]);
                sc->onClick = [this, sc] { set("sc", sc->getToggleState()); };
            }
            knob("hold", "Hold", 0, 1500, 1, " ms");
            knob("release", "Release", 1, 2000, 1, " ms");
            if (full) {
                knob("attack", "Attack", .1, 100, .1, " ms");
                knob("lookahead", "Lookahead", 0, 50, .5, " ms");
                knob("hysteresis", "Hysteresis", 0, 18, .5, " dB");
                knob("detectHP", "Detect HPF", 10, 3000, 1, " Hz");
                knob("detectLP", "Detect LPF", 100, 22000, 1, " Hz");
                choice("ratio", {"Gate", "2", "3", "4", "6"});
            }
        } else if (key == "quChuJingYin") {
            choice("preset", quChuJingYinPresets());
        } else if (key == "gain") {
            knob("target", "Target", -48, 0, .5, " dB");
            knob("ceiling", "Ceiling", -24, 0, .1, " dBTP");
            choice("measure", {"RMS", "LUFS", "PEAK", "Off"});
        }
        resized();
        repaint();
    }
    void resized() override {
        auto a = getLocalBounds().reduced(4);
        auto header = a.removeFromTop(std::min(22, a.getHeight()));
        reset.setBounds(header.removeFromRight(24));
        if (key == "zaoYinMen" && !switches.isEmpty()) switches[0]->setBounds(header.removeFromRight(36));
        if (more.isVisible())
            more.setBounds(header.removeFromRight(25));
        power.setBounds(header);
        if (a.isEmpty())
            return;
        if (key == "hpf" || key == "lpf") {
            auto row = a.removeFromBottom(std::min(21, a.getHeight()));
            slope.setBounds(row.removeFromRight(row.getWidth() * 4 / 10));
            int w = row.getWidth() / 3;
            user.setBounds(row.removeFromLeft(w));
            optionA.setBounds(row.removeFromLeft(w));
            optionB.setBounds(row);
        }
        if (!switches.isEmpty() && key != "zaoYinMen") {
            auto row = a.removeFromBottom(std::min(20, a.getHeight()));
            auto w = row.getWidth() / switches.size();
            for (auto *button : switches) button->setBounds(row.removeFromLeft(w).reduced(1, 0));
        }
        if (!choices.isEmpty()) {
            auto line = a.removeFromBottom(std::min(21, a.getHeight()));
            if(invert.isVisible())invert.setBounds(line.removeFromRight(32));
            int w = line.getWidth() / choices.size();
            for (auto *c : choices)
                c->setBounds(line.removeFromLeft(w).reduced(1, 0));
        }
        // Keep a full row for the short inspector cards; tall mixer cards can wrap the value fields.
        int minColumns = a.getHeight() >= 100 ? 1 : 4;
        int cols = std::max(1, std::min(knobs.size(), std::max(minColumns, a.getWidth() / 62)));
        int rows = std::max(1, (knobs.size() + cols - 1) / cols);
        for (int i = 0; i < knobs.size(); ++i) {
            int x = i % cols, y = i / cols;
            auto box = Rectangle<int>::leftTopRightBottom(
                a.getX() + x * a.getWidth() / cols, a.getY() + y * a.getHeight() / rows,
                a.getX() + (x + 1) * a.getWidth() / cols, a.getY() + (y + 1) * a.getHeight() / rows);
            if (key == "zaoYinMen" && !full) {
                constexpr int dial = 84, label = 12, valueRow = 16;
                box = box.withSizeKeepingCentre(std::min(box.getWidth(), dial),
                                                std::min(box.getHeight(), label + dial + valueRow));
            }
            knobs[i]->setBounds(box.withTrimmedTop(12));
        }
    }
    void paint(Graphics &g) override {
        g.setColour(style.panel);
        g.fillRoundedRectangle(getLocalBounds().toFloat(), 4);
        g.setColour(style.line);
        g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(.5f), 4, 1);
        for (auto *k : knobs)
            caption(g, k->text, k->getBounds().translated(0, -12).withHeight(12), style.muted, 10, false,
                    Justification::centred);
    }

  private:
    Style &style;
    String key, signature;
    bool full;
    var op;
    juce::TextButton power, reset, more, user{"USER"}, optionA{"A"}, optionB{"B"};
    juce::TextButton invert{"Ø"_js};
    SlopeButton slope;
    String lastOption;
    juce::OwnedArray<juce::TextButton> switches;
    juce::OwnedArray<ProposalKnob> knobs;
    juce::OwnedArray<juce::ComboBox> choices;
    void set(const String &id, var v) {
        if (key == "dengHuaQi" && StringArray{"low", "mid", "high", "tone", "fix"}.contains(id))
            v = dengHuaQiParameter(id, (double)v);
        auto u = op["user"].clone();
        if (!u.isObject())
            u = object();
        if (key == "duiQi" && (id == "ms" || id == "invert")) {
            for (auto field : {"ms", "invert", "phaseHz", "reverse"})
                if (value(op)["option"].toString() != "USER" || !u.hasProperty(field))
                    put(u, field, value(op)[field]);
            put(u, "option", "USER");
            put(u, "enabled", true);
        }
        if(id=="guide")put(u,"enabled",v.toString().isNotEmpty());
        if(id=="preset" && key=="tiaoPingQi")overlayProperties(u,tiaoPingQiSettings(v.toString()));
        if (id == "preset" && key == "quChuJingYin") {
            auto defaults = quChuJingYinSettings(v.toString());
            overlayProperties(u, defaults);
        }
        if ((id == "hz" || id == "slope") && (key == "hpf" || key == "lpf"))
            put(u, "option", "USER");
        if (id == "option") {
            for (auto field : {"hz", "slope"}) {
                auto saved = juce::Identifier("custom" + String(field));
                if (v.toString() == "USER") {
                    if (u.hasProperty(saved))
                        put(u, field, u[saved]);
                } else if (u.hasProperty(field)) {
                    put(u, saved, u[field]);
                    u.getDynamicObject()->removeProperty(field);
                }
            }
        }
        if ((id == "threshold" && (double)v <= -100.) || v == op["proposed"][juce::Identifier(id)])
            u.getDynamicObject()->removeProperty(id);
        else
            put(u, id, v);
        if (!u.getDynamicObject()->getProperties().size())
            u = var{};
        if (change)
            change(key, u);
    }
    void knob(String id, String label, double min, double max, double step, String unit) {
        auto setting = [&](const var& v) -> double {
            var fallback = 0.;
            if (key == "xiaoGuoQiChuanJie" && (id.startsWith("macro") || id.startsWith("bandDb"))) {
                bool macro = id.startsWith("macro");
                auto entries = v[macro ? "macros" : "bands"];
                int i = id.getTrailingIntValue() - 1;
                if (juce::isPositiveAndBelow(i, entries.size()))
                    fallback = entries[i][macro ? "value" : "db"];
            }
            return v.getProperty(id, fallback);
        };
        auto *k = knobs.add(new ProposalKnob(style, label, min, max, step, setting(op["proposed"]),
                                              setting(value(op)), unit));
        addAndMakeVisible(k);
        k->onValueChange = [this, k, id] {
            if (!k->isMouseButtonDown())
                set(id, k->getValue());
        };
        k->onDragEnd = [this, k, id] { set(id, k->getValue()); };
        if (key == "duiQi" && String(id) == "ms") {
            k->textFromValueFunction = [](double x) { return displayText(String(x, 2) + " ms"); };
            k->updateText();
        }
        if (String(id) == "threshold") {
            k->setTooltip(k->getTooltip() + " · Minimum or double-click for Auto"_js);
            k->textFromValueFunction = [](double x) { return displayText(x <= -100 ? String("Auto") : unitLabel(x," dB")); };
            k->updateText();
        }
    }
    void choice(const char *id, const StringArray &items) {
        auto *c = choices.add(new juce::ComboBox);
        addAndMakeVisible(c);
        bool ratio = String(id) == "ratio";
        if (ratio) {
            for (int i = 0; i < items.size(); ++i)
                c->addItem("Expander ratio  " + (i ? items[i] + ":1" : items[i]), i + 1);
        } else
            c->addItemList(items, 1);
        auto v = value(op)[id].toString();
        if(String(id)=="guide" && v.isEmpty())v="No guide";
        if (String(id) == "slope" && v == "0")
            v = "Auto";
        if (String(id) == "ratio" && v.getDoubleValue() > 6)
            v = "Gate";
        if(String(id)=="peakMatch")c->setSelectedId((bool)value(op)[id]?2:1,juce::dontSendNotification);
        else if (ratio)
            c->setSelectedId(
                (double)value(op)[id] > 6 ? 1 : 1 + items.indexOf(String(juce::roundToInt((double)value(op)[id]))),
                juce::dontSendNotification);
        else
            c->setText(v, juce::dontSendNotification);
        c->setTooltip(String(id) + " · Proposal "_js + op["proposed"][id].toString());
        c->onChange = [this, c, id, items] {
            auto text = c->getText();
            if(String(id)=="peakMatch")set(id,c->getSelectedId()==2);
            else if(String(id)=="guide")set(id,c->getSelectedId()==1?String{}:text);
            else if (String(id) == "slope")
                set(id, text.getIntValue());
            else if (String(id) == "ratio")
                set(id, c->getSelectedId() == 1 ? 100. : items[c->getSelectedId() - 1].getDoubleValue());
            else
                set(id, text);
        };
    }
};
} // namespace qianzou::ui
