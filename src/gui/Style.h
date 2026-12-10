#pragma once
#include "ReviewModel.h"
#include "core/Locale.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace qianzou::ui {
using juce::Colour;
using juce::Graphics;
using juce::Justification;
using juce::Rectangle;
inline String activeTheme="Ink";
#if JUCE_WINDOWS
inline constexpr auto cjkFace = "Microsoft JhengHei UI", monoFace = "Consolas";
#elif JUCE_MAC
inline constexpr auto cjkFace = "PingFang TC", monoFace = "Menlo";
#else
inline constexpr auto cjkFace = "Noto Sans CJK TC", monoFace = "DejaVu Sans Mono";
#endif
inline juce::Font font(float height, bool bold = false, bool numeric = false) {
    static auto installed=juce::Font::findAllTypefaceNames();
    StringArray choices;
    if(numeric) choices.add(monoFace);
    if(activeLanguage()=="zh-Hant")choices.add(cjkFace);
#if JUCE_WINDOWS
    if(activeTheme=="Air" || activeTheme=="Graphite")choices.add("Segoe UI Variable");
    choices.add("Segoe UI");choices.add("Segoe UI Variable Text");choices.add("Microsoft JhengHei UI");choices.add("Arial");
#elif JUCE_MAC
    choices.add("Helvetica Neue");
#else
    choices.add("Noto Sans");choices.add("DejaVu Sans");
#endif
    choices.add(juce::Font::getDefaultSansSerifFontName());
    String primary=choices[0];for(auto& name:choices)if(installed.contains(name,true)){primary=name;break;}
    juce::Font result(juce::FontOptions(primary,height,bold?juce::Font::bold:juce::Font::plain));
    result.setPreferredFallbackFamilies(choices);return result;
}
inline void caption(Graphics &g, String text, Rectangle<int> box, Colour colour, float size = 13, bool bold = false,
                    int justification = Justification::centredLeft, bool numeric = false, bool verbatim = false) {
    g.setColour(colour);
    g.setFont(font(size, bold, numeric));
    g.drawText(verbatim?text:displayText(text), box, justification, true);
}
class Style final : public juce::LookAndFeel_V4 {
  public:
    Colour bg, panel, raised, line, ink, muted, accent, selection, amber, red;
    bool light = false;
    juce::Slider::SliderLayout getSliderLayout(juce::Slider &s) override {
        if (!s.getProperties().contains("proposalKnob"))
            return LookAndFeel_V4::getSliderLayout(s);
        auto a = s.getLocalBounds();
        juce::Slider::SliderLayout layout;
        layout.textBoxBounds = a.removeFromBottom(std::min(16, a.getHeight()))
                                   .withSizeKeepingCentre(std::min(76, s.getWidth()), std::min(16, s.getHeight()));
        layout.sliderBounds = a;
        return layout;
    }
    std::map<String,String> familyColours;
    float radius()const{return activeTheme=="Air"?12.f:4.f;}
    void apply(bool cream){apply(String(cream?"Cream":"Ink"));}
    void apply(const String& name) {
        activeTheme=name;
        bool cream=name=="Cream" || name=="Air";
        light = cream;
        auto colour = [&](unsigned dark, unsigned bright) { return Colour((cream ? bright : dark) | 0xff000000); };
        bg = colour(0x151d20, 0xece9df);
        panel = colour(0x1d272b, 0xf9f7ef);
        raised = colour(0x29353a, 0xe2e4d9);
        line = colour(0x38474a, 0xc3c8ba);
        ink = colour(0xe9eee8, 0x263633);
        muted = colour(0xaabbb8, 0x52655f);
        accent = colour(0x85d9bd, 0x17664e);
        selection = colour(0x304c48, 0xcfe3d4);
        amber = colour(0xf4c279, 0x84500c);
        red = colour(0xff9b89, 0xa6382b);
        auto rgb=[](unsigned n){return Colour(0xff000000|n);};
        if(name=="Air"){
            bg=rgb(0xe6eafa);panel=rgb(0xf6f7ff);raised=rgb(0xd7ddf6);line=rgb(0xa8b3da);
            ink=rgb(0x1c2948);muted=rgb(0x495979);accent=rgb(0x344995);selection=rgb(0xc5d2fc);
        }else if(name=="Graphite"){
            bg=rgb(0x242526);panel=rgb(0x2c2e2f);raised=rgb(0x383b3c);line=rgb(0x505354);
            ink=rgb(0xe0e3e2);muted=rgb(0xb1b8b6);accent=rgb(0x80cfc1);selection=rgb(0x355550);
        }
        setDefaultSansSerifTypefaceName(font(14).getTypefaceName());
        setColourScheme({bg, panel, panel, line, ink, raised, ink, selection, ink});
        setColour(juce::TextButton::buttonColourId, name=="Air"?rgb(0x293963):raised);
        setColour(juce::TextButton::buttonOnColourId, selection);
        setColour(juce::TextButton::textColourOffId, name=="Air"?rgb(0xf5f6ff):ink);
        setColour(juce::TextButton::textColourOnId, accent);
        setColour(juce::ListBox::backgroundColourId, panel);
        setColour(juce::TableHeaderComponent::backgroundColourId, raised);
        setColour(juce::TableHeaderComponent::textColourId, ink);
        setColour(juce::TableHeaderComponent::outlineColourId, line);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, selection);
        setColour(juce::Slider::rotarySliderFillColourId, accent);
        setColour(juce::Slider::rotarySliderOutlineColourId, line);
        setColour(juce::TooltipWindow::backgroundColourId, panel);
        setColour(juce::TooltipWindow::textColourId, ink);
        setColour(juce::TooltipWindow::outlineColourId, line);
    }
    juce::Font getTextButtonFont(juce::TextButton &, int height) override {
        return font(std::min(14.f, height * .51f), true);
    }
    void drawButtonBackground(Graphics &g, juce::Button &b, const Colour &fill, bool over, bool down) override {
        auto area = b.getLocalBounds().toFloat().reduced(.7f);
        g.setColour(over && b.isEnabled() ? fill.interpolatedWith(accent, down ? .26f : .13f) : fill);
        g.fillRoundedRectangle(area, radius());
        g.setColour(b.hasKeyboardFocus(false) ? accent : line);
        g.drawRoundedRectangle(area, radius(), 1);
    }
    juce::Font getPopupMenuFont() override {return font(15);}
    static constexpr int textButtonInset = 3;
    void drawButtonText(Graphics& g,juce::TextButton& b,bool over,bool down) override {
        auto tone=b.findColour(b.getToggleState()?juce::TextButton::textColourOnId:juce::TextButton::textColourOffId);
        g.setColour(tone.withMultipliedAlpha(b.isEnabled()?1.f:.45f));g.setFont(getTextButtonFont(b,b.getHeight()));
        g.drawFittedText(displayText(b.getButtonText()),b.getLocalBounds().reduced(textButtonInset,0),Justification::centred,1);
    }
    void drawToggleButton(Graphics& g,juce::ToggleButton& b,bool over,bool down)override{
        if(activeLanguage()=="en"){LookAndFeel_V4::drawToggleButton(g,b,over,down);return;}
        int h=std::min(20,b.getHeight());
        drawTickBox(g,b,3.f,(b.getHeight()-h)*.5f,(float)h,(float)h,b.getToggleState(),b.isEnabled(),over,down);
        caption(g,b.getButtonText(),b.getLocalBounds().withTrimmedLeft(h+7),b.isEnabled()?ink:muted,14);
    }
    void drawLabel(Graphics& g,juce::Label& l)override{
        if(activeLanguage()=="en" || l.isBeingEdited() || l.getProperties()["verbatim"]){LookAndFeel_V4::drawLabel(g,l);return;}
        g.fillAll(l.findColour(juce::Label::backgroundColourId));
        auto f=l.getFont();g.setFont(font(f.getHeight(),f.isBold(),f.getTypefaceName()==monoFace));
        g.setColour(l.findColour(juce::Label::textColourId).withMultipliedAlpha(l.isEnabled()?1.f:.5f));
        auto box=l.getBorderSize().subtractedFrom(l.getLocalBounds());
        g.drawFittedText(displayText(l.getText()),box,l.getJustificationType(),std::max(1,(int)(box.getHeight()/f.getHeight())),l.getMinimumHorizontalScale());
        g.setColour(l.findColour(juce::Label::outlineColourId));g.drawRect(l.getLocalBounds());
    }
    void drawTableHeaderColumn(Graphics& g,juce::TableHeaderComponent& h,const String& text,int id,int w,int height,bool over,bool down,int flags)override{
        LookAndFeel_V4::drawTableHeaderColumn(g,h,{},id,w,height,over,down,flags);
        g.setFont(font(12,true));
        g.setColour(h.findColour(juce::TableHeaderComponent::textColourId));
        g.drawFittedText(displayText(text),5,0,w-10,height,Justification::centredLeft,1);
    }
    void drawPopupMenuItem(Graphics& g,const Rectangle<int>& area,bool sep,bool enabled,bool over,bool tick,bool sub,const String& text,const String& shortcut,const juce::Drawable* icon,const Colour* colour)override{
        LookAndFeel_V4::drawPopupMenuItem(g,area,sep,enabled,over,tick,sub,displayText(text),shortcut,icon,colour);
    }
    void drawPopupMenuSectionHeader(Graphics& g,const Rectangle<int>& area,const String& title)override{
        LookAndFeel_V4::drawPopupMenuSectionHeader(g,area,displayText(title));
    }
    void getIdealPopupMenuItemSize(const String& s,bool sep,int h,int& w,int& height)override{
        LookAndFeel_V4::getIdealPopupMenuItemSize(displayText(s),sep,h,w,height);
    }
    void drawTooltip(Graphics& g,const String& s,int w,int h)override{LookAndFeel_V4::drawTooltip(g,displayText(s),w,h);}
    Rectangle<int> getTooltipBounds(const String& s,juce::Point<int> p,Rectangle<int> area)override{
        return LookAndFeel_V4::getTooltipBounds(displayText(s),p,area);
    }
    Colour severity(const Warning &w) const {
        if (w.checked || w.severity == Warning::grey) return muted;
        return w.severity == Warning::red ? red : amber;
    }
    Colour family(const String &f) const {
        if(auto it=familyColours.find(f);it!=familyColours.end())return Colour::fromString("ff"+it->second);
        static const char *names[] = {"Drums and percussion",
                                      "Bass",
                                      "Vocals",
                                      "Guitars",
                                      "Keyboards and synths",
                                      "Strings",
                                      "Winds",
                                      "Effects",
                                      "Others"};
        static const unsigned dark[] = {0xe4b078, 0xb9a6e9, 0xf1a6b6, 0x99c5ea, 0x84d7cb,
                                        0xbad184, 0xe0c47e, 0xc5acdb, 0xb5c4c5};
        static const unsigned cream[] = {0x845118, 0x604191, 0x923d59, 0x345d89, 0x17665f,
                                         0x556c1e, 0x75601a, 0x704e84, 0x506360};
        for (int i = 0; i < 9; ++i)
            if (f == names[i]) return Colour(0xff000000 | (light ? cream[i] : dark[i]));
        return muted;
    }
};
inline void typeIcon(Graphics &g, const Type &type, Rectangle<float> box, Colour colour) {
    juce::Graphics::ScopedSaveState save(g);
    g.addTransform(
        juce::AffineTransform::scale(box.getWidth() / 20, box.getHeight() / 20).translated(box.getX(), box.getY()));
    g.setColour(colour);
    auto line = [&](float x, float y, float xx, float yy) { g.drawLine(x, y, xx, yy, 1.7f); };
    const auto &family = type.family;
    if (type.name == "Kick") {
        g.drawEllipse(2, 3, 15, 14, 1.6f);
        g.drawEllipse(5, 6, 9, 8, 1.2f);
        line(4, 16, 2, 19);
        line(15, 16, 17, 19);
    } else if (type.name == "Hi-hat" || type.name == "Ride" || type.name == "Cymbals") {
        g.drawEllipse(2, 5, 16, 3, 1.4f);
        line(10, 4, 10, 16);
        line(10, 15, 5, 18);
        line(10, 15, 15, 18);
        if (type.name == "Hi-hat") g.drawEllipse(2, 9, 16, 2, 1.4f);
    } else if (type.name == "Room") {
        g.drawRect(3.f, 3.f, 14.f, 14.f, 1.5f);
        line(3, 3, 7, 7);
        line(17, 3, 13, 7);
        line(3, 17, 7, 13);
        line(17, 17, 13, 13);
    } else if (type.name == "Overheads") {
        g.drawEllipse(2, 3, 6, 7, 1.5f);
        g.drawEllipse(12, 3, 6, 7, 1.5f);
        line(5, 10, 8, 16);
        line(15, 10, 12, 16);
        line(8, 16, 12, 16);
    } else if (type.name == "Click track") {
        line(4, 16, 8, 3);
        line(8, 3, 12, 3);
        line(12, 3, 16, 16);
        line(4, 16, 16, 16);
        line(10, 13, 15, 6);
    } else if (family == "Drums and percussion") {
        g.drawEllipse(2, 5, 16, 5, 1.5f);
        line(2, 8, 3, 15);
        line(18, 8, 17, 15);
        line(3, 15, 17, 15);
        line(6, 9, 8, 14);
        line(11, 14, 14, 9);
    } else if (family == "Guitars" || family == "Bass" || family == "Strings") {
        g.drawEllipse(3, 9, 9, 8, 1.6f);
        line(9, 12, 17, 3);
        line(12, 10, 18, 4);
        g.fillEllipse(6, 12, 2, 2);
        if (family == "Strings") line(3, 3, 16, 17);
    } else if (family == "Vocals") {
        g.drawRoundedRectangle(7, 2, 6, 10, 3, 1.6f);
        g.drawRoundedRectangle(4.5f, 6.5f, 11, 8, 4, 1.4f);
        line(10, 14, 10, 18);
        line(6, 18, 14, 18);
    } else if (family == "Keyboards and synths") {
        g.drawRect(2.f, 5.f, 16.f, 11.f, 1.5f);
        for (int x : {6, 10, 14}) {
            line(x, 5, x, 16);
            g.fillRect(x - 1, 5, 2, 6);
        }
    } else if (family == "Winds") {
        line(3, 7, 11, 7);
        line(3, 10, 11, 10);
        line(11, 7, 17, 3);
        line(11, 10, 17, 14);
        line(17, 3, 17, 14);
        line(6, 10, 6, 15);
    } else {
        juce::Path p;
        p.startNewSubPath(1, 10);
        p.lineTo(5, 10);
        p.lineTo(7, 4);
        p.lineTo(10, 16);
        p.lineTo(13, 7);
        p.lineTo(15, 10);
        p.lineTo(19, 10);
        g.strokePath(p, juce::PathStrokeType(1.7f));
    }
}
enum class Tool { picker, library, analyze, duiQi, presets, xiaoGuoQiChuanJieList, hunYinQi, render, cuHun, settings, more, play };

