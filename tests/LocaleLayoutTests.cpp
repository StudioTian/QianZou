#include "gui/Workbench.h"
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <tuple>
#include <utility>
#include "../tools/SnapshotSession.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#if JUCE_LINUX
#include <stdlib.h>
#endif
#if JUCE_MAC
#include <CoreText/CoreText.h>
#endif

using namespace qianzou;
using namespace qianzou::ui;

namespace {
File fontFixtures() { return File(QIANZOU_SOURCE_DIR).getSiblingFile("tests").getChildFile("fonts"); }

juce::Typeface::Ptr loadFace(const File& file) {
    juce::MemoryBlock data;
    fixture::require(file.loadFileAsData(data), "Cannot read fixture " + file.getFileName());
    auto face = juce::Typeface::createSystemTypefaceFor(data.getData(), data.getSize());
    fixture::require(face != nullptr, "Cannot register fixture " + file.getFileName());
    return face;
}

void drawableFontTest() {
    auto fonts = fontFixtures();
    auto identical = loadFace(fonts.getChildFile("identical.ttf"));
    auto voice = identical->getNominalGlyphForCodepoint(U'聲').value_or(0);
    auto track = identical->getNominalGlyphForCodepoint(U'軌').value_or(0);
    juce::Path a, b;
    identical->getOutlineForGlyph(int(voice), a);
    identical->getOutlineForGlyph(int(track), b);
    fixture::require(voice && track && voice != track && !a.isEmpty() && a == b,
                     "Fixture requires distinct glyph IDs with identical outlines");
#if JUCE_WINDOWS
    // DirectWrite looks up the family's styles within a single font collection.
    auto drawable = loadFace(fonts.getChildFile("collection/faces.ttc"));
#else
    auto regular = loadFace(fonts.getChildFile("regular.ttf"));
    auto bold = loadFace(fonts.getChildFile("bold.ttf"));
#endif
    constexpr const char* candidates[] = {"QZ Identical", "QZ Drawable"};
    for (bool heavy : {false, true}) {
        auto face = resolveChineseFace(heavy, candidates);
        fixture::require(face && face->getName() == "QZ Drawable" && face->getStyle() == (heavy ? "Bold" : "Regular"),
                         "Expected drawable CJK " + String(heavy ? "Bold" : "Regular") + ", got " +
                             (face ? face->getName() + " " + face->getStyle() : "<none>"));
    }
}
} // namespace

void collectionFontTest(const File& scratch) {
    auto dir = fontFixtures().getChildFile("collection");
#if JUCE_LINUX
    juce::XmlElement config("fontconfig");
    config.createNewChildElement("dir")->addTextElement(dir.getFullPathName());
    config.createNewChildElement("cachedir")->addTextElement(scratch.getChildFile("fc-cache").getFullPathName());
    auto file = scratch.getChildFile("fonts.conf");
    fixture::require(config.writeTo(file) && setenv("FONTCONFIG_FILE", file.getFullPathName().toRawUTF8(), 1) == 0 &&
                         setenv("JUCE_FONT_PATH", dir.getFullPathName().toRawUTF8(), 1) == 0,
                     "Cannot isolate Fontconfig fixtures");
    juce::ScopedJuceInitialiser_GUI juce;
    fixture::require(juce::Font::findAllTypefaceNames() == StringArray{"QZ Latin Sans"},
                     "JUCE should see only the standalone Latin face before Fontconfig fallback");
#else
    auto latin = loadFace(dir.getChildFile("latin.ttf"));
#if JUCE_MAC
    auto path = dir.getChildFile("faces.ttc").getFullPathName();
    auto url = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8*>(path.toRawUTF8()),
                                                       path.getNumBytesAsUTF8(), false);
    juce::ScopeGuard releaseUrl{[&] { CFRelease(url); }};
    fixture::require(CTFontManagerRegisterFontsForURL(url, kCTFontManagerScopeProcess, nullptr),
                     "Cannot register CJK collection");
    juce::ScopeGuard unregister{[&] { CTFontManagerUnregisterFontsForURL(url, kCTFontManagerScopeProcess, nullptr); }};
#else
    auto collection = loadFace(dir.getChildFile("faces.ttc"));
#endif
#endif
    constexpr const char* candidates[] = {"QZ Latin Sans", "QZ Drawable"};
    auto face = resolveChineseFace(false, candidates);
    fixture::require(face && face->getName() == "QZ Drawable",
                     "Expected the CJK face inside the collection, got " + (face ? face->getName() : String("<none>")));
    for (auto c : traditionalChineseCharacters())
        fixture::require(face->getNominalGlyphForCodepoint(c).value_or(0) != 0, "Collection face misses a catalogue glyph");
}

