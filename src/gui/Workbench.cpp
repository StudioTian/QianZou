#include "Workbench.h"
#include "core/RenderMedia.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <future>

namespace qianzou::ui {
using Safe = juce::Component::SafePointer<Workbench>;
namespace {
void label(juce::Label &l, String text, float height, bool bold = false) {
    l.setText(text, juce::dontSendNotification);
    l.setFont(font(height, bold));
    l.setBorderSize(juce::BorderSize<int>(0, 3, 0, 3));
    l.setInterceptsMouseClicks(false, false);
}
bool ready(auto &future) {
    return future.valid() && future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}
} // namespace
Workbench::Workbench(Style &s, Settings prefs)
    : style(s), settings(std::move(prefs)), picker("Choose a session", Tool::picker, s),
      libraryButton("Library", Tool::library, s), analyze("Analyze", Tool::analyze, s),
      duiQiButton("Align", Tool::duiQi, s), presets("Track Presets", Tool::presets, s),
      fx("FX chains", Tool::xiaoGuoQiChuanJieList, s), hunYinQiButton("Mixer", Tool::hunYinQi, s), render("Render", Tool::render, s),
      cuHun("Rough mix", Tool::cuHun, s), settingsButton("Settings", Tool::settings, s),
      overflow("More", Tool::more, s), play("Play or stop original", Tool::play, s),
      table(s, opened.result, settings.columns, settings.maxBoost), inspector(s, player, settings.maxBoost), overlay(s) {
    addAndMakeVisible(surface);
    player.useTimeline();
    inspector.loopChanged = [this](bool on) { loopPreview = on; player.setLoop(on); };
    addChildComponent(overlay);
    for (juce::Component *c : std::initializer_list<juce::Component *>{
             &picker,    &libraryButton, &analyze,        &duiQiButton,    &presets,    &fx,
             &hunYinQiButton,      &render,        &cuHun,          &settingsButton, &overflow,   &before,
             &after,     &yinLiangPiPei,         &play,           &tempo,          &key,        &headerSummary,
             &preset,    &notes,         &warningsButton, &hideButton,     &summary,    &closeSummary,
             &cardTitle, &cardMessage,   &files,          &cardAction,     &cardSecond, &table,
             &inspector,&openOutput,&abortRender})
        surface.addAndMakeVisible(c);
    before.setToggleState(true, juce::dontSendNotification);
    before.setTooltip("Audition the original recording");
    before.onClick = [this] {
        wantAfter = false;
        player.compare(false, wantYinLiangPiPei);
        refresh();
    };
    after.onClick = [this] {
        if (auto *t = track(selectedName)) {
            wantAfter = true;
            prepareListen(*t, opened.result, true, wantYinLiangPiPei, loopPreview, false);
            refresh();
        }
    };
    yinLiangPiPei.onClick = [this] {
        wantYinLiangPiPei = !wantYinLiangPiPei;
        player.compare(wantAfter, wantYinLiangPiPei);
        refresh();
    };
    fx.onClick = inspector.xiaoGuoQiChuanJieWindow = table.xiaoGuoQiChuanJieWindow = [this]{player.stop();showEditor(Page::xiaoGuoQiChuanJie);};
    table.layoutChange=[this](String id,bool stereo){save(id,{{"stereo",stereo}});};
    presets.onClick = [this] { showEditor(Page::presets); };
    hunYinQiButton.onClick = [this] {
        player.stop();
        showEditor(Page::hunYinQi);
    };
    cuHun.onClick=[this]{player.stop();showEditor(Page::cuHun);};
    inspector.tiaoPingQiWindow=[this]{player.stop();showEditor(Page::tiaoPingQi);};
    render.onClick = [this] { showEditor(Page::render); };
    table.names = [this] { showEditor(Page::names); };
    duiQiButton.onClick = table.openDuiQi = inspector.duiQiWindow = [this] { player.stop(); showEditor(Page::duiQi); };
    notes.onClick = [this] { showEditor(Page::notes); };
    inspector.dengHuaQiWindow = [this](bool clip){player.stop();showEditor(clip?Page::xiaoFengQi:Page::dengHuaQi);};
    table.columnEditor = [this](int id) {
        if (!track(selectedName)) return;
        player.stop();
        showEditor(id == output ? Page::names : detailPage(processKey(id)));
    };
    table.showProcess = [this] { inspector.setInfo(false); };
    table.rename = [this](String name, String value) { save(name, {{"handName", value}}); };
    table.toggleWarning = [this](const WarningRow &row, bool on) { toggleWarning(row, on); };
    inspector.quChuJingYinWindow = [this] { showEditor(Page::quChuJingYin); };
    table.operation = inspector.edit = [this](String name, String key, var u) { editOperation(name, key, u); };
    openOutput.onClick = [this] {
        if (lastOutput.isDirectory())
            lastOutput.startAsProcess();
    };
    abortRender.onClick = [this] { cancelRender = true; };
    play.setTitle("Play or stop original");
    play.setTooltip("Play or stop selected original (Space)");
    picker.onClick = [this] { showPicker(); };
    libraryButton.onClick = [this] { libraryMenu(); };
    analyze.onClick = [this] { startAnalysis(); };
    settingsButton.onClick = [this] { settingsMenu(); };
    overflow.onClick = [this] {
        juce::PopupMenu menu;
        int id = 1;
        for (auto *b : {&duiQiButton, &presets, &fx, &hunYinQiButton, &render, &cuHun})
            menu.addItem(b->getButtonText(),b->isEnabled(),false,[button=juce::Component::SafePointer<ToolButton>(b)]{if(button)button->triggerClick();});
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&overflow));
    };
    play.onClick = [this] { playOriginal(); };
    warningsButton.onClick = [this] { showWarnings(); };
    hideButton.onClick = [this] {
        hideInactive = !hideInactive;
        rebuild(selectedName);
    };
    closeSummary.setTitle("Close session summary");
    closeSummary.onClick = [this] {
        settings.summary = false;
        saveSettings();
        refresh();
    };
    files.setMultiLine(true);
    files.setReadOnly(true);
    files.setScrollbarsShown(true);
    files.setName("Session files");
    files.setFont(font(14));
    files.setCaretVisible(false);
    cardAction.onClick = [this] {
        if (hasSession() && opened.pending && opened.session.error.isEmpty())
            startAnalysis();
        else if (library.empty())
            chooseLibrary();
        else
            showPicker();
    };
    cardSecond.onClick = [this] {
        if (hasSession())
            showPicker();
        else
            openLast();
    };
    overlay.cancel.onClick = [this] {
        if (job && job->progress().canCancel()) {
            job->cancel();
            overlay.cancel.setEnabled(false);
            overlay.cancel.setButtonText("Cancelling…"_js);
        }
    };
    table.selected = [this](String name) { selectTrack(name); };
    table.editType = [this](String name) { editType(name); };
    table.context = [this](String name) { trackMenu(name); };
    table.change = [this](String name, Column id, bool on) { changeSwitch(name, id, on); };
    table.onColumns = [this](String value) {
        settings.columns = value;
        saveSettings();
    };
    label(tempo, "♩  —"_js, 15, true);
    label(key, "Key  —"_js, 14);
    for (auto *field : {&tempo, &key}) {
        field->setEditable(false, true);
        field->setWantsKeyboardFocus(true);
        field->setMouseCursor(juce::MouseCursor::PointingHandCursor);
        field->setInterceptsMouseClicks(true, false);
    }
    auto chooseMusic = [this](bool isTempo) {
        auto &field = isTempo ? tempo : key;
        auto music = opened.result.music;
        auto self = SafePointer<Workbench>(this);
        juce::PopupMenu menu;
        for (bool measured : {false, true}) {
            auto setting = measured ? music[isTempo ? "measuredBpm" : "measuredKey"]
                                    : music["notes"][isTempo ? "bpm" : "key"];
            auto source = measured ? "detected" : "from Notes";
            auto label = isTempo ? String((double)setting, 1) + " BPM" : keyLetters(setting.toString());
            if (!isTempo && setting.toString().contains("mode unclear")) label = displayText("Not clearly major or minor");
            bool available = isTempo ? (double)setting > 0 : label.isNotEmpty();
            menu.addItem(displayText(measured ? "Measured" : "Notes") + (available ? "   " + label : String{}),
                         available, music[isTempo ? "tempoSource" : "keySource"] == source,
                         [self, isTempo, source] { if (self) self->setTiming(isTempo, source); });
        }
        if (isTempo) {
            for (double factor : {.5, 2.}) {
                double bpm = (double)music["bpm"] * factor;
                menu.addItem(displayText(factor < 1 ? "Half tempo" : "Double tempo") + "   " + String(bpm, 1),
                             bpm >= 30 && bpm <= 320, false,
                             [self, bpm] { if (self) self->setTiming(true, "manual", bpm); });
            }
        }
        menu.addItem(displayText(isTempo ? "Enter tempo…"_js : "Enter key…"_js), [self, isTempo] {
            if (self) (isTempo ? self->tempo : self->key).showEditor();
        });
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&field));
    };
    tempo.menu = [chooseMusic] { chooseMusic(true); };
    key.menu = [chooseMusic] { chooseMusic(false); };
    for (bool isTempo : {true, false}) {
        auto &field = isTempo ? tempo : key;
        field.onEditorShow = [this, isTempo] {
            auto *e = (isTempo ? tempo : key).getCurrentTextEditor();
            auto v = opened.result.music[isTempo ? "bpm" : "key"].toString();
            e->setText(isTempo ? displayText(v) : keyLetters(v), false);
            e->selectAll();
        };
        field.onTextChange = [this, isTempo] {
            auto text = (isTempo ? tempo : key).getText().trim();
            auto number = text.replaceCharacter(',', '.');
            double bpm = number.getDoubleValue();
            if (isTempo && number.containsOnly("0123456789.") && number.indexOfChar('.') == number.lastIndexOfChar('.') && bpm >= 30 && bpm <= 320)
                setTiming(true, "manual", bpm);
            else if (!isTempo && keyLetters(text).isNotEmpty())
                setTiming(false, "manual", keyLetters(text));
            refresh();
        };
    }
    label(preset, "Standard", 14, true);
    label(cardTitle, "Choose a session", 24, true);
    label(cardMessage, {}, 14);
    label(summary, {}, 13);
    label(headerSummary, {}, 14);
    setWantsKeyboardFocus(true);
    setSize(1280, 780);
    refresh();
    startTimerHz(24);
    if (settings.library != File{}) startScan(false);
}
Workbench::~Workbench() {
    if(aiWindow) delete aiWindow.getComponent();
    stopTimer();
    stopping = true;
    cancelRender = true;
    editor.reset();
    if (progressDialog)
        delete progressDialog.getComponent();
    if (exporting.valid())
        exporting.wait();
    warningsWindow.reset();
    chooser.reset();
    if (job) job->cancel();
    if (planning.valid()) planning.wait();
    if (stripCounts.valid()) stripCounts.wait();
    if (audition.valid()) audition.wait();
    if (scan.valid()) scan.wait();
    if (opening.valid()) opening.wait();
    job.reset();
}
bool Workbench::busy() const { return job || scan.valid() || opening.valid(); }
const Track *Workbench::track(const String &name) const {
    for (auto &t : opened.result.tracks)
        if (t.name == name) return &t;
    return nullptr;
}
void Workbench::setTiming(bool isTempo, String source, var setting) {
    auto next = copyObject(opened.state), timing = copyObject(next["timing"]);
    auto name = isTempo ? "bpm" : "key";
    timing.getDynamicObject()->removeProperty(name);
    put(timing, isTempo ? "tempoSource" : "keySource", source);
    if (!setting.isVoid()) put(timing, name, setting);
    put(next, "timing", timing);
    commitDraft(opened.state, next);
}
void Workbench::saveSettings() {
    if (!settings.save())
        message = displayMessage("Could not save {0}", {settings.home.getChildFile("settings.yaml").getFullPathName()});
    repaint(statusBox);
}
void Workbench::startScan(bool showPickerAfter) {
    if (busy()) return;
    reopen = hasSession() ? opened.session.source : File{};
    pickAfterScan = showPickerAfter;
    scan = std::async(std::launch::async, [this, s = settings] {
        return scanLibrary(s.library, s, [this] { return stopping.load(); });
    });
    message = "Reading library…"_js;
    refresh();
}
void Workbench::chooseLibrary() {
    if (busy()) return;
    chooser = std::make_unique<juce::FileChooser>(displayText("Open library"), settings.library, "", true);
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                         [self = Safe(this)](const juce::FileChooser &fc) {
                             if (!self) return;
                             auto dir = fc.getResult();
                             if (!dir.isDirectory()) return;
                             if (self->settings.library != dir) {
                                 self->selectTrack({});
                                 self->warningsWindow.reset();
                                 self->opened = {};
                                 self->analysed = false;
                                 self->library.clear();
                                 self->settings.library = dir;
                                 self->saveSettings();
                             }
                             self->startScan(true);
                         });
}
void Workbench::showPicker() {
    if (busy()) return;
    if (library.empty()) {
        chooseLibrary();
        return;
    }
    auto panel = std::make_unique<SessionPicker>(style, library, settings, opened.session.source, [self = Safe(this)](File file) {
        if (self) self->open(file);
    }, [self = Safe(this)](Session session, SessionAction action, int index) {
        if (self) self->manageSession(std::move(session), action, index);
    });
    auto *content = panel.get();
    auto &bubble = juce::CallOutBox::launchAsynchronously(std::move(panel),
                                                          getLocalArea(&picker, picker.getLocalBounds()), this);
    bubble.setDismissalMouseClicksAreAlwaysConsumed(true);
    content->focusSearch();
}
void Workbench::openLast() {
    if (settings.lastSession == File{}) return;
    if (!settings.lastSession.exists()) {
        message = displayMessage("Last session is missing · {0}"_js, {settings.lastSession.getFullPathName()});
        repaint();
        return;
    }
    open(settings.lastSession);
}
void Workbench::open(const File &source, bool refreshMusic) {
    if (busy() || exporting.valid()) return;
    if (editor && editor->panel->dirty()) {
        editor->closeButtonPressed();
        return;
    }
    editor.reset();
    if(aiWindow) delete aiWindow.getComponent();
    aiHistory.clear();
    currentPlan = ++revision;
    replanPending = false;
    lastOutput = File{};
    Session session{source, !source.isDirectory()};
    for (auto &item : library)
        if (item.source == source) {
            session = item;
            break;
        }
    selectTrack({});
    inspector.clearStretches();
    warningsWindow.reset();
    hideInactive = false;
    analysed = false;
    opened = {};
    opening = std::async(std::launch::async, [this, session = std::move(session), s = settings, refreshMusic]() mutable {
        saves.flush();
        return openCached(std::move(session), s, [this] { return stopping.load(); }, refreshMusic);
    });
    message = displayMessage("Opening {0}…"_js, {source.getFileName()});
    refresh();
}
void Workbench::startAnalysis() {
    if (busy() || !hasSession() || opened.session.error.isNotEmpty()) return;
    player.select({});
    warningsWindow.reset();
    currentPlan = ++revision;
    job = std::make_unique<AnalysisJob>(opened.session, settings, opened.state);
    overlay.cancel.setEnabled(true);
    overlay.cancel.setButtonText("Cancel");
    overlay.update(job->progress());
    message = displayMessage("Analyzing {0}…"_js, {opened.session.source.getFileName()});
    refresh();
    if (overlay.cancel.isShowing()) overlay.cancel.grabKeyboardFocus();
}
void Workbench::timerCallback() {
    player.serviceTimeline();
    pollProcessing();
    if (ready(scan)) {
        library = scan.get();
        message = library.empty() ? "No sessions found in this library"
                                  : displayMessage("{0} sessions in library", {String((int)library.size())});
        bool found = false;
        for (auto &s : library)
            if (s.source == reopen) {
                found = true;
                break;
            }
        if (found)
            open(reopen);
        else {
            if (reopen != File{}) {
                selectTrack({});
                warningsWindow.reset();
                opened = {};
                analysed = false;
            }
            refresh();
            if (pickAfterScan && !library.empty()) showPicker();
        }
    }
    if (ready(opening)) {
        opened = opening.get();
        lastOutput=renderedFolder(opened.session,opened.state);
        auto &ss = opened.session;
        analysed = !opened.pending && !opened.data.empty() && ss.error.isEmpty();
        settings.lastSession = ss.source;
        message = analysed ? "Opened cached analysis" : ss.error.isNotEmpty() ? ss.error : "Session ready";
        if (openNotice.isNotEmpty() && ss.error.isEmpty()) message = openNotice;
        openNotice.clear();
        if (opened.state.isObject() && !markSessionOpened(settings, ss, opened.state)) message = "Could not save session state";
        saveSettings();
        for (auto &item : library)
            if (item.source == ss.source) {
                item = ss;
                break;
            }
        rebuild({});
    }
    if (job) {
        auto p = job->progress();
        overlay.update(p);
        if (p.done) {
            if (!p.cancelled && p.error.isEmpty()) {
                opened.session = std::move(job->session);
                opened.data = std::move(job->measurements);
                opened.result = std::move(job->result);
                opened.pending = 0;
                analysed = !opened.data.empty();
                message = analysed ? "Analysis complete" : "No readable tracks";
                for (auto &[name, d] : opened.data)
                    if (d.hasProperty("cacheError")) {
                        message = displayMessage("{0} · {1}"_js, {displayText(d["cacheError"].toString()), name});
                        break;
                    }
            } else
                message = p.error;
            job.reset();
            if (p.cancelled) {
                auto source = opened.session.source;
                open(source);
                openNotice = "Analysis cancelled · completed tracks are cached"_js;
            } else {
                auto preferred = selectedName;
                selectedName.clear();
                rebuild(preferred);
            }
        }
    }
    if (analyze.isEnabled() && !analysed) {
        analyze.pulse = .5f + .5f * (float)std::sin(juce::Time::getMillisecondCounterHiRes() / 400.);
        analyze.repaint();
    }
    if (busy()) repaint(statusBox);
    inspector.tick();
    play.setToggleState(player.playing(), juce::dontSendNotification);
}
void Workbench::selectTrack(const String &name) {
    const auto *t = track(name);
    bool changed = name != selectedName;
    if (changed) {
        ++auditionRevision;
        previewSectionReady = false;
        auditionDue = t && analysed ? juce::Time::getMillisecondCounterHiRes() + 300. : 0.;
        pendingAudition = {};
        listenOnReady = false;
        bool resume = player.playing();
        auto pos = player.position();
        if (const auto *old = track(selectedName)) pos += double(old->plan["timelineStart"]);
        selectedName = name;
        xiaoGuoQiChuanJieNotice.clear();
        auto r = player.select(t ? opened.session.trackRoot.getChildFile(t->sourceName()) : File{},
                               t ? seconds(t->data) : 0.);
        inspector.select(t);
        if (t) inspector.restoreStretch(std::max(0., double(t->data["firstNote"]) - .1));
        if (r.failed())
            message = r.getErrorMessage();
        else if (resume && t) {
            player.seek(pos - double(t->plan["timelineStart"]));
            auto played = player.toggle();
            if (played.failed()) message = played.getErrorMessage();
        }
    }
    if (!changed) inspector.select(t);
    inspector.setParts(sessionMarkers(opened.result.music, opened.result.mix), t ? double(t->plan["timelineStart"]) : 0.);
    if (changed && t && analysed && (wantAfter || (player.playing() && wantYinLiangPiPei)))
        prepareListen(*t, opened.result, wantAfter, wantYinLiangPiPei, loopPreview, false);
    play.setEnabled(t && !busy() && player.duration() > 0);
    before.setEnabled(play.isEnabled());
    repaint(statusBox);
}
void Workbench::playOriginal() {
    if (!play.isEnabled()) return;
    auto r = player.toggle();
    if (r.wasOk() && player.playing() && analysed)
        if (auto *t = track(selectedName))
            prepareListen(*t, opened.result, wantAfter, wantYinLiangPiPei, loopPreview, false);
    if (r.failed()) message = r.getErrorMessage();
    play.setToggleState(player.playing(), juce::dontSendNotification);
    repaint(statusBox);
}
bool Workbench::keyPressed(const juce::KeyPress &keyPress) {
    if(keyPress.getModifiers().isCtrlDown() && keyPress.getKeyCode()=='Z' && !aiHistory.empty()) return undoAi();
    if(keyPress.getModifiers().isCtrlDown() && (keyPress.getKeyCode()=='R'||keyPress.getKeyCode()=='r') && render.isEnabled()){
        showEditor(Page::render);return true;
    }
    if (keyPress == juce::KeyPress::spaceKey && play.isEnabled()) {
        playOriginal();
        return true;
    }
    if (keyPress == juce::KeyPress::escapeKey && !busy() && hasSession() && !analysed) {
        showPicker();
        return true;
    }
    return false;
}
void Workbench::rebuild(const String &preferred) {
    String name = preferred;
    table.rebuild(hideInactive, name);
    updateSummary();
    if (warningsWindow) warningsWindow->content->update(opened.result);
    refresh();
}
void Workbench::updateSummary() {
    auto &r = opened.result;
    if (r.tracks.empty()) {
        summaryText.clear();
        return;
    }
    int included = 0, issues = 0, plans = 0;
    StringArray details;
    for (auto &t : r.tracks) {
        if (t.removed) continue;
        if (t.enabled) ++included;
        for (auto &w : t.warnings) {
            if (w.checked)
                ++plans;
            else if (w.severity != Warning::grey)
                ++issues;
            details.add(t.name + " · "_js + displayText(w.name) + " · "_js + displayText(w.checked ? w.action : w.detail));
        }
    }
    summaryText = displayMessage("{0} included   ·   {1} planned fixes   ·   {2} to review"_js,
                                 {String(included), String(plans), String(issues)});
    if (!details.isEmpty()) summaryText += "     " + details[0];
    summary.setTooltip(details.joinIntoString("\n"));
    summary.setInterceptsMouseClicks(true, false);
    summary.setText(summaryText, juce::dontSendNotification);
    headerSummary.setText(sessionSummary(r), juce::dontSendNotification);
    warningsButton.setButtonText(displayMessage("⚠  {0} Warnings"_js, {String((int)warningRows(r).size())}));
}
void Workbench::refresh() {
    bool idle = !busy(), review = analysed && hasSession(), session = hasSession();
    surface.setEnabled(!job);
    overlay.setVisible(job != nullptr);
    auto libraryName = settings.library.getFileName();
    if (settings.library == File{} || libraryName == "Library") picker.small = TRANS("Library");
    else if (libraryName == "Studio library") picker.small = TRANS("Studio library");
    else picker.small = libraryName;
    picker.setButtonText(session ? opened.session.title(true) : String("Choose a session"));
    picker.repaint();
    picker.setEnabled(idle && !exporting.valid());
    libraryButton.setEnabled(idle && !exporting.valid());
    analyze.setEnabled(idle && session && opened.session.error.isEmpty() && (opened.pending || review));
    if (review || !analyze.isEnabled()) {
        analyze.pulse = 0;
        analyze.repaint();
    }
    before.setEnabled(idle && review && player.duration() > 0);
    after.setEnabled(before.isEnabled());
    yinLiangPiPei.setEnabled(before.isEnabled());
    after.setToggleState(wantAfter, juce::dontSendNotification);
    after.setButtonText(wantAfter && audition.valid() && !previewSectionReady ? "B…"_js : String("AFTER"));
    before.setToggleState(!wantAfter, juce::dontSendNotification);
    yinLiangPiPei.setToggleState(wantYinLiangPiPei, juce::dontSendNotification);
    auto music = opened.result.music;
    auto grid = beatGrid(music);
    if (!tempo.isBeingEdited()) {
        auto tempoText = grid.bpm > 0
                             ? displayText(String(grid.bpm, 1)) + "  " + String(grid.numerator) + "/" + String(grid.denominator)
                         : music.hasProperty("bpm") ? displayMessage("≈ {0} (variable)"_js, {displayText(String((double)music["bpm"], 1))})
                                                    : dash;
        if (grid.bpm > 0 && (double)music["measuredBpm"] > 0 && !(bool)music["measuredFixed"])
            tempoText = "≈ "_js + tempoText;
        if (music["tempoSource"].toString() == "from Notes")
            tempoText += " · "_js + displayText("Notes");
        tempo.setText("♩  "_js + tempoText, juce::dontSendNotification);
    }
    tempo.setTooltip(music["tempoSource"].toString() + " · "_js + String(100. * (double)music["confidence"], 0) +
                     "% beat confidence · downbeat "_js + String(grid.downbeat, 3) +
                     " s.");
    auto keyName = keyLetters(music["key"].toString());
    if (music["key"].toString().contains("mode unclear")) keyName = displayText("Not clearly major or minor");
    if (!key.isBeingEdited()) key.setText(displayMessage("Key  {0}", {keyName.isEmpty() ? dash : keyName}) +
                    (music["keySource"].toString() == "from Notes" ? " · "_js + displayText("Notes") : String{}),
                juce::dontSendNotification);
    key.setTooltip(music["keySource"].toString() + " · "_js + String(100. * (double)music["keyConfidence"], 0) +
                   "% detection confidence");
    key.setInterceptsMouseClicks(true, false);
    duiQiButton.setEnabled(idle && review);
    notes.setEnabled(idle && review);
    presets.setEnabled(idle && review);
    fx.setEnabled(idle && review);fx.setTooltip("Edit VST3 effects");
    hunYinQiButton.setEnabled(idle && review);
    cuHun.setEnabled(idle && review && lastOutput.isDirectory() && !exporting.valid());
    render.setEnabled(idle && review && !planning.valid() && !exporting.valid());
    auto active = opened.state["sessionOptions"]["preset"].getProperty("title", "Standard").toString();
    preset.setText(active, juce::dontSendNotification);
    openOutput.setVisible(idle && lastOutput.isDirectory());
    abortRender.setVisible(exporting.valid());
    play.setEnabled(before.isEnabled());
    for (juce::Component *c : std::initializer_list<juce::Component *>{&tempo, &key, &headerSummary, &preset,
                                                                       &notes, &warningsButton, &table, &inspector})
        c->setVisible(review);
    table.setEnabled(idle);
    inspector.setEnabled(idle);
    warningsButton.setEnabled(review && !warningRows(opened.result).empty() && idle);
    int inactive = 0;
    for (auto &t : opened.result.tracks)
        if (!t.enabled && !t.removed && !t.hidden) ++inactive;
    hideButton.setVisible(review && inactive > 0);
    hideButton.setButtonText(displayMessage(hideInactive ? "Show inactive ({0})" : "Hide inactive ({0})", {String(inactive)}));
    closeSummary.setVisible(review && settings.summary);
    summary.setVisible(closeSummary.isVisible());
    for (juce::Component *c :
         std::initializer_list<juce::Component *>{&cardTitle, &cardMessage, &cardAction, &cardSecond})
        c->setVisible(!review);
    files.setVisible(!review && session);
    cardAction.setEnabled(idle);
    cardSecond.setEnabled(idle);
    if (!review) {
        String title, description, action, secondary;
        StringArray lines;
        if (!session) {
            title = opening.valid() ? "Opening session…"_js : "Choose a session";
            if (settings.library == File{})
                description = "Open a library folder to find your multitrack sessions.";
            else if (scan.valid())
                description = "Reading " + settings.library.getFileName() + "…"_js;
            else if (library.empty())
                description = "No sessions here. Choose a folder containing archives or folders with at least two "
                              "audio tracks.";
            else
                description = settings.library.getFileName() + "  ·  "_js + String((int)library.size()) + " sessions";
            action = library.empty() ? "Open library…"_js : "Choose session ▾"_js;
            secondary = "Open the last one";
            cardSecond.setEnabled(idle && settings.lastSession != File{});
            cardSecond.setTooltip(settings.lastSession.getFullPathName());
        } else {
            auto &ss = opened.session;
            title = ss.title(true);
            description = ss.error.isNotEmpty() ? ss.error
                          : opened.pending      ? String(ss.tracks.size()) + " tracks · "_js + String(opened.pending) +
                                                 " to analyze · estimated "_js + timeLabel(opened.estimatedSeconds)
                                           : String("No readable tracks");
            for (auto &n : ss.tracks) {
                auto err = ss.unreadable.find(n);
                lines.add(n + (err != ss.unreadable.end()  ? "   —   "_js + displayText(err->second)
                               : ss.references.contains(n) ? "   ·   "_js+displayText("Reference mix")
                                                           : ""));
            }
            for (auto &n : ss.notes)
                lines.add(n + "   ·   "_js+displayText("Notes"));
            action = opened.pending && ss.error.isEmpty() ? "Analyze" : "Choose session ▾"_js;
            secondary = "Choose another session ▾"_js;
            cardSecond.setVisible(opened.pending > 0);
            cardSecond.setTooltip("Choose a different session");
        }
        cardTitle.getProperties().set("verbatim",session);
        cardTitle.setText(title, juce::dontSendNotification);
        cardMessage.setText(description, juce::dontSendNotification);
        cardMessage.setTooltip(description);
        cardAction.setButtonText(action);
        cardSecond.setButtonText(secondary);
        auto text = lines.joinIntoString("\n");
        if (text != detailsText) {
            detailsText = text;
            files.setText(text, false);
        }
    }
    for (juce::Label *l : std::initializer_list<juce::Label*>{&tempo, &key, &headerSummary, &preset, &summary, &cardTitle})
        l->setColour(juce::Label::textColourId, style.ink);
    cardMessage.setColour(juce::Label::textColourId, style.muted);
    cardAction.setColour(juce::TextButton::buttonColourId, style.selection);
    headerSummary.setTooltip(headerSummary.getText());
    resized();
    repaint();
}
void Workbench::resized() {
    surface.setBounds(getLocalBounds());
    auto a = getLocalBounds();
    statusBox = a.removeFromBottom(25);
    auto action = statusBox.reduced(5, 1).removeFromRight(152);
    openOutput.setBounds(action);
    abortRender.setBounds(action);
    overlay.setBounds(a);
    toolbarBox = a.removeFromTop(61);
    auto top = toolbarBox.reduced(9, 6);
    auto transportWidth = [this](juce::TextButton& button, int minimum) {
        int text = juce::GlyphArrangement::getStringWidthInt(style.getTextButtonFont(button, 29),
                                                              displayText(button.getButtonText()));
        return std::max(minimum, text + 2 * Style::textButtonInset + 2);
    };
    int beforeWidth = transportWidth(before, 56), afterWidth = transportWidth(after, 50);
    int matchWidth = transportWidth(yinLiangPiPei, 85), transportTotal = beforeWidth + afterWidth + matchWidth + 40;
    auto transport = top.removeFromRight(transportTotal).withSizeKeepingCentre(transportTotal, 29);
    before.setBounds(transport.removeFromLeft(beforeWidth).reduced(1, 0));
    after.setBounds(transport.removeFromLeft(afterWidth).reduced(1, 0));
    yinLiangPiPei.setBounds(transport.removeFromLeft(matchWidth).reduced(1, 0));
    play.setBounds(transport.reduced(1, 0));
    top.removeFromRight(7);
    auto toolWidth = [](const ToolButton &button, int minimum, bool arrow = false) {
        int text = juce::GlyphArrangement::getStringWidthInt(button.titleFont(), button.titleText());
        return std::max(minimum, text + (arrow ? 16 : 4));
    };
    const std::array<std::pair<ToolButton*,int>, 6> tools{{
        {&duiQiButton, 48}, {&presets, 83}, {&fx, 70}, {&hunYinQiButton, 58}, {&render, 56}, {&cuHun, 68}}};
    picker.setBounds(top.removeFromLeft(std::clamp(getWidth() / 6, 140, 238)));
    top.removeFromLeft(7);
    libraryButton.setBounds(top.removeFromLeft(toolWidth(libraryButton, 65, true)));
    analyze.setBounds(top.removeFromLeft(toolWidth(analyze, 63)));
    int needed = toolWidth(settingsButton, 75, true);
    for (auto [button, minimum] : tools) needed += toolWidth(*button, minimum);
    compact = top.getWidth() < needed;
    for (auto *b : {&duiQiButton, &presets, &fx, &hunYinQiButton, &render, &cuHun})
        b->setVisible(!compact);
    overflow.setVisible(compact);
    if (compact)
        overflow.setBounds(top.removeFromLeft(48));
    else
        for (auto [b, w] : tools)
            b->setBounds(top.removeFromLeft(toolWidth(*b, w)));
    settingsButton.setBounds(top.removeFromLeft(toolWidth(settingsButton, 75, true)));
    a.reduce(9, 5);
    if (analysed && hasSession()) {
        headerBox = a.removeFromTop(37);
        auto h = headerBox.reduced(0, 3);
        notes.setBounds(h.removeFromRight(65).reduced(2, 1));
        warningsButton.setBounds(h.removeFromRight(131).reduced(2, 1));
        if (hideButton.isVisible()) hideButton.setBounds(h.removeFromRight(128).reduced(2, 1));
        tempo.setBounds(h.removeFromLeft(182));
        key.setBounds(h.removeFromLeft(std::max(108, juce::GlyphArrangement::getStringWidthInt(key.getFont(), key.getText()) + 12)));
        preset.setBounds(h.removeFromRight(68));
        headerSummary.setBounds(h);
        summaryBox = {};
        if (settings.summary) {
            summaryBox = a.removeFromTop(32);
            auto text = summaryBox.reduced(7, 2);
            closeSummary.setBounds(text.removeFromRight(26));
            summary.setBounds(text);
            a.removeFromTop(5);
        }
        auto bottom = a.removeFromBottom(std::clamp(a.getHeight() * 39 / 100, 220, 345));
        a.removeFromBottom(6);
        table.setBounds(a);
        inspector.setBounds(bottom);
    } else {
        headerBox = {};
        summaryBox = {};
        cardBox = a.withSizeKeepingCentre(std::min(a.getWidth() - 24, hasSession() ? 650 : 470),
                                          hasSession() ? std::min(410, a.getHeight() - 18) : 188);
        auto c = cardBox.reduced(22, 17);
        cardTitle.setBounds(c.removeFromTop(35));
        cardMessage.setBounds(c.removeFromTop(47));
        auto actions = c.removeFromBottom(33);
        cardAction.setBounds(actions.removeFromLeft(144));
        actions.removeFromLeft(8);
        cardSecond.setBounds(actions.removeFromLeft(hasSession() ? 176 : 146));
        c.reduce(0, 6);
        files.setBounds(c);
    }
}
void Workbench::paint(Graphics &g) {
    g.fillAll(style.bg);
    g.setColour(style.panel);
    g.fillRect(toolbarBox);
    g.setColour(style.line);
    g.drawHorizontalLine(toolbarBox.getBottom() - 1, 0, (float)getWidth());
    if (analysed && settings.summary) {
        g.setColour(style.raised);
        g.fillRoundedRectangle(summaryBox.toFloat(), 3);
        g.setColour(style.line);
        g.drawRoundedRectangle(summaryBox.toFloat().reduced(.5f), 3, 1);
    } else if (!analysed) {
        g.setColour(style.panel);
        g.fillRoundedRectangle(cardBox.toFloat(), 7);
        g.setColour(style.line);
        g.drawRoundedRectangle(cardBox.toFloat().reduced(.5f), 7, 1);
    }
}
void Workbench::paintOverChildren(Graphics &g) {
    juce::Graphics::ScopedSaveState saved(g);
    if(analysed && xiaoGuoQiChuanJieNotice.isNotEmpty()){auto b=headerSummary.getBounds();g.setColour(style.bg);g.fillRect(b);caption(g,xiaoGuoQiChuanJieNotice,b,style.amber,13,true);}
    if (openOutput.isVisible() || abortRender.isVisible())
        g.excludeClipRegion(openOutput.getBounds());
    g.setColour(style.panel);
    g.fillRect(statusBox);
    g.setColour(style.line);
    g.drawHorizontalLine(statusBox.getY(), 0, (float)getWidth());
    auto text = statusBox.reduced(10, 0);
    bool working = busy() || planning.valid() || audition.valid() || exporting.valid();
    if (working) text.setWidth(getWidth() / 2 - 44);
    caption(g, statusText(), text, style.muted, 12, false, Justification::centredLeft, false, true);
    if (working)
        for (int i = 0; i < 5; ++i) {
            float d =
                3.f + 1.5f * (1.f + (float)std::sin(juce::Time::getMillisecondCounterHiRes() / 165. - i * .72));
            g.setColour(style.accent);
            g.fillEllipse(getWidth() * .5f + (i - 2) * 9 - d * .5f, statusBox.getCentreY() - d * .5f, d, d);
        }
}
} // namespace qianzou::ui