inline juce::Path toolPath(Tool tool) {
    juce::Path p;
    auto line = [&](std::initializer_list<juce::Point<float>> points) {
        auto it = points.begin();
        p.startNewSubPath(*it++);
        while (it != points.end()) p.lineTo(*it++);
    };
    switch (tool) {
    case Tool::library:
        line({{2, 18}, {2, 5}, {9, 5}, {12, 8}, {21, 8}, {21, 10}});
        line({{2, 18}, {5, 10}, {23, 10}, {20, 18}, {2, 18}});
        break;
    case Tool::analyze:
        line({{1, 13}, {5, 13}, {8, 5}, {11, 20}, {15, 8}, {18, 14}, {23, 14}});
        break;
    case Tool::duiQi:
        line({{12, 2}, {12, 22}});
        line({{1, 15}, {4, 15}, {7, 8}, {10, 15}});
        line({{14, 15}, {17, 8}, {20, 15}, {23, 15}});
        break;
    case Tool::presets:
        p.addRoundedRectangle(3, 7, 16, 13, 2);
        line({{6, 4}, {21, 4}, {21, 16}});
        line({{7, 12}, {15, 12}});
        line({{7, 16}, {12, 16}});
        break;
    case Tool::xiaoGuoQiChuanJieList:
        p.addRoundedRectangle(2, 10, 12, 8, 4);
        p.addRoundedRectangle(10, 5, 12, 8, 4);
        break;
    case Tool::hunYinQi:
        for (auto [x, y] : {std::pair{5.f, 8.f}, {12.f, 15.f}, {19.f, 6.f}}) {
            line({{x, 3}, {x, y - 2}});
            p.addRoundedRectangle(x - 2, y - 2, 4, 4, 1);
            line({{x, y + 2}, {x, 21}});
        }
        break;
    case Tool::render:
        line({{12, 2}, {12, 15}});
        line({{7, 10}, {12, 15}, {17, 10}});
        line({{3, 15}, {3, 20}, {21, 20}, {21, 15}});
        break;
    case Tool::cuHun:
        p.addRoundedRectangle(2, 5, 20, 14, 2);
        p.addEllipse(5, 8, 5, 5);
        p.addEllipse(14, 8, 5, 5);
        line({{6, 19}, {8, 16}, {16, 16}, {18, 19}});
        break;
    case Tool::settings:
        p.addStar({12, 12}, 8, 7, 10, .2f);
        p.addEllipse(9, 9, 6, 6);
        break;
    case Tool::more:
        for (int x : {4, 11, 18}) p.addEllipse((float)x, 11, 2, 2);
        break;
    case Tool::play:
        p.addTriangle(6, 3, 21, 12, 6, 21);
        break;
    case Tool::picker:
        line({{4, 8}, {12, 16}, {20, 8}});
        break;
    }
    return p;
}

