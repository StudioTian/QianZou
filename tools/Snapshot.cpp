#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include "gui/HunYinQiPanel.h"
#include "gui/Workbench.h"
#include "gui/ConsoleApp.h"
#include "gui/AiPanel.h"
#include "DrumFixture.h"
#include "SnapshotSession.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iostream>
#include <map>
#include <set>

namespace qianzou::ui {
using fixture::require;

namespace {
constexpr int width = 1920, height = 1080;

void verifyChineseGlyphs() {
    for (bool bold : {false, true}) {
        auto face = font(15, bold).getTypefacePtr();
        require(face != nullptr, "No typeface available for Traditional Chinese");
        juce::Path missing;
        face->getOutlineForGlyph(0, missing);
        for (auto character : traditionalChineseCharacters()) {
            auto glyph = face->getNominalGlyphForCodepoint(character).value_or(0);
            juce::Path outline;
            face->getOutlineForGlyph(static_cast<int>(glyph), outline);
            require(glyph != 0 && !outline.isEmpty() && outline != missing,
                    face->getName() + " has no Traditional Chinese glyph for U+" + String::toHexString((int)character));
        }
        std::cout << "zh-Hant " << (bold ? "bold: " : "regular: ") << face->getName() << " ("
                  << traditionalChineseCharacters().length() << " glyphs verified)\n";
    }
}

void verifyKnobLayout(juce::Component &component, std::vector<int> &zaoYinMenDials) {
    if (auto *knob = dynamic_cast<ProposalKnob *>(&component)) {
        auto layout = knob->getLookAndFeel().getSliderLayout(*knob);
        if (knob->getParentComponent()->getName() == "zaoYinMen")
            zaoYinMenDials.push_back(std::min(layout.sliderBounds.getWidth(), layout.sliderBounds.getHeight()));
        require(!layout.sliderBounds.intersects(layout.textBoxBounds), "Proposal dial overlaps its value row");
    }
    for (auto *child : component.getChildren())
        if (child->isVisible())
            verifyKnobLayout(*child, zaoYinMenDials);
}
std::vector<int> capture(juce::Component &content, const File &target) {
    std::vector<int> zaoYinMenDials;
    verifyKnobLayout(content, zaoYinMenDials);
    require(!content.getPeer() && juce::Desktop::getInstance().getNumComponents() == 0,
            "Snapshot requires a peerless component");
    auto image = content.createComponentSnapshot(content.getLocalBounds(), true, 1.f, juce::SoftwareImageType{});
    juce::TemporaryFile staging(target);
    {
        auto stream = staging.getFile().createOutputStream();
        require(stream && juce::PNGImageFormat{}.writeImageToStream(image, *stream),
                "Cannot encode " + target.getFileName());
        stream->flush();
        require(stream->getStatus().wasOk(), "Cannot flush " + target.getFileName());
    }

    auto decoded = juce::ImageFileFormat::loadFrom(staging.getFile());
    require(decoded.getWidth() == width && decoded.getHeight() == height, "Incorrect image dimensions");
    std::set<juce::uint32> colours;
    for (int y = 4; y < height && colours.size() < 16; y += 8)
        for (int x = 4; x < width; x += 8)
            colours.insert(decoded.getPixelAt(x, y).getARGB());
    auto bytes = staging.getFile().getSize();
    require(bytes > 20 * 1024 && colours.size() >= 16, "Trivial image: " + target.getFileName());
    require(staging.overwriteTargetFileWithTemporary(), "Cannot replace " + target.getFullPathName());
    std::cout << target.getFileName() << "  " << bytes << " bytes" << std::endl;
    return zaoYinMenDials;
}
} // namespace

class SnapshotCapture final : private juce::Timer {
  public:
    SnapshotCapture(Workbench &workbench, File folder, File session)
        : w(workbench), output(std::move(folder)), source(std::move(session)) {}

    void run() {
        startTimer(10);
        juce::MessageManager::getInstance()->runDispatchLoop();
        require(error.isEmpty(), error);
        require(stage == Stage::done, "Capture interrupted");
    }

  private:
    enum class Stage { scan, open, measure, info, warnings, editors, mix, copies, done };
    Stage stage = Stage::scan;
    Workbench &w;
    File output, source;
    std::unique_ptr<WarningsTable> warnings;
    std::unique_ptr<EditorPanel> editor;
    int pageIndex = 0;
    std::unique_ptr<HunYinQiPanel> mix;
    bool capturedMix = false, capturedMixLoading = false, changedStretch = false;
    std::vector<int> mainZaoYinMenDials;
    double lastProgress = juce::Time::getMillisecondCounterHiRes();
    String error;
    bool capturedProgress = false;

