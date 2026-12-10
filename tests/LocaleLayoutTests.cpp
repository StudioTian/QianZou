#include "gui/Workbench.h"
#include <algorithm>
#include <array>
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
                const auto context = juce::SystemStats::getOperatingSystemName() + " zh-Hant " +
                    (bold ? "bold: " : "regular: ") + (face ? face->getName() + " / " + face->getStyle() : "<none>");
                std::cout << context << std::endl;
                expect(face && face == style.getTypefaceForFont(juce::Font(juce::FontOptions(15.f, weight))),
                       context + " component labels and captions must use the same face");
                uiFont.setFallbackEnabled(false);
                auto glyphInk = [&](const String& text) {
                    auto nominal = face->getNominalGlyphForCodepoint(text[0]).value_or(0);
                    juce::GlyphArrangement run;
                    run.addLineOfText(uiFont.withPointHeight(64.f), text, 0.f, 0.f);
                    int shaped = run.getNumGlyphs() == 1 ? run.getGlyph(0).getGlyphIndex() : 0;
                    const auto label = context + " U+" + String::toHexString((int)text[0]) +
                        " nominal=" + String((int)nominal) + " shaped=" + String(shaped);
                    std::cout << label << std::endl;
                    expect(nominal != 0 && shaped != 0, label + " missing glyph");
                    juce::Path outline, missing;
                    face->getOutlineForGlyph(0, missing);
                    face->getOutlineForGlyph(shaped, outline);
                    expect(!outline.getBounds().isEmpty() && outline != missing, label + " missing outline");
                    for (auto c : {U'\uFFFD', U'\u25A1'}) {
                        if (auto substitute = face->getNominalGlyphForCodepoint(c)) {
                            juce::Path box;
                            face->getOutlineForGlyph(static_cast<int>(*substitute), box);
                            expect(nominal != *substitute && outline != box, label + " replacement glyph");
                        }
                    }
                    juce::Path positioned;
                    run.createPath(positioned);
                    expect(!positioned.getBounds().isEmpty(), label + " empty shaped run");

                    constexpr int side = 96;
                    juce::Image image(juce::Image::RGB, side, side, true, juce::SoftwareImageType{});
                    {
                        juce::Graphics g(image);
                        g.fillAll(juce::Colours::white);
                        g.setColour(juce::Colours::black);
                        run.draw(g, positioned.getTransformToScaleToFit(4, 4, side - 8, side - 8, true));
                    }
                    const juce::Image::BitmapData pixels(image, juce::Image::BitmapData::readOnly);
                    std::array<juce::uint8, side * side> ink{};
                    for (int y = 0; y < side; ++y)
                        for (int x = 0; x < side; ++x)
                            ink[y * side + x] = 255 - pixels.getPixelColour(x, y).getRed();
                    expect(std::any_of(ink.begin(), ink.end(), [](auto v) { return v != 0; }),
                           label + " blank raster");
                    return ink;
                };
                auto voice = glyphInk("聲"_js), track = glyphInk("軌"_js);
                int difference = 0, totalInk = 0;
                for (size_t i = 0; i < voice.size(); ++i) {
                    difference += std::abs(voice[i] - track[i]);
                    totalInk += std::max(voice[i], track[i]);
                }
                expect(difference > totalInk / 10, context + " indistinguishable glyphs, ink difference " +
                       String(difference) + " of " + String(totalInk));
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
