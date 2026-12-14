#include "gui/SessionPanels.h"
#include "core/RenderMedia.h"
#include "TestDiagnostics.h"
#include <cmath>
#include <numbers>

using namespace qianzou;
namespace {
void wave(const File &file, double frequency, String title = {}) {
    std::unique_ptr<juce::OutputStream> out = file.createOutputStream();
    auto options = juce::AudioFormatWriterOptions{}.withSampleRate(16000).withNumChannels(1).withBitsPerSample(16)
        .withMetadataValues({{juce::WavAudioFormat::riffInfoTitle, title}});
    auto writer = juce::WavAudioFormat().createWriterFor(out, options);
    juce::AudioBuffer<float> buf(1, 8000);
    for (int i = 0; i < buf.getNumSamples(); ++i)
        buf.setSample(0, i, float(.2 * std::sin(2 * std::numbers::pi * frequency * i / 16000.)));
    if (!writer || !writer->writeFromAudioSampleBuffer(buf, 0, buf.getNumSamples()))
        throw std::runtime_error("session WAV fixture");
}
template<class T>
T &child(juce::Component &parent) {
    for (auto *item : parent.getChildren())
        if (auto *control = dynamic_cast<T *>(item)) return *control;
    throw std::runtime_error("missing picker control");
}
}
int sessionLibraryTests(const File &temp) {
    juce::ScopedJuceInitialiser_GUI gui;
    int count = 0;
    auto check = [&](bool passed, const char *label) {
        if (!passed) throw std::runtime_error(label);
        ++count;
    };
    auto root = temp.getChildFile("session management");
    auto settings = Settings::load(root.getChildFile("home"));
    settings.library = root.getChildFile("library");
    auto folder = settings.library.getChildFile("Take 17");
    check(folder.createDirectory().wasOk(), "source folder");
    wave(folder.getChildFile("Keys.wav"), 340, "WAV title");
    wave(folder.getChildFile("Lead ref.wav"), 550);
    auto archive = settings.library.getChildFile("Package.zip");
    {
        juce::ZipFile::Builder zip;
        for (auto &f : folder.findChildFiles(File::findFiles, false)) zip.addFile(f, 1, "Band/" + f.getFileName());
        auto out = archive.createOutputStream();
        check(out && zip.writeToStream(*out, nullptr), "archive fixture");
    }
    check(archive.copyFileTo(settings.library.getChildFile("Package2.zip")), "duplicate fixture");
    auto sessions = scanLibrary(settings.library, settings);
    auto get = [&](File file) {
        for (auto &s : sessions) if (s.source == file) return s;
        throw std::runtime_error("source missing from picker");
    };
    auto song = get(folder), zip = get(archive);
    check(get(archive.getSiblingFile("Package2.zip")).copyOf == "Package.zip", "byte-identical archive labelled");
    auto e = sessionEntry(settings, song);
    check(!e.opened && !e.rendered && e.alternatives.size() == 1, "unopened folder");
    check(suggestSessionName(settings, song) == "WAV title", "suggest the DAW title from the WAV");
    check(suggestSessionName(settings, zip) == "Lead ref", "suggest the reference mix name");
    auto package = zip;
    package.references.clear();
    check(suggestSessionName(settings, package) == "Band", "suggest the audio package name");
    auto notes = folder.getChildFile("Notes.txt");
    check(notes.replaceWithText("Title: Glass Harbour\nTempo: 123 BPM"), "session notes");
    song = scanLibrary(folder, settings).front();
    check(suggestSessionName(settings, song) == "Glass Harbour" && pickerTempo(settings, song) == 123, "notes title and tempo");
    auto legacy = settings.home.getChildFile("state").getChildFile(fileId(folder) + ".json");
    auto state = object(), track = object(), mix = object();
    put(track, "handName", "Old take");
    put(mix, "master", -3.);
    put(state, "Keys.wav", track);
    put(state, "hunYinQi", mix);
    check(saveJson(legacy, state), "legacy flat file");
    check(sessionEntry(settings, song).opened && readState(settings, song)["Keys.wav"]["handName"].toString() == "Old take", "legacy decisions and filled dot");
    check(renameSession(settings, song, "My Song").wasOk() && folder.isDirectory(), "rename preserves source");
    check(newAlternative(settings, song, "Soft gate").wasOk(), "new alternative from legacy file");
    auto branch = ui::openCached(song, settings);
    check(branch.session.title() == "My Song · Soft gate"_js && double(branch.state["hunYinQi"]["master"]) == -3., "active name and cloned desk");
    auto otherFile = stateFile(settings, branch.session);
    check(otherFile != legacy && saveDecisions(otherFile, branch.state, "Keys.wav", {{"handName", "Gentle keys"}}), "autosave active alternative");
    check(selectAlternative(settings, song, 0).wasOk() && stateFile(settings, song) == legacy &&
          readState(settings, song)["Keys.wav"]["handName"].toString() == "Old take", "original survives branch autosave");
    auto global = object();
    put(global, "format", "{session}_{n}_{clean}");
    check(saveWorkflow(settings, {}, global) && !readState(settings, song)["sessionOptions"].hasProperty("format"),
          "later workflow defaults do not change another alternative");
    Session prior{settings.library.getChildFile("Old session")};
    auto oldState = object(), oldOptions = object();
    put(oldOptions, "format", "{original}");
    put(oldState, "sessionOptions", oldOptions);
    check(saveJson(stateFile(settings, prior), oldState) &&
          readState(settings, prior)["sessionOptions"]["format"].toString() == "{original}",
          "a migrated explicit decision takes precedence over a later workflow default");
    check(newAlternative(settings, song, "soft GATE").failed(), "duplicate alternative name");

    AnalysisJob job(song, settings, readState(settings, song));
    while (!job.progress().done) juce::Thread::sleep(5);
    check(job.progress().error.isEmpty(), "fixture analysis");
    RenderOptions opts;
    opts.destination = root.getChildFile("renders");
    opts.drumMidi = false;
    auto originalRender = renderSession(song, job.result, settings, opts).folder;
    check(selectAlternative(settings, song, 1).wasOk(), "switch for second render");
    auto soft = ui::openCached(song, settings);
    auto softRender = renderSession(soft.session, soft.result, settings, opts).folder;
    auto title = "My Song · Soft gate"_js;
    check(originalRender.getFileName() == "My Song · Original"_js && softRender.getFileName() == title &&
          originalRender != softRender, "separate named render folders");
    check(softRender.getChildFile(title + ".rpp").existsAsFile() && softRender.getChildFile(title + ".dawproject").existsAsFile() &&
          softRender.getChildFile("Report/report.html").loadFileAsString().contains(title) &&
          juce::JSON::parse(softRender.getChildFile("Report/report.json"))["session"].toString() == title &&
          renderedFolder(soft.session, readState(settings, soft.session)) == softRender, "project, report and Rough mix recall use the active title");
    check(sessionEntry(settings, song).rendered, "green dot after render");
    check(markSessionOpened(settings, zip, object()) && prepare(zip, settings).wasOk(), "opened and extracted archive");
    check(hideSession(settings, song, true).wasOk(), "hide session");
    e = sessionEntry(settings, song);
    check(!e.matches(song, "Song", false) && !e.matches(song, "take", false) && e.matches(song, "take", true),
          "hidden sessions excluded from both searches");
    ui::Style style;
    testDiagnostics::begin("picker visibility");
    {
        ui::SessionPicker hidden(style, sessions, settings, folder, [](File) {}, [](Session, ui::SessionAction, int) {});
        auto *model = child<juce::ListBox>(hidden).getListBoxModel();
        auto &toggle = child<juce::ToggleButton>(hidden);
        check(model->getNumRows() == 2 && toggle.getButtonText() == "Show hidden (1)", "hidden counter and default list");
        toggle.setToggleState(true, juce::dontSendNotification);
        toggle.onClick();
        check(model->getNumRows() == 3 && model->getNameForRow(0) == title, "Show hidden includes the renamed row");
    }
    check(hideSession(settings, song, false).wasOk() && sessionEntry(settings, song).matches(song, "sOnG", false), "restore renamed session");

    File chosen;
    File managed;
    juce::PopupMenu actions;
    ui::SessionPicker picker(style, sessions, settings, folder, [&](File f) { chosen = f; },
        [&](Session session, ui::SessionAction, int) { managed = session.source; },
        [&](const juce::PopupMenu &menu, juce::Component *) { actions = menu; });
    auto &list = child<juce::ListBox>(picker);
    auto &search = child<juce::TextEditor>(picker);
    auto *model = list.getListBoxModel();
    check(model->getNameForRow(0) == title && model->getTooltipForRow(0).contains("Rendered"), "picker sort and rendered status");
    check(model->getTooltipForRow(1).contains("Archive (extracted)") &&
          model->getTooltipForRow(1).contains("2 tracks") && model->getTooltipForRow(1).contains("Reference mix") &&
          model->getTooltipForRow(0).contains("123 BPM"), "picker metadata reflects the source and known tempo");
    testDiagnostics::begin("picker dots");
    for (String theme : {"Ink", "Air", "Graphite", "Cream"}) {
        style.apply(theme);
        auto dot = [&](int row) {
            juce::Image image(juce::Image::ARGB, 458, 44, true, juce::SoftwareImageType{});
            {
                juce::Graphics graphics(image);
                model->paintListBoxItem(row, graphics, 458, 44, false);
            }
            return image.getPixelAt(12, 22);
        };
        auto green = dot(0);
        check(green.getGreen() > green.getRed() && green.getGreen() > green.getBlue() &&
              dot(1) == style.muted && dot(2) == style.panel, "rendered, opened and hollow picker dots in every theme");
    }
    search.keyPressed(juce::KeyPress(juce::KeyPress::downKey));
    check(chosen == File{} && list.getSelectedRow() == 1, "arrow navigates without opening");
    testDiagnostics::begin("picker context menu");
    auto when = juce::Time::getCurrentTime();
    juce::MouseEvent popup(juce::Desktop::getInstance().getMainMouseSource(), {}, juce::ModifierKeys::rightButtonModifier,
                           0, 0, 0, 0, 0, &list, &list, when, {}, when, 1, false);
    model->listBoxItemClicked(1, popup);
    check(chosen == File{} && actions.getNumItems() > 0, "right click shows actions without opening the clicked row");
    for (juce::PopupMenu::MenuItemIterator it(actions); it.next();)
        if (it.getItem().text == "Rename…"_js) it.getItem().action();
    check(managed == archive && chosen == File{}, "rename targets the clicked archive without opening it");
    child<juce::TextButton>(picker).onClick();
    bool ticked = false;
    for (juce::PopupMenu::MenuItemIterator it(actions, true); it.next();) {
        const auto &item = it.getItem();
        if (item.text == "Soft gate") ticked = item.isTicked;
        if (item.action) item.action();
    }
    check(ticked && managed == folder && chosen == File{}, "session actions button targets the open session and ticks its active alternative");
    testDiagnostics::begin("picker search");
    for (auto query : {"take 17", "my song"}) {
        search.setText(query, false);
        search.onTextChange();
        check(model->getNumRows() == 1 && list.getSelectedRow() == 0, "picker searches original and renamed name");
        search.onReturnKey();
        check(chosen == folder, "Enter opens first matching source");
        chosen = File{};
    }
    auto portable = root.getChildFile("Glass.qianzou");
    testDiagnostics::begin("portable decisions");
    check(savePortableSession(portable, settings, song).wasOk(), "portable export");
    check(restartAlternative(settings, song).wasOk() && !readState(settings, song).hasProperty("Keys.wav"), "start over restores proposals");
    e = sessionEntry(settings, song);
    check(e.active == 1 && e.alternatives.size() == 3 && selectAlternative(settings, song, 2).wasOk() &&
          readState(settings, song)["Keys.wav"]["handName"].toString() == "Gentle keys", "start over saves the previous decisions");
    File restoredLibrary, restoredSource;
    check(openPortableSession(portable, settings, restoredLibrary, restoredSource).wasOk() &&
          restoredLibrary == settings.library && restoredSource == folder && sessionEntry(settings, song).active == 1 &&
          sessionEntry(settings, song).ids.size() == 2 && sessionEntry(settings, song).alias == "My Song" &&
          readState(settings, song)["Keys.wav"]["handName"].toString() == "Gentle keys", "all alternatives and active decisions round trip");
    auto corrupt = root.getChildFile("foreign.qianzou");
    auto document = juce::JSON::parse(portable);
    for (int i = 0; i < 6; ++i) {
        auto bad = document.clone();
        if (i == 0) put(bad, "format", "Other");
        if (i == 1) put(bad, "version", 17);
        if (i == 2) put(bad, "active", 3);
        if (i == 3) put(bad, "source", "../outside");
        if (i == 4) put(bad["alternatives"].getArray()->getReference(1), "state", 5);
        if (i == 5) bad = var("garbage");
        check(saveJson(corrupt, bad) && openPortableSession(corrupt, settings, restoredLibrary, restoredSource).failed() &&
              readState(settings, song)["Keys.wav"]["handName"].toString() == "Gentle keys", "invalid portable file leaves decisions intact");
    }
    check(renameSession(settings, song, {}).wasOk() && sessionEntry(settings, song).alias.isEmpty(), "restore original name");
    check(prepare(zip, settings).wasOk(), "extract archive for removal");
    check(markSessionOpened(settings, zip, state) && renameSession(settings, zip, "Archived take").wasOk() &&
          newAlternative(settings, zip, "Other mix").wasOk(), "archive decisions");
    auto measured = zip.trackRoot.getChildFile(zip.tracks[0]);
    check(analyse(measured, settings.cache).hasProperty("pcmHash"), "archive measurement");
    auto cacheFile = settings.cache.getChildFile("analysis").getChildFile(fileId(measured) + ".json");
    juce::int64 freed = 0;
    File backup;
    check(removeSession(settings, zip, freed, backup).wasOk() && freed > 0 && backup.existsAsFile() &&
          archive.existsAsFile() && !zip.trackRoot.exists() && !cacheFile.exists(), "remove releases cache and extracted audio, keeping original and backup");
    check(removeSession(settings, song, freed, backup).wasOk() && backup.existsAsFile() && !sessionEntry(settings, song).opened &&
          !sessionEntry(settings, song).rendered && sessionEntry(settings, song).alternatives.size() == 1 &&
          !readState(settings, song).hasProperty("Keys.wav") && folder.getChildFile("Keys.wav").existsAsFile() &&
          softRender.getChildFile(title + ".rpp").existsAsFile(), "remove resets picker and decisions, preserves library and renders");
    check(openPortableSession(backup, settings, restoredLibrary, restoredSource).wasOk() &&
          readState(settings, song)["Keys.wav"]["handName"].toString() == "Gentle keys", "remove backup restores decisions");
    auto renamedTrack = folder.getChildFile("Piano renamed.wav");
    check(folder.getChildFile("Keys.wav").moveFileTo(renamedTrack) &&
          openPortableSession(portable, settings, restoredLibrary, restoredSource).wasOk() &&
          readState(settings, song)["Piano renamed.wav"]["handName"].toString() == "Gentle keys" &&
          !readState(settings, song).hasProperty("Keys.wav"), "portable decisions follow a uniquely matching renamed WAV");
    return count;
}