    void timerCallback() override {
        try {
            auto position = [&] { return std::pair{static_cast<int>(stage), pageIndex}; };
            auto previous = position();
            advance();
            auto progress = fixture::snapshotProgress(lastProgress, previous, position(), juce::Time::getMillisecondCounterHiRes());
            require(progress.has_value(), "Snapshot stalled in stage " + String(static_cast<int>(stage)) + ", editor " + String(pageIndex));
            lastProgress = *progress;
            if (stage != Stage::done)
                return;
        } catch (const std::exception &e) {
            error = e.what();
        }
        stopTimer();
        juce::MessageManager::getInstance()->stopDispatchLoop();
    }

    void meterDesk(HunYinQiPanel &panel) {
        auto &player = panel.player;
        int rate = panel.section->rate;
        player.prepareToPlay(512, rate);
        player.running = true;
        player.seek(panel.section->stretch.start);
        juce::AudioBuffer<float> bus(2, 512);
        for (int n = 0; n < rate; n += 512) {
            player.getNextAudioBlock({&bus, 0, 512});
            player.tick(512. / rate, panel.ctx.settings.vuMs);
        }
        player.stop();
        std::cout << "Master RMS " << player.meter.rms << " dBFS, "
                  << player.meter.masterVu(panel.ctx.settings.vuZero) << " VU" << std::endl;
        require(player.meter.integrated > silenceDb, "Silent fixture desk playback");
    }
    void checkToneDecisions(Page page) {
        auto c = w.editorContext();
        c.selected = page == Page::xiaoFengQi ? "SN Top.wav" : "Ldvox.wav";
        auto file = output.getParentDirectory().getNonexistentChildFile("editor-check", ".json");
        juce::TemporaryFile temp(file);
        auto state = temp.getFile();
        require(saveJson(state, c.state), "Cannot create isolated editor state");
        int saves = 0;
        c.commit = [&](const var &, const var &v) {
            ++saves;
            return saveJson(state, v);
        };
        auto stage = page == Page::xiaoFengQi ? "xiaoFengQi" : "dengHuaQi";
        auto field = page == Page::xiaoFengQi ? "shave" : "mid";
        auto dial = page == Page::xiaoFengQi ? "Shave" : "Mid";
        for (bool keep : {false, true}) {
            auto panel = makeEditor(c, page);
            panel->setLookAndFeel(&w.style);
            panel->setSize(width, height);
            bool closed = false;
            panel->dismiss = [&] { closed = true; };
            ProposalKnob *knob = nullptr;
            ResponsePlot *graph = nullptr;
            juce::TextButton *decision = nullptr;
            for (auto *component : panel->getChildren()) {
                if (auto *plot = dynamic_cast<ResponsePlot *>(component))
                    graph = plot;
                if (auto *b = dynamic_cast<juce::TextButton *>(component);
                    b && b->getButtonText() == (keep ? "SAVE CHANGES" : "DISCARD"))
                    decision = b;
                if (component->getName() == stage)
                    for (auto *child : component->getChildren())
                        if (auto *k = dynamic_cast<ProposalKnob *>(child); k && k->text == dial)
                            knob = k;
            }
            require(knob && decision && graph, "Missing correction editor control");
            if (keep && page == Page::dengHuaQi) {
                auto pt = graph->point("mid");
                auto now = juce::Time::getCurrentTime();
                auto event = [&](juce::Point<float> pos) {
                    return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), pos,
                                            juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, graph, graph,
                                            now, pt, now, 1, true);
                };
                graph->mouseDown(event(pt));
                graph->mouseDrag(event(pt.translated(0, -graph->plot().getHeight() / 12.f)));
            } else
                knob->setValue(3., juce::sendNotificationSync);
            require(panel->dirty(), "Correction control did not change the draft");
            decision->onClick();
            require(closed && saves == (keep ? 1 : 0), "Correction window SAVE / DISCARD");
            auto v = juce::JSON::parse(state).getProperty(c.selected, {})[stage][field];
            require(keep ? std::abs((double)v - 3.) < .01 : v.isVoid(),
                    "Saved point and dial values disagree or DISCARD wrote state");
        }
    }
    void checkDeskDecisions() {
        const String name = "Kick In.wav";
        bool before = enabled(w.track(name)->plan["hpf"]);
        bool closed = false;
        auto panel = std::make_unique<HunYinQiPanel>(w.editorContext());
        panel->dismiss = [&closed] { closed = true; };
        auto change = object();
        put(change, "enabled", !before);
        panel->write(name, "hpf", change);
        panel->refreshReview();
        require(panel->dirty() && enabled(w.track(name)->plan["hpf"]) != before,
                "Live desk process change missing from Workbench");
        panel->discard.onClick();
        panel.reset();
        require(closed && enabled(w.track(name)->plan["hpf"]) == before,
                "Discard did not restore the opening plan");
        closed = false;
        panel = std::make_unique<HunYinQiPanel>(w.editorContext());
        panel->dismiss = [&closed] { closed = true; };
        panel->desk.master = -4.5;
        panel->desk.addPart(1.5, "Saved verse", true);
        panel->sync();
        panel->accept.onClick();
        panel.reset();
        w.saves.flush();
        auto disk = readState(w.settings, w.opened.session);
        require(closed && (double)disk["hunYinQi"]["master"] == -4.5 &&
                    juce::JSON::toString(disk["hunYinQi"]["markers"]).contains("Saved verse"),
                "Save did not persist desk settings and markers");
    }
    void advance() {
        switch (stage) {
        case Stage::scan:
            if (w.busy())
                return;
            require(!w.hasSession() && w.library.size() == 1 && w.library.front().source == source,
                    "Synthetic library scan failed");

            capture(w, output.getChildFile("01_start_ink.png"));
            w.open(source);
            stage = Stage::open;
            break;
        case Stage::open:
            if (w.busy())
                return;
            require(!w.analysed && w.opened.pending == fixture::trackCount, "Expected a fresh uncached session");
            capture(w, output.getChildFile("02_unanalysed_ink.png"));
            w.startAnalysis();
            stage = Stage::measure;
            break;
        case Stage::measure:
            if (w.job) {
                auto p = w.job->progress();
                if (!capturedProgress && p.step == 1 && p.finished >= p.total / 2 && p.finished < p.total) {
                    w.overlay.update(p);
                    capture(w, output.getChildFile("07_analyzing_ink.png"));
                    capturedProgress = true;
                }
                return;
            }
            require(w.analysed && w.opened.data.size() == fixture::trackCount, "Incomplete session analysis");
            for (const auto& [name, data] : w.opened.data) {
                auto cache = cachedAnalysis(w.opened.session.trackRoot.getChildFile(name), w.settings.cache);
                require(!data.hasProperty("cacheError") && cache.isObject() && cache["pcmHash"] == data["pcmHash"],
                        "Analysis cache did not round-trip for " + name);
            }
            require(capturedProgress, "Missed mid-analysis progress");
            {
                const StringArray omitted{"FT.wav", "Tom1.wav", "BV2.wav", "Vox copy.wav"};
                for (const auto &track : w.opened.result.tracks) {
                    require(track.hunYinQi == !omitted.contains(track.name),
                            "Fixture Mixer selection: " + track.name);
                    if (track.name.startsWith("Kick "))
                        require(!warningOf(track, "Hum"), "False kick hum: " + track.name);
                }
            }
            for (auto [name, warning] : {std::pair{"Vox copy.wav", "Duplicate"},
                                         {"Keys Stereo.wav", "Fake stereo"},
                                         {"Gtr Overdrive.wav", "Clipping"}}) {
                auto *track = w.track(name);
                require(track && warningOf(*track, warning), "Missing " + String(warning) + " on " + name);
            }
            w.rebuild("Kick In.wav");
            require(w.selectedName == "Kick In.wav", "Kick In was not selected");
            w.inspector.setInfo(true);
            stage = Stage::info;
            break;
        case Stage::info:
            if (w.stripCounts.valid() || w.stripRevision != w.revision) return;
            require(std::any_of(w.opened.result.tracks.begin(), w.opened.result.tracks.end(),
                                [](const Track &t) { return t.stripClips > 0; }), "Missing measured Strip clip counts");
            capture(w, output.getChildFile("03_main_ink.png"));
            for(auto [theme,file]:{std::pair{"Air","29_main_air.png"},{"Graphite","30_main_graphite.png"}}){
                w.setTheme(String(theme));capture(w,output.getChildFile(file));
            }
            w.setTheme("Ink");
            for(auto [locale,file]:{std::pair{"es","31_main_es.png"},{"zh-Hant","32_main_zh.png"}}){
                setLanguage(locale);w.setTheme("Ink");
                w.updateSummary();
                require(w.statusText() == (activeLanguage() == "es" ? "Análisis completado"_js : "分析完成"_js),
                        "Unexpected localised snapshot status: " + w.statusText());
                if (activeLanguage() == "zh-Hant") verifyChineseGlyphs();
                capture(w,output.getChildFile(file));
            }
            setLanguage("en");w.setTheme("Ink");w.updateSummary();
            {
                auto original=w.opened.result;
                for(auto& row:w.opened.result.tracks)if(row.name=="Kick In.wav"){
                    std::array<float,3> scores{.92f,.37f,.15f};
                    row.data=row.data.clone();put(row.data,"heard",heardTypes({"Snare drum","Tom-tom drum","Bass drum"},scores));
                    row.warnings.push_back({"Type","Review type",heardDescription(row),Warning::amber});
                }
                w.rebuild("Kick In.wav");
                auto menu=w.makeTrackMenu("Kick In.wav");
                struct MenuView final:juce::Component{
                    MenuView(juce::PopupMenu m,Style& s):items(std::move(m)),style(s){}
                    juce::PopupMenu items;Style& style;
                    void paint(Graphics& g)override{
                        style.drawPopupMenuBackground(g,getWidth(),getHeight());
                        int y=3;juce::PopupMenu::MenuItemIterator it(items);
                        while(it.next()){
                            auto& i=it.getItem();int h=i.isSeparator?9:26;Rectangle<int> box(1,y,getWidth()-2,h);y+=h;
                            if(i.isSectionHeader)caption(g,i.text,box.reduced(12,0),style.muted,13,true);
                            else style.drawPopupMenuItem(g,box,i.isSeparator,i.isEnabled,false,i.isTicked,i.subMenu!=nullptr,i.text,{},nullptr,nullptr);
                        }
                    }
                } contents(std::move(menu),w.style);
                int height=6;juce::PopupMenu::MenuItemIterator it(contents.items);while(it.next())height+=it.getItem().isSeparator?9:26;
                w.addAndMakeVisible(contents);contents.setBounds(292,175,305,height);
                capture(w,output.getChildFile("33_type_by_sound_menu.png"));w.removeChildComponent(&contents);
                w.opened.result=std::move(original);w.rebuild("Kick In.wav");
            }
            w.inspector.setInfo(false);
            capture(w, output.getChildFile("04_main_process_ink.png"));
            w.rebuild("Kick Out.wav");
            require(beatGrid(w.opened.result.music).bpm==120 && w.opened.result.music["key"].toString()=="C major" && enabled(w.track("Kick Out.wav")->plan["duiQi"]), "Musical header and measured mic alignment");
            for(auto& t:w.opened.result.tracks)require(value(t.plan["duiQi"])["option"].toString()!="USER","Unexpected manual alignment on "+t.name);
            {
                auto painted = [](auto &&self, juce::Component &c) -> bool {
                    if (c.getTitle().startsWith("EQ Tone ") && c.getWidth() > 0) {
                        auto tile = c.createComponentSnapshot(c.getLocalBounds());
                        std::set<juce::uint32> colours;
                        for (int y = 0; y < tile.getHeight(); ++y)
                            for (int x = 0; x < tile.getWidth(); ++x)
                                colours.insert(tile.getPixelAt(x, y).getARGB());
                        return colours.size() > 8;
                    }
                    for (auto *child : c.getChildren())
                        if (child->isVisible() && self(self, *child))
                            return true;
                    return false;
                };
                require(painted(painted, w.table), "EQ Tone value missing from track table");
            }
            capture(w, output.getChildFile("18_main_tempo_key.png"));
            {
                auto &list = *dynamic_cast<juce::TableListBox *>(w.table.getChildComponent(0));
                auto &head = list.getHeader();
                std::vector<int> visible;
                for (const auto &c : columns) {
                    if (head.isColumnVisible(c.id)) visible.push_back(c.id);
                    head.setColumnVisible(c.id, c.id == filename || c.id == channels || c.id == level ||
                                                c.id == ui::warnings || c.id >= gain);
                }
                list.updateContent();
                w.inspector.setInfo(true);
                capture(w, output.getChildFile("39_process_columns_info.png"));
                for (const auto &c : columns)
                    head.setColumnVisible(c.id, std::find(visible.begin(), visible.end(), c.id) != visible.end());
                w.inspector.setInfo(false);
            }
            w.rebuild("SN Top.wav");
            mainZaoYinMenDials = capture(w, output.getChildFile("08_main_process_m2.png"));
            require(mainZaoYinMenDials.size() == 5 && *std::min_element(mainZaoYinMenDials.begin(), mainZaoYinMenDials.end()) >= 80,
                    "Snare Gate requires five full-size dials, including SC Range");
            {
                auto area = w.inspector.waveArea();
                auto start = area.getRelativePoint(.25f, .5f).toFloat();
                auto end = area.getRelativePoint(.60f, .5f).toFloat();
                auto now = juce::Time::getCurrentTime();
                auto event = [&](juce::Point<float> at, bool dragged) {
                    return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at,
                                            juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, &w.inspector,
                                            &w.inspector, now, start, now, 1, dragged);
                };
                w.inspector.mouseDown(event(start, false));
                w.inspector.mouseDrag(event(end, true));
                w.inspector.mouseUp(event(end, true));
                auto anchor = w.player.position();
                require(std::abs(anchor / w.player.duration() - .25) < .01, "Waveform drag selects its start");
                w.rebuild("Kick In.wav");
                w.rebuild("SN Top.wav");
                require(w.player.position() == anchor, "Track remembers its audition stretch");
                capture(w, output.getChildFile("38_main_audition_stretch.png"));
                w.inspector.mouseDoubleClick(event(start, false));
                require(w.player.position() == 0., "Double click selects the entire waveform");
            }
            w.rebuild("Kick In.wav");
            w.inspector.setInfo(true);
            w.setTheme("Cream");
            capture(w, output.getChildFile("05_main_cream.png"));
            w.setTheme("Ink");
            warnings = std::make_unique<WarningsTable>(w.style, WarningsTable::Toggle{},
                                                       std::function<void(String)>{}, std::function<void()>{});
            warnings->setLookAndFeel(&w.style);
            warnings->setSize(width, height);
            warnings->update(w.opened.result);
            stage = Stage::warnings;
            break;
        case Stage::warnings:
            capture(*warnings, output.getChildFile("06_warnings_ink.png"));
            stage = Stage::editors;
            break;
        case Stage::editors: {
            constexpr std::pair<Page, const char *> pages[]{{Page::presets, "09_track_presets.png"},
                                                            {Page::quChuJingYin, "10_quChuJingYin.png"},
                                                            {Page::names, "11_output_names.png"},
                                                            {Page::render, "12_render_dialog.png"},
                                                            {Page::notes, "16_notes.png"},
                                                            {Page::duiQi, "17_duiQi_window.png"},
                                                            {Page::dengHuaQi, "19_dengHuaQi_window.png"},
                                                            {Page::xiaoFengQi, "20_xiaoFengQi_window.png"},
                                                            {Page::tiaoPingQi, "22_tiaoPingQi_window.png"},
                                                            {Page::cuHun, "23_cuHun.png"},
                                                            {Page::render, "24_render_options_m6.png"},
                                                            {Page::render, "25_render_options_m7.png"}};
            auto [page, filename] = pages[pageIndex];
            if (!editor) {
                auto ctx = w.editorContext();
                if (String(filename).startsWith("24_") || String(filename).startsWith("25_")) {
                    // Count-in example: retain the analysed beat grid and select the click delivery.
                    auto options = ctx.state["sessionOptions"].clone();
                    if (!options.isObject())
                        options = object();
                    auto cfg = object();
                    put(cfg, "destination", ctx.settings.home.getChildFile("render-fixture").getFullPathName());
                    put(cfg, "originals", true);
                    put(cfg, "liveChains", true);
                    if(String(filename)=="25_render_options_m7.png"){put(cfg,"liveSet",true);put(cfg,"aaf",true);}
                    put(cfg, "click", true);
                    put(cfg, "snapToGrid", true);
                    put(options, "render", cfg);
                    ctx.state = ctx.state.clone();
                    put(ctx.state, "sessionOptions", options);
                }
                if (page == Page::cuHun) {
                    HunYinQiDesk hunYinQiButton(ctx.review, {});
                    std::map<String, double> levels;
                    for (auto &t : ctx.review.tracks)
                        levels[t.name] = t.data["rms"];
                    hunYinQiButton.startFaders(levels);
                    hunYinQiButton.master = -8.;
                    for (auto &c : hunYinQiButton.channels)
                        if (c.id == "Kick In.wav") {
                            c.db = -8.;
                            c.pan = -.30;
                            c.moved = c.panEdited = true;
                        }
                    ctx.review.mix = hunYinQiButton.save();
                    ctx.state = ctx.state.clone();
                    put(ctx.state, "hunYinQi", ctx.review.mix);
                    RenderOptions options;
                    options.destination = ctx.settings.home.getChildFile("render-fixture");
                    ctx.rendered = renderSession(ctx.session, ctx.review, ctx.settings, options).folder;
                }
                if (page == Page::dengHuaQi || page == Page::tiaoPingQi)
                    ctx.selected = "Ldvox.wav";
                if (page == Page::xiaoFengQi)
                    ctx.selected = "SN Top.wav";
                if (page == Page::duiQi)
                    ctx.selected = "Kick Out.wav";
                if (page == Page::quChuJingYin)
                    ctx.selected = "Ldvox.wav";
                editor = makeEditor(std::move(ctx), page);
                editor->setLookAndFeel(&w.style);
                editor->setSize(width, height);
                return;
            }
            if (editor->preparing())
                return;
            if (page == Page::render) {
                bool requested = String(filename).startsWith("24_") || String(filename).startsWith("25_");
                bool compatible = !String(filename).startsWith("25_");
                int found = 0;
                for (auto *component : editor->getChildren())
                    if (auto *button = dynamic_cast<juce::ToggleButton *>(component)) {
                        if (button->getButtonText() == "Copy originals to muted folder") {
                            require(button->getToggleState() == requested, "Originals preference");
                            ++found;
                        } else if (button->getButtonText() == "Live FX chains in DAWproject") {
                            require(button->isEnabled() == compatible && button->getToggleState() == (requested && compatible),
                                    "Live chains preference and incompatible project formats");
                            ++found;
                        }
                    }
                require(found == 2, "Render delivery options present");
            }
            if (page == Page::cuHun) {
                auto &panel = dynamic_cast<HunYinQiPanel &>(*editor);
                if (panel.filling())
                    return;
                require(panel.strips.size() > 10, "Rough mix fixture requires two rows");
                auto kick = std::find_if(panel.desk.channels.begin(), panel.desk.channels.end(),
                                         [](auto &c) { return c.id == "Kick In.wav"; });
                require(kick != panel.desk.channels.end() && kick->db == -8. && kick->pan == -.3 &&
                            panel.desk.master == -8.,
                        "Rough mix lost the saved desk");
                meterDesk(panel);
                require(panel.player.meter.masterVu(panel.ctx.settings.vuZero) < 2.5,
                        "Rough mix fixture VU pinned");
            }
            capture(*editor, output.getChildFile(filename));
            if(page==Page::dengHuaQi||page==Page::xiaoFengQi)checkToneDecisions(page);
            editor.reset();
            if (++pageIndex == (int)std::size(pages))
                stage = Stage::mix;
            break;
        }
        case Stage::mix: {
            if (!mix) {
                auto ctx = w.editorContext();
                HunYinQiDesk desk(ctx.review, {});
                desk.addPart(2.5, "Verse");
                desk.addPart(5.75);
                put(ctx.state, "hunYinQi", desk.save());
                ctx.live = {};
                mix = std::make_unique<HunYinQiPanel>(std::move(ctx));
                mix->setLookAndFeel(&w.style);
                mix->setSize(width, height);
                return;
            }
            if (mix->preparing()) {
                require(!mix->play.isEnabled() && mix->openingBar.isVisible(), "First mixer opening must show loading and withhold playback");
                if (!capturedMixLoading) {
                    capture(*mix, output.getChildFile("40_mixer_first_open.png"));
                    capturedMixLoading = true;
                }
                return;
            }
            require(capturedMixLoading && mix->desk.started, "First mixer stretch requires starting faders");
            require(mix->desk.channels.size() >= 10, "Missing Mixer channels");
            if (!changedStretch && !mix->filling()) {
                changedStretch = true;
                mix->desk.stretch = clampStretch({1., 6.}, mix->desk.duration);
                mix->request();
                mix->timerCallback();
            }
            if (!capturedMix && mix->filling()) {
                require(mix->progressDot.isVisible() && mix->desk.primary >= 0,
                        "Missing active section or selected channel");
                // Drive the normal audio callback into RAM. The off-screen fixture never opens an audio
                // device.
                meterDesk(*mix);
                require(capture(*mix, output.getChildFile("13_hunYinQi_ink.png")) == mainZaoYinMenDials,
                        "Gate dials differ between the main window and Mixer");
                capturedMix = true;
                return;
            }
            if (!capturedMix || mix->filling())
                return;
            w.setTheme("Cream");
            mix->sendLookAndFeelChange();
            capture(*mix, output.getChildFile("14_hunYinQi_cream.png"));
            w.setTheme("Ink");
            mix->sendLookAndFeelChange();
            mix->select(1,juce::ModifierKeys{});
            capture(*mix,output.getChildFile("21_hunYinQi_dengHuaQi_curve.png"));
            mix->openExportMenu();
            capture(*mix, output.getChildFile("15_hunYinQi_export_menu.png"));
            mix.reset();
            checkDeskDecisions();
            stage = Stage::copies;
            break;
        }
        case Stage::copies:{
            if(!mix){
                auto& r=w.opened.result;auto* t=w.track("SN Top.wav");require(t!=nullptr,"Missing snare fixture");
                auto next=w.opened.state.clone();addCopy(next,r,*t,false,false);auto id=addCopy(next,r,*t,true,true);
                auto bundle=fixture::vst3Bundle("QianZouProbe");
                auto record=scanVst(bundle,w.settings);require(record["entries"].size()==1,"Fixture scan: "+record["error"].toString());
                auto chain=xiaoGuoQiChuanJieDefaults();put(chain,"enabled",true);put(chain,"name","Parallel colour");auto slot=record["entries"][0].clone();put(slot,"os",2);
                auto values=object();for(int i=0;i<slot["parameters"].size();++i){auto p=slot["parameters"][i];if(p["name"].toString()=="Drive")put(values,p["id"].toString(),.35);}
                put(slot,"values",values);put(chain,"plugins",juce::Array<var>{slot});auto e=next.getProperty(id,{});put(e,"xiaoGuoQiChuanJie",chain);
                w.opened.state=next;applyPlans(r,w.opened.session,next);w.rebuild(id);w.inspector.setInfo(false);
                capture(w,output.getChildFile("27_main_duplicates.png"));auto ctx=w.editorContext();ctx.selected=id;ctx.live={};
                editor=makeEditor(ctx,Page::xiaoGuoQiChuanJie);editor->setLookAndFeel(&w.style);editor->setSize(width,height);
                mix=std::make_unique<HunYinQiPanel>(ctx);mix->setLookAndFeel(&w.style);mix->setSize(width,height);
                for(int i=0;i<(int)mix->desk.channels.size();++i)if(mix->desk.channels[i].id==id)mix->select(i,juce::ModifierKeys{},false);
                return;
            }
            if(mix->preparing()||mix->filling())return;
            if(editor->preparing())return;
            capture(*editor,output.getChildFile("26_xiaoGuoQiChuanJie_window.png"));editor.reset();
            require(mix->track(mix->desk.primary)&&mix->track(mix->desk.primary)->fxCopy&&!mix->imageBox.isEmpty(),"FX copy selection");
            require(mix->section->xiaoGuoQiChuanJieNotice.isEmpty(),mix->section->xiaoGuoQiChuanJieNotice);
            meterDesk(*mix);capture(*mix,output.getChildFile("28_hunYinQi_fx_copy.png"));mix.reset();
            captureM10();stage=Stage::done;break;
        }
        case Stage::done:
            break;
        }
    }
    void captureM10() {
        fixture::CloseDrums drums(w.settings,w.settings.home.getChildFile("Close drums"));
        w.opened.session=drums.session;w.opened.state=drums.state;w.opened.data=drums.analysis;
        w.opened.result=review(drums.session,drums.analysis,{},drums.state);
        w.rebuild("Kick.wav");w.inspector.setInfo(false);
        require(enabled(w.track("Kick.wav")->plan["quLouYin"]),"Missing measured Bleed reduction proposal");
        bool readout=false;
        for(auto* card:w.inspector.getChildren())if(card->getName()=="quLouYin" && card->isVisible() && card->getWidth()>0)
            for(auto* field:card->getChildren())if(auto* b=dynamic_cast<juce::TextButton*>(field);b && b->isVisible() && b->getWidth()>0 && b->getButtonText().endsWith("dBFS"))readout=true;
        require(readout,"Bleed reduction before/after readout has no bounds");
        int xiaoGuoQiChuanJieDials = 0;
        for (auto* card : w.inspector.getChildren()) {
            if (!card->isVisible() || card->getName() != "xiaoGuoQiChuanJie") continue;
            for (auto* child : card->getChildren()) {
                auto* knob = dynamic_cast<ProposalKnob*>(child);
                if (!knob || !knob->isVisible()) continue;
                auto layout = knob->getLookAndFeel().getSliderLayout(*knob);
                require(layout.textBoxBounds.getHeight() == knob->getTextBoxHeight() &&
                        !layout.sliderBounds.isEmpty() && card->getLocalBounds().contains(knob->getBounds()) &&
                        knob->getLocalBounds().contains(layout.textBoxBounds), "FX chain clips a dial or its value");
                ++xiaoGuoQiChuanJieDials;
            }
        }
        require(xiaoGuoQiChuanJieDials == 2, "FX chain Mix and Gain in must be visible");
        capture(w,output.getChildFile("34_quLouYin.png"));
        auto ctx=w.editorContext();auto rack=xiaoGuoQiChuanJieDefaults(), slot=baoHeQiSlot();
        auto b=slot["B"];put(b,"drive",16.);put(b,"tone",-2.);put(b,"character","Firm");put(slot,"bank","B");
        put(rack,"plugins",juce::Array<var>{slot});put(rack,"enabled",true);put(rack,"name","Drum colour");
        auto entry=object();put(entry,"xiaoGuoQiChuanJie",rack);put(ctx.state,"Kick.wav",entry);
        applyPlans(ctx.review,ctx.session,ctx.state);
        auto panel=makeXiaoGuoQiChuanJieEditor(ctx,Page::xiaoGuoQiChuanJie);panel->setLookAndFeel(&w.style);panel->setSize(width,height);
        capture(*panel,output.getChildFile("35_baoHeQi_ab.png"));panel.reset();
        ai::Config config;config.enabled=true;require(ai::savePreferences(w.settings,config),"AI fixture settings");
        AiServices fake;
        fake.key=[](auto){return String("fixture-token-never-displayed");};
        fake.transport=[](const auto&,const auto&){
            auto ops=juce::JSON::fromString(R"({"operations":[{"track":"Snare.wav","parameter":"zaoYinMen.range","value":24},{"track":"Kick.wav","parameter":"hpf.hz","value":52},{"track":"Kick.wav","parameter":"unknown.control","value":4}]})");
            auto part=object();put(part,"type","text");put(part,"text",juce::JSON::toString(ops,true));
            auto response=object();put(response,"content",juce::Array<var>{part});put(response,"stop_reason","end_turn");
            return ai::Reply{200,juce::JSON::toString(response,true)};
        };
        AiPanel command(ctx,ai::Task::command,false,fake);command.setSize(width,height);
        for(auto* child:command.getChildren())if(auto* field=dynamic_cast<juce::TextEditor*>(child);field && field->getName()=="AI request")
            field->setText("Reduce the low end on the kick and gate the snare harder.",false);
        command.preview();command.confirm();
        while(command.pending()){command.collect();juce::Thread::sleep(1);}
        StringArray checkedRows, droppedRows;
        auto collectRows=[&](auto&& self, juce::Component& parent) -> void {
            if(auto* b=dynamic_cast<juce::ToggleButton*>(&parent); b && b->isVisible())
                (b->isEnabled() ? checkedRows : droppedRows).add(b->getButtonText());
            for(auto* child:parent.getChildren()) self(self,*child);
        };
        collectRows(collectRows,command);
        auto hz = value(w.track("Kick.wav")->plan["hpf"])["hz"];
        auto range = value(w.track("Snare.wav")->plan["zaoYinMen"])["range"];
        require(checkedRows.contains("Kick.wav · HPF "_js + unitLabel(hz," Hz") + " → 52 Hz"_js) &&
                checkedRows.contains("Snare.wav · Gate range "_js + unitLabel(range," dB") + " → 24.0 dB"_js),
                "Confirmation rows must show the current and proposed values with units");
        require(droppedRows.joinIntoString(" ").contains("Unknown parameter"),"Missing dropped operation");
        capture(command,output.getChildFile("36_ai_command_confirm.png"));
        AiPanel settings(ctx,ai::Task::command,true,fake);settings.setSize(width,height);settings.preview();
        bool masked=false;
        for(auto* child:settings.getChildren())if(auto* field=dynamic_cast<juce::TextEditor*>(child);field && field->getPasswordCharacter()!=0)
            masked=field->getText().isEmpty();
        require(masked,"Settings must mask saved credentials");
        capture(settings,output.getChildFile("37_ai_settings.png"));
    }
};