class ToolButton final : public juce::Button {
  public:
    ToolButton(String title, Tool tool, Style &s) : Button(title), style(s), kind(tool), icon(toolPath(tool)) {}
    String small;
    float pulse = 0;

    struct CaptionLayout { Rectangle<int> title, subtitle, chevron; };
    String titleText() const {
        return kind == Tool::picker && getButtonText() != "Choose a session"
                   ? getButtonText() : displayText(getButtonText());
    }
    juce::Font titleFont() const { return kind == Tool::picker ? font(15, true) : font(12); }
    CaptionLayout captionLayout() const {
        CaptionLayout layout;
        if (kind == Tool::play) return layout;
        auto area = getLocalBounds().reduced(1);
        if (kind == Tool::picker) {
            area.reduce(9, 4);
            layout.chevron = area.removeFromRight(12);
            layout.subtitle = area.removeFromTop(area.getHeight() / 2);
        } else {
            area.removeFromTop(area.getHeight() * 55 / 100);
            if (kind == Tool::library || kind == Tool::settings) {
                int width = juce::GlyphArrangement::getStringWidthInt(titleFont(), titleText()) + 13;
                area = area.withSizeKeepingCentre(std::min(width, area.getWidth()), area.getHeight());
                layout.chevron = area.removeFromRight(12);
            }
        }
        layout.title = area;
        return layout;
    }