int localeLayoutTests(const File& fixture) {
    juce::ScopedJuceInitialiser_GUI juce;
    int checks = 0;
    auto expect = [&](bool ok, const String& message) {
        if (!ok) throw std::runtime_error((activeLanguage() + " toolbar: " + message).toStdString());
        ++checks;
    };
#if JUCE_LINUX
    // Fontconfig and JUCE cache their font lists on first use.
    juce::ChildProcess child;
    expect(child.start(StringArray{File::getSpecialLocation(File::currentExecutableFile).getFullPathName(),
                                   "--font-collection", fixture.getFullPathName()}), "start isolated font resolver");
    auto output = child.readAllProcessOutput();
    expect(child.waitForProcessToFinish(-1) && child.getExitCode() == 0 && output.contains("collection face selected"),
           "collection fallback: " + output);
#else
    collectionFontTest(fixture);
#endif
    drawableFontTest();
    {
        int opened = 0, folders = 0, cancelled = 0;
        auto progress = [&](double value) {
            return makeRenderProgress([value] { return std::pair{value, String{}}; },
                                      [&] { ++cancelled; }, [&] { ++folders; }, [&] { ++opened; });
        };
        auto button = [](juce::Component &panel, const String &text) -> juce::Button & {
            for (auto *child : panel.getChildren())
                if (auto *b = dynamic_cast<juce::Button *>(child); b && b->getButtonText() == text) return *b;
            throw std::runtime_error("Missing render control " + text.toStdString());
        };
        auto pending = progress(.9);
        expect(!button(*pending, "Rough mix").isVisible(), "Rough mix waits for completion");
        button(*pending, "Cancel").onClick();
        auto complete = progress(1);
        expect(button(*complete, "Rough mix").isVisible(), "Rough mix offered on completion");
        button(*complete, "Rough mix").onClick();
        button(*complete, "Open output folder").onClick();
        expect(opened == 1 && folders == 1 && cancelled == 1, "Render completion actions dispatch independently");
        qianzou::ui::Style style;
        auto state = object(), cfg = object(), options = object();
        put(cfg, "destination", fixture.getFullPathName());
        put(options, "render", cfg);
        put(state, "sessionOptions", options);
        EditorContext ctx{style, {}, {}, {}, state};
        bool requested = true;
        ctx.commit = [&](const var &, const var &edit) { ctx.state = edit.clone(); return true; };
        ctx.render = [&](const RenderOptions &o) { requested = o.htmlReport; };
        auto panel = makeEditor(ctx, Page::render);
        panel->setSize(900, 710);
        auto &html = button(*panel, "HTML report");
        expect(html.isVisible() && html.getToggleState() && !html.getBounds().isEmpty(), "HTML report is visible and on by default");
        html.setToggleState(false, juce::sendNotificationSync);
        expect(panel->save() && !requested, "Render receives disabled HTML option");
        auto reopened = makeEditor(ctx, Page::render);
        expect(!button(*reopened, "HTML report").getToggleState(), "Render recalls HTML report preference");
    }
    {
        qianzou::ui::Style style;
        style.apply("Ink");
        Review review;
        auto &t = review.tracks.emplace_back();
        t.name = "Vocal.wav"; t.output = "03 Vocal"; t.plan = object(); t.data = object();
        auto v = object(), op = object(), user = object();
        put(v, "offered", true); put(v, "enabled", true); put(v, "hz", 80.);
        put(op, "proposed", v.clone()); put(op, "value", v); put(op, "user", user); put(t.plan, "hpf", op);
        expect(processState(t,hpf) == ProcessState::applied, "applied proposal");
        put(user, "hz", 80);
        expect(processState(t,hpf) == ProcessState::applied, "equal numeric override stays lit");
        put(user, "hz", 90.); put(v, "hz", 90.);
        expect(processState(t,hpf) == ProcessState::edited, "different active setting fills the button");
        put(v, "enabled", false);
        expect(processState(t,hpf) == ProcessState::off, "disabled edit is grey");
        auto level = object(), params = object();
        put(params, "enabled", true); put(params, "target", -18.); put(params, "ceiling", -3.);
        put(level, "value", params); put(t.plan, "gain", level);
        put(t.data, "rms", -21.8); put(t.data, "lufs", -24.6); put(t.data, "truePeak", -1.6);
        for (auto [mode, unit, reading] : {std::tuple{"RMS","RMS",-21.8}, {"LUFS","LUFS",-24.6}, {"PEAK","TP",-1.6}}) {
            put(params,"measure",mode);
            expect(levelUnit(t) == unit && measuredLevel(t) == reading, "input units follow the preset");
        }
        put(params,"measure","LUFS");
        auto out = outReading(t, review, 24.);
        expect(std::abs(out.level + 26.) < .001 && out.reason == "Limited by the peak ceiling", "below-target tooltip identifies the ceiling");
        put(v,"range",6.); t.stripClips = 3;
        expect(opText("zaoYinMen", op, t, 24.) == "-6.0 dB" && opText("quChuJingYin", op, t, 24.) == "3 clips",
               "gate attenuation and Strip clip count");
        TrackTable table(style, review, {}, 24.);
        auto &list = *dynamic_cast<juce::TableListBox *>(table.getChildComponent(0));
        auto &header = list.getHeader();
        table.setSize(1900, 240); table.rebuild(false, t.name);
        struct SelectionObserver : juce::TableListBoxModel {
            int changes = 0;
            int getNumRows() override { return 1; }
            void paintRowBackground(Graphics &, int, int, int, bool) override {}
            void paintCell(Graphics &, int, int, int, int, bool) override {}
            juce::Component *refreshComponentForCell(int, int, bool, juce::Component *existing) override {
                return existing;
            }
            void selectedRowsChanged(int) override { ++changes; }
        } observer;
        auto *model = list.getTableListBoxModel();
        list.setModel(&observer);
        observer.changes = 0;
        table.rebuild(false, t.name);
        const bool keptSelection = list.getSelectedRow() == 0 && observer.changes == 0;
        const auto original = t.name;
        t.name = "Replacement.wav";
        table.rebuild(false, original);
        const bool selectedReplacement = list.getSelectedRow() == 0 && observer.changes > 0;
        t.name = original;
        list.setModel(model);
        expect(keptSelection, "refreshing the selected track transiently changed the table selection");
        expect(selectedReplacement, "a replacement at the same row did not announce its selection");
        int active = 0, editor = 0;
        table.showProcess = [&] { ++active; };
        table.columnEditor = [&](int id) { editor = id; };
        header.columnClicked(hpf, {});
        expect(active == 1, "single process title selects PROCESS");
        auto event = [&](int x) {
            auto now = juce::Time::getCurrentTime();
            juce::Point<float> point((float)x, 8.f);
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), point, {}, 0, 0, 0, 0, 0,
                                    &header, &header, now, point, now, 2, false);
        };
        for (auto id : {dengHuaQi, quChuJingYin, xiaoFengQi, tiaoPingQi, duiQi, chain, ui::output}) {
            header.setColumnVisible(id, true);
            header.mouseDoubleClick(event(header.getColumnPosition(header.getIndexOfColumnId(id, true)).getCentreX()));
            expect(editor == id && header.getColumnName(id).endsWith("▸"_js), "marked header opens its editor");
        }
        table.operation = [&](String, String, var) { ++active; };
        list.getTableListBoxModel()->cellClicked(0, tiaoPingQi, event(0));
        expect(active == 1 && processState(t, tiaoPingQi) == ProcessState::unavailable,
               "a missing process cannot be enabled by clicking its dash");
        bool openedNames = false;
        table.names = [&] { openedNames = true; };
        auto *formatButton = dynamic_cast<juce::Button *>(header.getChildComponent(0));
        expect(formatButton && formatButton->getButtonText() == "Format…"_js, "output title contains Format");
        formatButton->onClick();
        expect(openedNames, "Format opens Output names");
        std::unique_ptr<juce::Component> cell(list.getTableListBoxModel()->refreshComponentForCell(0, ui::output, false, nullptr));
        auto *label = dynamic_cast<juce::Label *>(cell.get());
        String saved;
        table.rename = [&](String track, String name) { if (track == t.name) saved = name; };
        expect(label && label->isEditableOnDoubleClick(), "output name edits in its own cell");
        label->setText("Lead", juce::sendNotificationSync);
        expect(saved == "Lead", "inline output name is sent to the selected track");
    }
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
        qianzou::ui::Style style;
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
                    if (key == "GAIN MATCH") expect(button->getToggleState(), "main gain match starts enabled");
                    expect(locale != "es" || text == text.toUpperCase(), "transport casing: " + text);
                    fits(text, style.getTextButtonFont(*button, button->getHeight()),
                         button->getLocalBounds().reduced(qianzou::ui::Style::textButtonInset, 0));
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