int run(const String &path) {
    initialiseConsoleApp();
    auto output = File::getCurrentWorkingDirectory().getChildFile(path);
    require(output.createDirectory().wasOk(), "Cannot create " + output.getFullPathName());
    juce::TemporaryFile scratch(output.getChildFile("qianzou-fixture"));
    auto settings = Settings::load(scratch.getFile().getChildFile("profile"));
    settings.library = scratch.getFile().getChildFile("Studio library");
    auto session = settings.library.getChildFile("Glass Harbour");

    fixture::writeSession(session);
    require(session.getChildFile("Recording notes.md").replaceWithText("Glass Harbour\nTempo 120 BPM, 4/4, in C major.\nThe chorus starts at 0:04.\nUse take 3. Don't use take 2."),"Write session notes");

    juce::ScopedJuceInitialiser_GUI juce;

    Style style;

    style.apply(false);

    Workbench workbench(style, std::move(settings));
    workbench.setLookAndFeel(&style);

    workbench.setSize(width, height);

    SnapshotCapture(workbench, output, session).run();
    return 0;
}
} // namespace qianzou::ui

#if JUCE_WINDOWS
int wmain(int argc, wchar_t *argv[]) {
#if defined(_WIN32)
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#endif

#else
int main(int argc, char *argv[]) {
#endif
    if (argc != 2) {
        std::cerr << "Usage: qianzou_snapshot <outDir>\n";
        return 2;
    }
    try {
#if JUCE_WINDOWS
        return qianzou::ui::run(juce::String(argv[1]));
#else
        return qianzou::ui::run(qianzou::fixture::snapshotOutputPath(argv[1]));
#endif
    } catch (const std::exception &e) {
        std::cerr << "Snapshot failed: " << e.what() << '\n';
        return 1;
    }
}
