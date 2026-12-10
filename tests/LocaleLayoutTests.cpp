#include "gui/Workbench.h"
#include <iostream>
#include <stdexcept>

using namespace qianzou;
using namespace qianzou::ui;

int localeLayoutTests(const File& fixture) {
    juce::ScopedJuceInitialiser_GUI juce;
    int checks = 0;
    auto expect = [&](bool ok, const String& message) {
        if (!ok) throw std::runtime_error((activeLanguage() + " toolbar: " + message).toStdString());
        ++checks;
    };
    auto fits = [&](const String& text, const juce::Font& face, Rectangle<int> area) {
        int width = juce::GlyphArrangement::getStringWidthInt(face, text);
        expect(text.isNotEmpty() && width <= area.getWidth(),
               text + " needs " + String(width) + " px, available " + String(area.getWidth()) + " px");
    };
    auto settings = Settings::load(fixture.getChildFile("layout-profile"));
    settings.library = fixture.getChildFile("Studio library");
    expect(settings.library.createDirectory().wasOk(), "create fixture library");
    for (String locale : {"en", "es", "zh-Hant"}) {
        setLanguage(locale);
        struct Feature { const char *english, *spanish, *chinese; };
        for (auto feature : std::initializer_list<Feature>{
                 {"Mixer","Mezclador","混音器"}, {"EQ","EQ","等化器"},
                 {"Resonance control","Control de resonancia","共振抑制"},
                 {"De-esser","Reductor de sibilancia","去齒音"},
                 {"Plosive reduction","Reducción de oclusivas","去噴麥"},
                 {"Bleed reduction","Reducción de filtración","去漏音"},
                 {"Saturation sweet spot","Punto óptimo de saturación","飽和甜蜜點"},
                 {"Saturation","Saturación","飽和器"}, {"Leveler","Nivelador","調平器"},
                 {"Clipper","Recortador","削峰器"}, {"Gate","Puerta","噪音門"},
                 {"Strip silence","Recortar silencios","去除靜音"}, {"Align","Alinear","對齊"},
                 {"Emphasis","Énfasis","強調"}, {"Rough mix","Mezcla rápida","粗混"},
                 {"FX chain","Cadena de efectos","效果器串接"}, {"Gain match","Igualar volumen","音量匹配"},
                 {"Width","Anchura","寬度"}}) {
            auto expected = String::fromUTF8(locale=="en" ? feature.english :
                                             locale=="es" ? feature.spanish : feature.chinese);
            expect(displayText(feature.english)==expected, String("feature name: ") + feature.english);
        }
        Style style;
        style.apply("Ink"_js);
        if (locale == "zh-Hant") {
            for (bool bold : {false, true}) {
                auto uiFont = font(15, bold);
                auto face = uiFont.getTypefacePtr();
                auto weight = bold ? juce::Font::bold : juce::Font::plain;
                expect(face && face == style.getTypefaceForFont(juce::Font(juce::FontOptions(15.f, weight))),
                       "component labels and drawn captions use the same Chinese face");
                auto glyphInk = [&](const String& text) {
                    juce::Image image(juce::Image::ARGB, 40, 40, true, juce::SoftwareImageType{});
                    juce::Graphics g(image);
                    g.setColour(juce::Colours::white);
                    g.setFont(uiFont.withHeight(32.f));
                    g.drawSingleLineText(text, 2, 33);
                    juce::BigInteger ink;
                    for (int y = 0; y < image.getHeight(); ++y)
                        for (int x = 0; x < image.getWidth(); ++x)
                            if (image.getPixelAt(x, y).getAlpha() > 96) ink.setBit(y * image.getWidth() + x);
                    return ink;
                };
                auto voice = glyphInk("聲"_js), track = glyphInk("軌"_js);
                expect(!voice.isZero() && !track.isZero() && voice != track,
                       "voice and track render distinct Chinese glyphs off-screen");
            }
        }
        Rectangle<int> meter(0, 0, 90, 100);
        auto input = Inspector::meterHeaderBounds(meter, 0), output = Inspector::meterHeaderBounds(meter, 1);
        expect(!input.intersects(output), "separate input and output meter headings");
        fits(juce::translate("Meter input", "IN"), font(11, true), input);
        fits(juce::translate("Meter output", "OUT"), font(11, true), output);
        Workbench workbench(style, settings);
        workbench.setLookAndFeel(&style);
        workbench.setSize(1920, 1080);
        int titles = 0, transports = 0, subtitles = 0;
        for (auto* surface : workbench.getChildren()) {
            if (!surface->isVisible()) continue;
            for (auto* child : surface->getChildren()) {
                if (!child->isVisible()) continue;
                if (auto* tool = dynamic_cast<ToolButton*>(child)) {
                    if (tool->getButtonText() == "Play or stop original") continue;
                    auto layout = tool->captionLayout();
                    fits(tool->titleText(), tool->titleFont(), layout.title);
                    expect(tool->getLocalBounds().contains(layout.title) && !layout.title.intersects(layout.chevron),
                           "text outside button or under chevron: " + tool->titleText());
                    ++titles;
                    if (!layout.subtitle.isEmpty()) {
                        expect(tool->small == displayText("Studio library"),
                               "studio library caption");
                        fits(tool->small, font(12), layout.subtitle);
                        ++subtitles;
                    }
                } else if (auto* button = dynamic_cast<juce::TextButton*>(child)) {
                    auto key = button->getButtonText();
                    if (key != "BEFORE" && key != "AFTER" && key != "GAIN MATCH") continue;
                    auto text = displayText(key);
                    expect(locale != "es" || text == text.toUpperCase(), "transport casing: " + text);
                    fits(text, style.getTextButtonFont(*button, button->getHeight()),
                         button->getLocalBounds().reduced(Style::textButtonInset, 0));
                    ++transports;
                }
            }
        }
        expect(titles == 10 && subtitles == 1 && transports == 3, "full snapshot toolbar measured");
        expect(!workbench.getPeer() && juce::Desktop::getInstance().getNumComponents() == 0, "peerless workbench");
    }
    setLanguage("en");
    std::cout << "Localised toolbar geometry: " << checks << " checks passed\n";
    return checks;
}