  private:
    Style &style;
    Tool kind;
    juce::Path icon;
    void paintButton(Graphics &g, bool over, bool down) override {
        auto bounds = getLocalBounds().reduced(1);
        bool picker = kind == Tool::picker;
        bool air=activeTheme=="Air" && !picker && isEnabled();
        if (air || picker || over || down || pulse > 0 || hasKeyboardFocus(false)) {
            g.setColour((air?findColour(juce::TextButton::buttonColourId):style.raised).interpolatedWith(style.accent, pulse * .18f + (down ? .14f : 0)));
            g.fillRoundedRectangle(bounds.toFloat(), style.radius());
            if (picker || hasKeyboardFocus(false)) {
                g.setColour(hasKeyboardFocus(false) ? style.accent : style.line);
                g.drawRoundedRectangle(bounds.toFloat().reduced(.5f), style.radius(), 1);
            }
        }
        auto fg = air ? findColour(juce::TextButton::textColourOffId) : isEnabled() ? style.ink : style.muted.withMultipliedAlpha(.47f);
        auto draw = [&](const juce::Path &path, Rectangle<int> area, int size, bool filled = false) {
            juce::Graphics::ScopedSaveState saved(g);
            auto box = area.withSizeKeepingCentre(size, size).toFloat();
            g.addTransform(juce::AffineTransform::scale(size / 24.f).translated(box.getX(), box.getY()));
            g.setColour(pulse > 0 ? style.accent : fg);
            if (filled) g.fillPath(path);
            else g.strokePath(path, juce::PathStrokeType(1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        };
        static const juce::Path chevronPath = toolPath(Tool::picker);
        auto layout = captionLayout();
        if (picker) {
            caption(g, small, layout.subtitle, style.muted, 12, false, Justification::centredLeft, false, true);
            draw(chevronPath, layout.chevron, 14);
        } else if (kind == Tool::play) {
            style.drawButtonBackground(g, *this, air?findColour(juce::TextButton::buttonColourId):style.raised, over, down);
            if (getToggleState()) {
                g.setColour(fg);
                g.fillRect(bounds.withSizeKeepingCentre(11, 11));
            } else draw(icon, bounds, 16, true);
            return;
        } else {
            auto top = bounds.removeFromTop(bounds.getHeight() * 55 / 100);
            draw(icon, top, 21);
            if (!layout.chevron.isEmpty()) draw(chevronPath, layout.chevron, 12);
        }
        g.setColour(fg);
        g.setFont(titleFont());
        g.drawText(titleText(), layout.title, picker ? Justification::centredLeft : Justification::centred, true);
    }
};
} // namespace qianzou::ui
