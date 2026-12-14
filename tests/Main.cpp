#include "core/Platform.h"
#include <cstddef>
#include <exception>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef near
#endif
#include "core/Core.h"
#include "gui/ReviewModel.h"
#include "gui/ConsoleApp.h"
#include "TestDiagnostics.h"
#include "../tools/SnapshotSession.h"
#include <algorithm>
#include <array>
#include <barrier>
#include <clocale>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <functional>
#include <future>
#include <iostream>
#include <map>
#include <numbers>
#include <random>
#include <stdexcept>

using namespace qianzou;
int processingTests(const File &);
int hunYinQiTests(const File &);
namespace {
int checks = 0;
void require(bool ok, String msg) {
    ++checks;
    if (!ok) throw std::runtime_error(msg.toStdString());
}
void near(double got, double want, double tol, String what) {
    require(std::abs(got - want) <= tol, what + ": got " + String(got, 4) + ", expected " + String(want, 4));
}
void snapshotTests() {
    auto stage = fixture::snapshotProgress(0, {0, 0}, {1, 0}, 90000);
    require(stage == 90000, "Snapshot stage progress must reset the deadline");
    auto editor = fixture::snapshotProgress(*stage, {1, 0}, {1, 1}, 180000);
    require(editor == 180000, "Snapshot editor progress must reset the deadline");
    require(fixture::snapshotProgress(*editor, {1, 1}, {1, 1}, 299999) == editor &&
                !fixture::snapshotProgress(*editor, {1, 1}, {1, 1}, 300000),
            "Snapshot must time out after exactly 120 seconds without progress");
#if !JUCE_WINDOWS
    require(fixture::snapshotOutputPath("/tmp/\xe8\x81\xb2\xe8\xbb\x8c/\xc3\xa9") == "/tmp/聲軌/é"_js,
            "Snapshot output argument lost its UTF-8 path");
#endif
}
File writeWav(const File &root, String name, int nc, double seconds, std::function<double(int, int)> signal,
              int rate = 48000, bool sixteen = false) {
    auto file = root.getChildFile(name + ".wav");
    std::unique_ptr<juce::OutputStream> output = file.createOutputStream();
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        output, juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(nc).withBitsPerSample(24));
    require(writer != nullptr, "Create " + name);
    std::vector<std::array<int, 1024>> storage(nc);
    std::vector<const int *> channels;
    for (auto &b : storage)
        channels.push_back(b.data());
    int length = (int)(seconds * rate);
    for (int pos = 0; pos < length; pos += 1024) {
        int n = std::min(1024, length - pos);
        for (int c = 0; c < nc; ++c)
            for (int i = 0; i < n; ++i) {
                double x = std::clamp(signal(pos + i, c), -1., 1.);
                auto sample = std::clamp(std::llround(x * 2147483648.), -2147483648LL, 2147483647LL);
                storage[c][i] = (int)sample & (sixteen ? ~65535 : ~255);
            }
        if (!writer->write(channels.data(), n)) throw std::runtime_error("WAV fixture write failed");
    }
    return file;
}
void classifierLocaleTests() {
    // setlocale is process-wide. Run this before any jobs or JUCE message threads exist.
    const std::string previous = std::setlocale(LC_ALL, nullptr);
    require(std::setlocale(LC_ALL, "C") != nullptr, "Set the C locale");
    const auto flute = findType("Flute/clarinet…"_js);
    const Aliases learned{{"Mélodie"_js, "Cello"}, {"笛子"_js, "Flute/clarinet…"_js}};
    bool nfc = classify("FLÛTE.wav"_js).type == flute;
    bool nfd = classify("flu\u0302te.wav"_js).type == flute;
    bool accentedAlias = classify("Me\u0301lodie2.wav"_js, learned).type == findType("Cello");
    bool ideographs = classify("笛子2.wav"_js, learned).type == flute;
    const auto ideograph = "\U00020000"_js;
    auto numberedIdeograph = tokens(ideograph + "2.wav");
    bool separated = classify("Kick🥁.wav"_js).type == findType("Kick");
    require(std::setlocale(LC_ALL, previous.c_str()) != nullptr, "Restore process locale");
    require(nfc && nfd, "Uppercase NFC and decomposed flute in the C locale");
    require(accentedAlias && ideographs, "Unicode learned aliases in the C locale");
    require(numberedIdeograph == StringArray{ideograph, "2"}, "Tokenise supplementary ideograph and digit");
    require(separated, "A pictograph following a track name is a word boundary");
}
void diagnosticsTests() {
    auto exe = File::getSpecialLocation(File::currentExecutableFile).getFullPathName();
    for (auto kind : {"terminate", "fault"}) {
        juce::ChildProcess child;
        require(child.start({exe, "--diagnostic-probe", kind}), "Start crash diagnostic probe");
        if (!child.waitForProcessToFinish(10000)) {
            child.kill();
            throw std::runtime_error("Crash diagnostic probe did not exit");
        }
        auto report = child.readAllProcessOutput();
        require(child.getExitCode() != 0 && report.contains("[ RUN ] diagnostic probe") &&
                    report.contains("FATAL in diagnostic probe:"),
                "Missing fatal case diagnostic for " + String(kind) + ": " + report);
    }
}
void classifierTests() {
    struct Example {
        const char *input;
        const char *type;
        const char *version = "";
    };
    for (Example e : {Example{"Kik In", "Kick", "In"},
                      {"SN Top", "Snare", "Top"},
                      {"SnareDown", "Snare", "Bottom"},
                      {"Cassa", "Kick"},
                      {"Rullante", "Snare"},
                      {"Gesang", "Lead vocal"},
                      {"Bumbo", "Kick"},
                      {"Chimbal", "Hi-hat"},
                      {"OH L", "Overheads"},
                      {"BV2", "Backing vocals"},
                      {"Gtr1 DI", "Electric guitar", "DI"},
                      {"ElecGtr1", "Electric guitar"},
                      {"Bass Amp", "Electric bass", "Amp"},
                      {"Floor Tom", "Tom", "Floor"},
                      {"FT", "Tom", "Floor"},
                      {"Tom Hi", "Tom", "Rack"},
                      {"KickSample", "Kick", "Sample"},
                      {"909 Kick", "Kick", "Sample"},
                      {"808 Kick", "Kick", "Sub"},
                      {"Ldvox", "Lead vocal"},
                      {"Vox Dbl", "Lead vocal double"},
                      {"Click", "Click track"},
                      {"Ref Mix", "Mix"},
                      {"Audio 05", "Unclassified"},
                      {"Bass DI", "Electric bass", "DI"},
                      {"Snare Btm", "Snare", "Bottom"},
                      {"SN Under", "Snare", "Bottom"},
                      {"Linn Snare", "Snare", "Sample"},
                      {"Tom2Sample", "Tom", "Sample"},
                      {"AcGtr Mic", "Acoustic guitar", "Mic"},
                      {"Caisse Claire", "Snare"},
                      {"Raum", "Room"},
                      {"Sala", "Room"},
                      {"LeadSynth", "Lead synth"},
                      {"SynthBass", "Synth bass / 808"},
                      {"Tambourine", "Tambourine"},
                      {"Mandolin", "Banjo/mandolin/ukulele"},
                      {"Wurli", "Electric piano"},
                      {"ContraBajo", "Double bass"},
                      {"D112", "Kick"},
                      {"Beta91", "Kick", "In"},
                      {"R121", "Electric guitar", "Amp"},
                      {"M81", "Snare"},
                      {"Shakerr", "Shaker"},
                      {"Sax", "Saxophone"},
                      {"Bass Drum", "Kick"},
                      {"Viola", "Violin/viola"},
                      {"Drum Stem", "Drum Stem"},
                      {"Vox DT", "Lead vocal double"},
                      {"808", "Synth bass / 808"}}) {
        auto c = classify(e.input);
        require(types()[c.type].name == e.type && c.version == e.version,
                String(e.input) + " classified as " + c.label());
    }
    require(types().size() == 47, "46 named types plus Unclassified");
    auto kick = classify("Kick In").label();
    require(kick.length() == 9 && kick[5] == 0x00b7 && kick == "Kick · In"_js, "Unicode type separator");
    require(ui::dash.length() == 1 && ui::dash[0] == 0x2014, "Unicode empty cell placeholder");
    require(types()[classify("flûte"_js).type].name == "Flute/clarinet…"_js, "Accented alias and type");
    auto oldFlute = legacyLabel("Flute/clarinet…"_js);
    require(oldFlute != "Flute/clarinet…"_js && classify("custom", {{"custom", oldFlute}}).type == classify("flute").type,
            "Previously saved non-ASCII type alias");
    require(classify("R121").confidence < 0.75 && classify("Room").confidence > 0.9,
            "Confidence reflects evidence");
    require(types()[classify("Bumbo", {{"bumbo", "Cello"}}).type].name == "Cello", "Learned alias wins");
    require(cleanName("KICK IN SM91") == "Kick In", "Kick clean name");
    require(cleanName("ROOM LEFT - M81.wav") == "Room Left", "Room clean name");
    require(autoName("01_KickBatter", classify("01_KickBatter")) == "Kick_In", "Auto version deduplication");
    std::cout << "Classifier, learned aliases and clean names passed\n";
}
void tableDefaults(const File &root) {
    struct Row { const char *name; double activity; bool inMix; };
    const Row rows[]{{"Drum Stem", 5, true}, {"Kick In", 10, true}, {"SN Top", 10, true},
                     {"Chimbal", 10, true}, {"OH L", 10, true}, {"OH R", 10, true},
                     {"Room B", 0, true}, {"Room A", 100, false}, {"Tom1", 100, false}, {"FT", 100, false},
                     {"Bass DI", 0, true}, {"Bass Amp", 0, true}, {"Ldvox", 1, true}, {"BV2", 100, false},
                     {"Gtr1 L", 40, true}, {"Gtr1 R", 39.99, false}, {"Piano", 40, true},
                     {"Violin", 40, true}, {"Flute", 40, true}, {"Cello", 39, false}, {"FX", 100, false}};
    Settings settings = Settings::load(root.getChildFile("table-profile"));
    Session session{root.getChildFile("Table session")};
    std::map<String, var> data;
    for (const auto &row : rows) {
        String name = String(row.name) + ".wav";
        session.tracks.add(name);
        auto d = object();
        put(d, "activity", row.activity);
        put(d, "pcmHash", name);
        data.emplace(name, d);
    }
    auto state = object();
    auto proposed = review(session, data, {}, state);
    for (const auto &row : rows) {
        auto match = std::find_if(proposed.tracks.begin(), proposed.tracks.end(), [&](const Track &track) {
            return track.name == String(row.name) + ".wav";
        });
        require(match != proposed.tracks.end() && match->hunYinQi == row.inMix, "Mixer default for " + String(row.name));
    }
    auto file = stateFile(settings, session);
    require(saveDecisions(file, state, "Drum Stem.wav", {{"enabled", false}, {"hunYinQi", false}}) &&
                saveDecisions(file, state, "FT.wav", {{"hunYinQi", true}}), "Save Mixer overrides");
    auto reopened = review(session, data, {}, readState(settings, session));
    int expected = 0;
    for (const auto &track : reopened.tracks) {
        if (track.name == "Drum Stem.wav") {
            require(!track.hunYinQi && ui::numberLabel(track).isEmpty() && ui::outputLabel(track) == ui::dash,
                    "Excluded row has no number");
            continue;
        }
        require(ui::numberLabel(track) == String(++expected) && !ui::outputLabel(track).endsWith(".wav"),
                "Contiguous numbers and extensionless output names");
        if (track.name == "Kick In.wav") require(ui::outputLabel(track) == "01_Kick_In", "Kick output preview");
        if (track.name == "FT.wav") require(track.hunYinQi, "User can include a tom in Mixer");
    }
}
void parallelCacheWrites(const File& root) {
    constexpr int writers = 8;
    std::barrier start(writers);
    std::vector<std::future<bool>> jobs;
    for (int i = 0; i < writers; ++i) {
        jobs.push_back(std::async(std::launch::async, [&, i] {
            bool ok = true;
            for (int run = 0; run < 12; ++run) {
                auto folder = root.getChildFile("cold-" + String(run)).getChildFile("cache/analysis");
                auto file = folder.getChildFile(fileId(root.getChildFile(String(i) + ".wav")) + ".json");
                auto entry = object();
                put(entry, "track", i);
                start.arrive_and_wait();
                if (!saveJson(file, entry) || juce::JSON::parse(file)["track"] != var(i))
                    ok = false;
            }
            return ok;
        }));
    }
    bool complete = true;
    for (auto& job : jobs) complete &= job.get();
    require(complete, "Every parallel writer publishes its JSON in a fresh analysis cache");
#if JUCE_WINDOWS
    const int nameLength = 250 - root.getFullPathName().length() - 1;
#else
    constexpr int nameLength = 250;
#endif
    auto longFile = root.getChildFile(String::repeatedString("a", nameLength - 5) + ".json");
    auto entry = object();
    put(entry, "track", 123);
    require(saveJson(longFile, entry) && juce::JSON::parse(longFile)["track"] == var(123),
            "Atomic cache write near the filesystem path limit");
}
void analysisTests(const File &root) {
    Settings s = Settings::load(root.getChildFile("prefs"));
    require(s.theme == "Ink" && s.summary, "Initial theme and summary");
    auto defaults = ui::visibleColumns({});
    require(std::find(defaults.begin(), defaults.end(), ui::output) != defaults.end() &&
                std::find(defaults.begin(), defaults.end(), ui::format) == defaults.end() &&
                std::find(defaults.begin(), defaults.end(), ui::tiaoPingQi) == defaults.end(),
            "Default and optional track columns");
    require(ui::visibleColumns("bad,0,999") == defaults, "Recover unsupported column preferences");
    std::vector<int> selectedColumns{ui::filename, ui::format, ui::lufs, ui::output};
    s.columns = ui::encodeColumns(selectedColumns);
    s.summary = false;
    s.library = root.getChildFile("library");
    s.theme = "Cream";
    s.aliases["special"] = "Cello";
    require(s.save(), "Store settings");
    auto restored = Settings::load(s.home);
    require(ui::visibleColumns(restored.columns) == selectedColumns && !restored.summary,
            "Column visibility and closed summary survive reload");
    require(restored.library == s.library && restored.theme == "Cream" && restored.aliases == s.aliases,
            "Settings round trip");
    auto learned = Settings::load(root.getChildFile("alias-profile"));
    learned.aliases["mélodie"_js] = "Cello";
    require(learned.save(), "Save composed alias");
    learned = Settings::load(learned.home);
    learned.aliases["me\u0301lodie"_js] = "Violin";
    require(learned.save(), "Save decomposed alias");
    require(Settings::load(learned.home).aliases == Aliases{{"melodie", "Violin"}},
            "Reload one canonical alias with the last learned target");
    auto config = s.home.getChildFile("settings.yaml");
    require(config.appendText("\nrender:\n  target_sample_rate: 96000\n") && s.save() &&
                config.loadFileAsString().contains("  target_sample_rate: 96000"),
            "Keep unrelated settings");
    {
        auto folder = root.getChildFile("filter settings");
        require(folder.createDirectory().wasOk(), "Create settings fixture");
        auto configFile = folder.getChildFile("settings.yaml");
        for (auto mode : {"auto", "mean", "filter", "off"}) {
            for (int order : {1, 2, 4}) {
                require(configFile.replaceWithText("render:\n  dc_mode: " + String(mode) +
                             "\nfixes:\n  hpf_order: " + String(order)), "Write filter settings");
                auto prefs = Settings::load(folder);
                require(prefs.dcMode == mode && prefs.hpfOrder == order && prefs.save(), "Read filter settings");
                prefs = Settings::load(folder);
                require(prefs.dcMode == mode && prefs.hpfOrder == order, "Round trip filter settings");
            }
        }
        require(configFile.replaceWithText("render:\n  dc_mode: invalid\nfixes:\n  hpf_order: 3"), "Invalid settings");
        auto prefs = Settings::load(folder);
        require(prefs.dcMode == "auto" && prefs.hpfOrder == 4, "Invalid settings use defaults");
    }
    File folder = s.library.getChildFile("Session 01");
    require(folder.createDirectory().wasOk(), "Create synthetic session");
    constexpr double tau = 2 * std::numbers::pi;
    auto tone = [&](int i, int) { return 0.1 * std::sin(tau * 1000 * i / 48000); };
    auto sine = writeWav(folder, "Main Vox", 1, 3.2, tone);
    auto copy = folder.getChildFile("Vox copy.wav");
    require(sine.copyFileTo(copy), "Copy duplicate fixture");
    auto data = analyse(sine, s.cache);
    require(data.hasProperty("pcmHash"), "Analysis returned " + data["error"].toString());
    auto failedCache = analyse(sine, config);
    require(failedCache["cacheError"].toString() == "Cannot save analysis cache" &&
                failedCache["pcmHash"] == data["pcmHash"],
            "A file blocking the cache directory reports the save failure and preserves the analysis");
    juce::AudioFormatManager codecs;
    codecs.registerBasicFormats();
    for (auto extension : StringArray{"aiff", "flac"}) {
        auto file = root.getChildFile("Converted." + extension);
        auto *format = codecs.findFormatForFileExtension(extension);
        require(format != nullptr, "Find " + extension + " codec");
        std::unique_ptr<juce::AudioFormatReader> reader(codecs.createReaderFor(sine));
        std::unique_ptr<juce::OutputStream> output = file.createOutputStream();
        auto writer = format->createWriterFor(output, juce::AudioFormatWriterOptions{}
            .withSampleRate(48000).withNumChannels(1).withBitsPerSample(24));
        require(writer && writer->writeFromAudioReader(*reader, 0, -1), "Write " + extension + " fixture");
        writer.reset();
        require(analyse(file, s.cache)["pcmHash"] == data["pcmHash"], "Identical decoded PCM from " + extension);
    }
    near(data["lufs"], -23., 0.3, "Mono LUFS");
    near(data["momentary"], -23., 0.3, "Momentary LUFS");
    near(data["rms"], -23.01, 0.05, "Active RMS");
    require(data["waveMin"].size() == 2000 && data["spectrum"].size() == 1025 && data["lowSpectrum"].size() > 300,
            "Graph dimensions");
    auto standard = writeWav(folder, "997 equal power stereo", 2, 1.2,
                             [&](int i, int) { return std::sin(tau * 997 * i / 48000) / std::sqrt(2.); });
    near(analyse(standard, s.cache)["lufs"], -3.01, 0.3, "997 Hz 0 dBFS total-power stereo");
    auto dual = writeWav(folder, "997 dual full scale", 2, 1.2,
                         [&](int i, int) { return std::sin(tau * 997 * i / 48000); });
    near(analyse(dual, s.cache)["lufs"], 0., 0.3, "Dual mono full-scale stereo");
    auto inter = writeWav(folder, "Inter sample", 1, 1.2,
                          [&](int i, int) { return 1.15 * std::sin(tau * (0.25 * i + 0.125)); });
    auto isp = analyse(inter, s.cache);
    require((double)isp["samplePeak"] < 0 && (double)isp["truePeak"] > 0.6, "Intersample overshoot");
    auto empty = writeWav(folder, "Empty", 1, 1.2, [](int, int) { return 0.; });
    auto inverted = writeWav(folder, "Side", 2, 1.2, [&](int i, int c) { return tone(i, c) * (c ? -1 : 1); });
    auto dc = writeWav(folder, "Offset", 1, 1.2, [&](int i, int c) { return 0.03 + tone(i, c); });
    auto clipped =
        writeWav(folder, "Clipped", 1, 1.2, [&](int i, int c) { return std::clamp(tone(i, c) * 19., -1., 1.); });
    auto nearMono = writeWav(folder, "Near", 2, 1.2, [&](int i, int c) {
        return tone(i, c) + (c ? 0.0008 * std::sin(tau * 307 * i / 48000) : 0.);
    });
    auto quiet = writeWav(folder, "Quiet", 1, 1.2, [&](int i, int c) { return 0.015 * tone(i, c); });
    auto noisy = writeWav(folder, "Gaps", 1, 2, [&](int i, int c) { return (i < 48000 ? 7. : 0.04) * tone(i, c); });
    auto kickBurst = [&](int i, int) {
        double age = (i % 48000) / 48000.;
        return age < .3 ? .8 * std::exp(-12 * age) * std::sin(tau * 60 * age) : 0.;
    };
    auto kick = writeWav(folder, "Kick 60", 1, 4, kickBurst);
    auto mainsSignal = [&](int i, double hz, int lastHarmonic) {
        double phase = tau * hz * i / 48000.;
        double value = 0;
        for (int h = 1; h <= lastHarmonic; ++h) value += .003 / h * std::sin(h * phase);
        return value;
    };
    juce::Random noise(72);
    auto hum = writeWav(folder, "Mains", 1, 4, [&](int i, int c) {
        return kickBurst(i, c) + mainsSignal(i, 50, 3) + .016 * (noise.nextDouble() - .5);
    });
    auto weakEvidence = writeWav(folder, "One harmonic", 1, 4, [&](int i, int c) {
        return kickBurst(i, c) + mainsSignal(i, 60, 2);
    });
    auto activeOnly = writeWav(folder, "Active mains notes", 1, 4, [&](int i, int c) {
        return kickBurst(i, c) + (i % 48000 < 14400 ? 20 * mainsSignal(i, 60, 4) : 0.);
    });
    auto usHum = writeWav(folder, "Stable 60", 1, 4, [&](int i, int c) {
        return kickBurst(i, c) + mainsSignal(i, 59.9, 4);
    });
    auto wandering = writeWav(folder, "Unstable pitch", 1, 4, [&](int i, int c) {
        return kickBurst(i, c) + mainsSignal(i, (i / 48000) % 2 ? 50.7 : 49.3, 4);
    });
    auto detuned = writeWav(folder, "Unrelated peaks", 1, 4, [&](int i, int c) {
        double t = tau * i / 48000.;
        return kickBurst(i, c) + .003 * std::sin(50 * t) + .002 * std::sin(102 * t) + .001 * std::sin(148 * t);
    });
    auto bits = writeWav(folder, "Padded", 1, 1, tone, 44100, true);
    auto arp =
        writeWav(folder, "Dynamic", 1, 14, [&](int i, int c) { return (i < 7 * 48000 ? 1. : 5.) * tone(i, c); });
    near(analyse(arp, s.cache)["lra"], 20 * std::log10(5.), 0.5, "EBU LRA from gated three-second windows");
    auto left = writeWav(folder, "Room L", 1, 1.2, tone);
    auto right = writeWav(folder, "Room R", 1, 1.2, [&](int i, int c) { return tone(i, c) * 0.6; });
    auto guitarL = writeWav(folder, "Gtr L", 1, 1.2, tone);
    auto guitarR =
        writeWav(folder, "Gtr R", 1, 1.2, [&](int i, int) { return 0.1 * std::sin(tau * 623 * i / 48000); });
    auto gatedTone = writeWav(folder, "Sparse", 1, 2, [&](int i, int c) { return i < 48000 ? tone(i, c) : 0; });
    auto act = analyse(gatedTone, s.cache);
    near(act["activity"], 50, 0.1, "Activity percentage");
    near(act["rms"], -23.01, 0.05, "Silent gaps excluded");
    require(folder.getChildFile("Readme.md").replaceWithText("Session notes"), "Notes fixture");
    require(folder.getChildFile("Bad.wav").replaceWithText("unreadable"), "Bad audio fixture");
    auto reference = writeWav(folder, "Ref Mix", 1, 0.25, tone);
    auto archive = s.library.getChildFile("Delivery.zip");
    {
        juce::ZipFile::Builder zip;
        zip.addFile(sine, 5, "Audio/Lead.wav");
        zip.addFile(reference, 1, "Audio/Ref Mix.wav");
        auto stream = archive.createOutputStream();
        require(stream && zip.writeToStream(*stream, nullptr), "Build ZIP fixture");
    }
    auto invalid = s.library.getChildFile("Unreadable.rar");
    require(invalid.replaceWithText("invalid archive"), "Archive fixture");
    s.sevenZip = root.getChildFile("missing-7z.exe");
    auto scanZip = [&](const String &folderName, const String &member, bool second = true) {
        auto dir = root.getChildFile(folderName);
        require(dir.createDirectory().wasOk(), "Create ZIP fixture folder");
        juce::ZipFile::Builder zip;
        zip.addFile(sine, 5, member);
        if (second) zip.addFile(reference, 1, "Reference.wav");
        auto stream = dir.getChildFile("Session.zip").createOutputStream();
        require(stream && zip.writeToStream(*stream, nullptr), "Build ZIP member name fixture");
        stream.reset();
        return scanLibrary(dir, s);
    };
    auto comp = scanZip("comp-folder", "Comp/Lead.wav");
    require(comp.size() == 1 && comp[0].error.isEmpty() && comp[0].tracks.contains("Comp/Lead.wav"), "Accept Comp/Lead.wav");
    require(scanZip("one-file", "Only.wav", false).empty(), "One-file ZIP is not a session");
    auto single = root.getChildFile("one-file");
    require(sine.copyFileTo(single.getChildFile("One.wav")) && scanLibrary(single, s).empty(),
            "One-file folder is not a session");
    std::array<char,22> emptyZip{'P','K',5,6};
    require(single.getChildFile("Empty.zip").replaceWithData(emptyZip.data(), emptyZip.size()) &&
            scanLibrary(single, s).empty(), "An empty ZIP is not a session");
    auto com1 = scanZip("device-name", "COM1.wav");
    require(com1.size() == 1 && com1[0].error.isNotEmpty(), "Reject COM1.wav");
    auto lptx = scanZip("lpt-folder", "LPTx/Lead.wav");
    require(lptx.size() == 1 && lptx[0].error.isEmpty() && lptx[0].tracks.contains("LPTx/Lead.wav"), "Accept LPTx/Lead.wav");
    auto lpt1 = scanZip("lpt-device", "LPT1.wav");
    require(lpt1.size() == 1 && lpt1[0].error.isNotEmpty(), "Reject LPT1.wav");
    {
        auto dir = root.getChildFile("native tar");
        require(dir.createDirectory().wasOk(), "Create TAR fixtures");
        juce::MemoryOutputStream tar;
        auto add = [&](const char *name, const File &source) {
            std::array<char,512> header{};
            std::memcpy(header.data(), name, std::strlen(name));
            std::snprintf(header.data()+124, 12, "%011llo", static_cast<unsigned long long>(source.getSize()));
            std::fill_n(header.data()+148, 8, ' ');
            header[156] = '0';
            std::memcpy(header.data()+257, "ustar", 5);
            unsigned sum = 0;
            for (auto c : header) sum += static_cast<unsigned char>(c);
            std::snprintf(header.data()+148, 7, "%06o", sum);
            tar.write(header.data(), header.size());
            juce::FileInputStream input(source);
            tar.writeFromInputStream(input, -1);
            tar.writeRepeatedByte(0, size_t((512-source.getSize()%512)%512));
        };
        add("./Band/Lead.wav", sine);
        auto one = tar.getMemoryBlock();
        one.append(juce::MemoryBlock(1024, true).getData(), 1024);
        require(dir.getChildFile("single.tar").replaceWithData(one.getData(), one.getSize()), "Single TAR");
        add("./Band/Ref Mix.wav", reference);
        tar.writeRepeatedByte(0, 1024);
        for (String ext : {".tar", ".tgz", ".tar.gz"}) {
            auto file = dir.getChildFile("Song" + ext);
            if (ext == ".tar") require(file.replaceWithData(tar.getData(), tar.getDataSize()), "Create TAR");
            else {
                juce::GZIPCompressorOutputStream zip(file.createOutputStream().release(), 1, true, 31);
                require(zip.write(tar.getData(), tar.getDataSize()), "Create gzip TAR");
            }
        }
        auto found = scanLibrary(dir, s);
        require(found.size() == 3, "Discover native TAR variants with two audio members");
        for (auto &session : found) {
            StringArray pending;
            require(session.title() == "Song" && session.error.isEmpty() && prepare(session, s, {}, &pending).wasOk() &&
                        pending.size() == 2 && !session.trackRoot.exists(), "List TAR without extracting");
            require(prepare(session, s).wasOk() && session.unreadable.empty() &&
                        session.trackRoot.getChildFile("Band/Lead.wav").hasIdenticalContentTo(sine) &&
                        session.trackRoot.getChildFile("Band/Ref Mix.wav").hasIdenticalContentTo(reference),
                    "Extract native TAR WAVs");
        }
        tar.reset();
        add("../Outside.wav", sine);
        tar.writeRepeatedByte(0, 1024);
        auto unsafe = dir.getChildFile("unsafe.tar");
        require(unsafe.replaceWithData(tar.getData(), tar.getDataSize()), "Create unsafe TAR");
        Session bad{unsafe, true};
        require(prepare(bad, s).failed() && !bad.trackRoot.exists(), "Reject escaping TAR member");
    }
    auto sessions = scanLibrary(s.library, s);
    require(sessions.size() == 3, "Library folder and archives");
    auto find = [&](File f) -> Session {
        for (auto &ss : sessions)
            if (ss.source == f) return ss;
        throw std::runtime_error("Missing session");
    };
    auto zipped = find(archive);
    auto archivePreview = ui::openCached(zipped, s);
    require(archivePreview.pending == 2 && archivePreview.session.unreadable.empty() && !zipped.trackRoot.exists(),
            "Opening a new archive lists tracks without extraction or analysis");
    require(zipped.tracks.size() == 2 && zipped.references.size() == 1 && prepare(zipped, s).wasOk(),
            "Extract ZIP");
    require(zipped.trackRoot.isAChildOf(s.cache) &&
                zipped.trackRoot.getChildFile("Audio/Lead.wav").hasIdenticalContentTo(sine),
            "Cached extraction data");
    for (const auto &name : zipped.tracks)
        require(analyse(zipped.trackRoot.getChildFile(name), s.cache).hasProperty("pcmHash"),
                "Cache archive track");
    require(ui::openCached(zipped, s).pending > 0 && !s.cache.getChildFile("music").exists(),
            "Cached track measurements do not start missing music analysis on open");
    AnalysisJob archiveJob(zipped, s, object());
    while (!archiveJob.progress().done) juce::Thread::sleep(10);
    auto stages = archiveJob.progress();
    require(stages.step == planningTracks && !stages.canCancel() && stages.completed[extracting] >= 2 &&
            stages.completed[measuring] == 2 && stages.completed[instruments] == 2 &&
            stages.completed[vocals] == 2 && stages.completed[relations] > 0 &&
            stages.completed[planningTracks] == 2 && stages.completed == stages.totals,
            "Archive analysis preserves per-stage counts through the final plan");
    Progress live;
    live.step = alignment;
    require(live.canCancel(), "Align can be cancelled");
    live.step = planningTracks;
    require(!live.canCancel(), "A running final plan cannot be cancelled");
    require(archiveJob.progress().error.isEmpty() && ui::openCached(zipped, s).pending == 0,
            "Previously analysed archive opens from its complete cache");
    auto damaged = zipped.trackRoot.getChildFile("Audio/Lead.wav");
    require(damaged.appendData("x", 1), "Simulate an incomplete extraction cache entry");
    auto cachePreview = ui::openCached(zipped, s);
    require(cachePreview.pending == 1 && cachePreview.session.unreadable.empty() &&
                damaged.getSize() == sine.getSize() + 1,
            "Archive preview leaves changed extraction pending without rewriting it");
    require(find(invalid).error.contains("7-Zip"), "Unreadable RAR reason");
    auto session = find(folder);
    auto preview = ui::openCached(session, s);
    require(preview.pending > 0 && preview.data.count(sine.getFileName()) &&
                preview.session.unreadable.empty() && preview.result.tracks.empty() &&
                preview.estimatedSeconds > 0,
            "Opening lists uncached audio without probing its header");
    require(session.notes.size() == 1 && session.references.size() == 1, "Readme and reference listing");
    auto late = writeWav(folder, "Late delivery", 1, 0.5, tone);
    AnalysisJob job(session, s, object());
    while (!job.progress().done)
        juce::Thread::sleep(15);
    require(job.measurements.count(late.getFileName()) == 1, "Discover a track delivered after the library scan");
    require(job.progress().error.isEmpty() && job.session.unreadable.count("Bad.wav"),
            "Pool completed with corrupt track isolated");
    auto warning = [&](File f, String label) -> const Warning & {
        for (auto &t : job.result.tracks)
            if (t.name == f.getFileName())
                for (auto &w : t.warnings)
                    if (w.name == label) return w;
        throw std::runtime_error(("Missing " + label + " on " + f.getFileName()).toStdString());
    };
    require(warning(empty, "Empty").checked && warning(copy, "Duplicate").checked, "Empty and duplicate exclusion");
    require(warning(standard, "Fake stereo").checked && warning(inverted, "OUT Ø"_js).checked, "Stereo warnings");
    require(!warning(nearMono, "Near mono").checked && !warning(noisy, "Bleed/Noise").checked &&
                !warning(quiet, "Low level").selectable,
            "Near mono, bleed and low-level warnings");
    require(warning(dc, "DC").detail.isNotEmpty() && warning(clipped, "Clipping").severity == Warning::red,
            "DC and clipping");
    require((int)job.measurements[hum.getFileName()]["humHz"] == 50 && warning(hum, "Hum").checked, "50 Hz hum");
    require((int)job.measurements[usHum.getFileName()]["humHz"] == 60, "60 Hz stationary harmonic series in gaps");
    for (auto &file : {kick, weakEvidence, activeOnly, wandering, detuned})
        require((int)job.measurements[file.getFileName()]["humHz"] == 0, "No mains warning on " + file.getFileName());
    require((int)job.measurements[bits.getFileName()]["realBits"] == 16 && !warning(bits, "Bits").selectable,
            "16 in 24 bit");
    require(warning(left, "L/R pair").checked && !warning(right, "L/R level").checked &&
                !warning(guitarL, "L/R pair").checked,
            "Stereo pair and doubled takes");
    require(warning(inter, "True peak").severity == Warning::red, "True peak warning");
    require((juce::int64)job.measurements[clipped.getFileName()]["firstClip"] >= 0, "First clipping location");
    require(job.result.warnings.size() >= 3, "Session mains, mixed rate and unreadable warnings");
    int leads = 0;
    for (auto &t : job.result.tracks)
        if (types()[t.classification.type].name == "Lead vocal") ++leads;
    require(leads == 1, "Only one session lead");
    auto state = object();
    require(saveDecisions(stateFile(s, session), state, inverted.getFileName(),
                          {{juce::Identifier(legacyLabel("fix_OUT Ø"_js)), false}}), "Store legacy warning choice");
    auto prior = review(session, job.measurements, s.aliases, readState(s, session));
    require(std::any_of(prior.tracks.begin(), prior.tracks.end(), [&](const Track &t) {
                auto *w = ui::warningOf(t, "OUT Ø"_js);
                return t.name == inverted.getFileName() && w && !w->checked;
            }), "Preserve earlier unticked polarity warning on its track");
    auto sessionRows = ui::warningRows(prior);
    require(std::none_of(sessionRows.begin(), sessionRows.end(), [](const auto &row) {
                return StringArray{"OUT Ø"_js, "Align", "Hum", "DC", "Dynamics", "Fake stereo"}.contains(row.warning.name);
            }), "Automatic track fixes stay out of session warnings");
    auto cachedSession = ui::openCached(session, s);
    require(cachedSession.pending == 0 && cachedSession.session.unreadable.count("Bad.wav") &&
                cachedSession.result.tracks.size() == job.result.tracks.size(),
            "Fully measured session opens directly from cache");
    {
        const auto &mic = *std::find_if(job.result.tracks.begin(), job.result.tracks.end(),
                                        [&](auto &t) { return t.name == left.getFileName(); });
        auto edited = object(), entry = object(), mix = object(), channels = object(), fader = object();
        for (auto key : {"zaoYinMen", "dengHuaQi", "xiaoGuoQiChuanJie", "duiQi", "gain", "dc"})
            put(entry, key, object());
        put(entry, "handName", "Wide Left");
        put(edited, mic.name, entry);
        put(edited, mic.partner, entry.clone());
        put(fader, "db", -7.);
        put(fader, "pan", -.7);
        put(fader, "mute", true);
        put(channels, mic.name, fader);
        put(mix, "channels", channels);
        put(edited, "hunYinQi", mix);
        setTrackType(edited, mic, mic.classification.type, mic.classification.version);
        require(edited[juce::Identifier(mic.name)]["duiQi"].isObject(), "confirming the same type keeps manual settings");
        setTrackType(edited, mic, findType("Snare"), "Top");
        auto rebuilt = review(session, job.measurements, s.aliases, edited);
        for (auto &t : rebuilt.tracks)
            if (t.name == mic.name || t.name == mic.partner) {
                require(t.classification.type == findType("Snare") && t.classification.version == "Top" &&
                            edited[juce::Identifier(t.name)]["handName"].toString() == "Wide Left",
                        "type correction applies to the stereo pair and preserves names");
                for (auto key : {"zaoYinMen", "dengHuaQi", "xiaoGuoQiChuanJie", "duiQi", "gain", "dc"})
                    require(t.plan[key]["user"].isVoid(), "new type uses the proposal for " + String(key));
            }
        require(ui::sameDecision(rebuilt.mix["channels"][juce::Identifier(mic.name)], fader),
                "changing type preserves mix fader, pan and mute");
    }
    auto all = ui::trackRows(job.result, false), active = ui::trackRows(job.result, true);
    require(all.size() == job.result.tracks.size() && active.size() < all.size(),
            "Hide inactive filters excluded tracks");
    for (auto i : active)
        require(job.result.tracks[i].enabled, "Active row maps to an included track");
    auto warnings = ui::warningRows(job.result);
    require(std::any_of(warnings.begin(), warnings.end(),
                        [](const ui::WarningRow &r) { return r.track.isEmpty() && r.warning.name == "Mains"; }) &&
                std::any_of(warnings.begin(), warnings.end(),
                            [&](const ui::WarningRow &r) {
                                return r.track == left.getFileName() && r.warning.name == "L/R pair";
                            }),
            "Warning window model includes session and track findings");
    require(ui::sessionSummary(job.result).contains("44.1 kHz") &&
                ui::sessionSummary(job.result).contains("48 kHz"),
            "Mixed-rate session header");
    near(ui::spectrumX(20), 0., 1.e-9, "20 Hz is at the left edge");
    near(ui::spectrumX(20000), 1., 1.e-9, "20 kHz is at the right edge");
    near(ui::tiltedDb(-18., 2000), -13.5, 1.e-9, "Spectrum tilt per octave");
    require(ui::seekFraction(-5, 100) == 0 && ui::seekFraction(50, 100) == .5 && ui::seekFraction(105, 100) == 1,
            "Waveform seek bounds");
    require(ui::learnableWords("01_Gonzo_Gonzo_02.wav") == StringArray{"gonzo"},
            "Learn-word menu uses unique words from the source name");
    ui::MeterHold hold;
    hold.update(0, {1.f, .2f}, true);
    require(hold.update(1200, {.3f, .7f}, true) == ui::MeterHold::Pair{1.f, .7f},
            "Meter holds independent input and output peaks");
    require(hold.update(1500, {}, false) == ui::MeterHold::Pair{.3f, .7f} &&
                hold.update(2700, {}, false) == ui::MeterHold::Pair{},
            "Peak hold expires after 1.5 seconds even after stop");
    auto findTrack = [&](const Review &r, const File &f) -> const Track & {
        for (auto &t : r.tracks)
            if (t.name == f.getFileName()) return t;
        throw std::runtime_error("Missing track");
    };
    const auto &originalCopy = findTrack(job.result, copy);
    require(ui::saveInclusion(stateFile(s, session), state, originalCopy, true),
            "Include a duplicate from its track row");
    auto edits = review(session, job.measurements, s.aliases, readState(s, session));
    const auto &included = findTrack(edits, copy);
    require(included.enabled && included.output.isNotEmpty() && !ui::warningOf(included, "Duplicate")->checked,
            "Inclusion updates warning and output preview together");
    require(ui::saveWarning(stateFile(s, session), state, included, *ui::warningOf(included, "Duplicate"), true),
            "Apply duplicate action from warnings table");
    auto excluded = review(session, job.measurements, s.aliases, readState(s, session));
    require(!findTrack(excluded, copy).enabled && findTrack(excluded, copy).output.isEmpty(),
            "Exclusion removes output number on reopening");
    const auto &pair = findTrack(job.result, left);
    require(ui::channelsLabel(pair) == "L+R → STEREO"_js &&
            ui::channelsLabel(findTrack(job.result, right)) == "→ R of the pair"_js &&
            ui::channelProposal(findTrack(job.result, standard))->name == "Fake stereo",
            "Original channel proposals distinguish both sides and fake stereo");
    require(ui::saveWarning(stateFile(s, session), state, pair, *ui::warningOf(pair, "L/R pair"), false),
            "Save a stereo-pair warning choice for both sides");
    require(
        saveDecisions(stateFile(s, session), state, left.getFileName(), {{"type", "Overheads"}, {"version", ""}}),
        "Autosave type and version together");
    require(saveDecisions(stateFile(s, session), state, left.getFileName(),
                          {{"removed", true}, {"fix_L/R pair", false}}),
            "Autosave exclusion and warning choices");
    auto reviewed = review(session, job.measurements, s.aliases, readState(s, session));
    auto visible = ui::trackRows(reviewed, false);
    require(std::none_of(visible.begin(), visible.end(), [&](int i) { return reviewed.tracks[i].removed; }),
            "Removed tracks stay out of the table after reopening");
    for (auto &t : reviewed.tracks)
        if (t.name == right.getFileName())
            require(ui::channelsLabel(t) == "MONO" && !ui::warningOf(t, "L/R pair")->checked,
                    "Partner channel label follows saved pair decision");
    for (auto &t : reviewed.tracks)
        if (t.name == left.getFileName()) {
            require(t.removed && types()[t.classification.type].name == "Overheads", "Stored track decisions");
            for (auto &w : t.warnings)
                if (w.name == "L/R pair") require(!w.checked, "Warning override persists");
        }
    auto cached = cachedAnalysis(sine, s.cache);
    require(cached["pcmHash"] == data["pcmHash"] && cached["waveMax"].size() == 2000, "Cache round trip");
    auto json = s.cache.getChildFile("analysis").getChildFile(fileId(sine) + ".json");
    put(cached, "version", -1);
    require(saveJson(json, cached) && cachedAnalysis(sine, s.cache).isVoid(), "Version invalidates cache");
    require(analyse(sine, s.cache, [] { return true; }).hasProperty("error") &&
                cachedAnalysis(sine, s.cache).isVoid(),
            "Cancelled work stays uncommitted");
    auto resumed = analyse(sine, s.cache);
    require(resumed["pcmHash"] == data["pcmHash"], "Resume remeasures deterministically");
    require(sine.setLastModificationTime(sine.getLastModificationTime() + juce::RelativeTime::seconds(2)) &&
                cachedAnalysis(sine, s.cache).isVoid(),
            "Modified file invalidates cache");
    auto oldTime = copy.getLastModificationTime();
    require(copy.appendData("x", 1) && copy.setLastModificationTime(oldTime) &&
                cachedAnalysis(copy, s.cache).isVoid(),
            "Size invalidates cache independently of mtime");
    AnalysisJob cancelled(session, s, object());
    cancelled.cancel();
    while (!cancelled.progress().done)
        juce::Thread::sleep(5);
    require(cancelled.progress().cancelled, "Cancellation reaches the worker");
    AnalysisJob reopened(session, s, object());
    while (!reopened.progress().done)
        juce::Thread::sleep(5);
    require(!reopened.progress().cancelled && reopened.result.tracks.size() == job.result.tracks.size(),
            "Reopen after cancellation");
    s.maxDepth = 0;
    require(scanLibrary(s.library, s).size() == 2, "Folder depth limit");
    if (auto exe = findSevenZip(); exe.existsAsFile()) {
        auto seven = s.library.getChildFile("Compressed delivery.7z");
        juce::ChildProcess pack;
        require(pack.start({exe.getFullPathName(), "a", "-t7z", "--", seven.getFullPathName(), sine.getFullPathName(),
                            reference.getFullPathName()}), "Start 7-Zip fixture writer");
        pack.readAllProcessOutput();
        require(pack.waitForProcessToFinish(5000) && pack.getExitCode() == 0, "Create real 7z fixture");
        s.sevenZip = File{};
        auto found = scanLibrary(s.library, s);
        auto it = std::find_if(found.begin(), found.end(), [&](const Session &ss) { return ss.source == seven; });
        require(it != found.end() && it->error.isEmpty() && it->tracks.size() == 2, "List real 7z members");
        require(prepare(*it, s).wasOk() && it->unreadable.empty() &&
                it->trackRoot.getChildFile(sine.getFileName()).hasIdenticalContentTo(sine), "Extract real 7z audio");
        std::cout << "External 7-Zip listing and extraction passed\n";
    }
    std::cout << "Streaming DSP, loudness, warnings, session relations, archives, state and cache passed\n"
              << "Mono 1 kHz sine: " << (double)data["lufs"]
              << " LUFS; intersample peak: " << (double)isp["truePeak"] << " dBTP\n";
}
} // namespace
int musicTests(const File &);
int sessionLibraryTests(const File &);
int finishTests(const File &);
void roughMixUiChecks(File);
int dengHuaQiTests(const File &);
int soundTests(const File&);
int localeLayoutTests(const File&);
#if JUCE_LINUX
void collectionFontTest(const File&);
#endif
int xiaoGuoQiChuanJieTests(const File&);
int m10Tests(const File&);
namespace qianzou::ui { int mixerStressChecks(const File &, String); }
int main(int argc,char **argv) {
    testDiagnostics::install();
#if defined(_WIN32)
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#endif
    if (argc == 3 && std::string_view(argv[1]) == "--diagnostic-probe") {
        testDiagnostics::begin("diagnostic probe");
        if (std::string_view(argv[2]) == "terminate") std::terminate();
#if defined(_WIN32)
        RaiseException(EXCEPTION_ACCESS_VIOLATION, EXCEPTION_NONCONTINUABLE, 0, nullptr);
#else
        std::raise(SIGABRT);
#endif
        return 1;
    }
    try {
#if JUCE_LINUX
        if (argc == 3 && std::string_view(argv[1]) == "--font-collection") {
            collectionFontTest(File(String::fromUTF8(argv[2])));
            std::cout << "collection face selected\n";
            return 0;
        }
#endif
        testDiagnostics::begin("snapshot arguments and progress");
        snapshotTests();
        testDiagnostics::begin("classifier locale");
        classifierLocaleTests();
        testDiagnostics::begin("fixture setup");
        initialiseConsoleApp();
        if (argc == 3 && std::string_view(argv[1]) == "--rough-mix") {
            roughMixUiChecks(File(String::fromUTF8(argv[2])));
            return 0;
        }
        juce::TemporaryFile fixture(
            File::getSpecialLocation(File::tempDirectory).getChildFile("qianzou-test-fixture"));
        require(fixture.getFile().createDirectory().wasOk(), "Create private fixture directory");
        if (argc == 2 && std::string_view(argv[1]) == "--session-management") {
            testDiagnostics::begin("session management");
            auto passed = sessionLibraryTests(fixture.getFile());
            std::cout << passed << " session management checks passed\n";
            return 0;
        }
        testDiagnostics::begin("Mixer stress fixture");
        if(argc>1 && std::string_view(argv[1])=="--mixer-case") {
            checks += qianzou::ui::mixerStressChecks(fixture.getFile(), argc>2 ? String(argv[2]) : String{});
            std::cout << checks << " checks passed\n"; return 0;
        }
        checks += qianzou::ui::mixerStressChecks(fixture.getFile(), {});
        testDiagnostics::begin("crash diagnostics");
        diagnosticsTests();
        auto suite = [&](const char *name, auto fn) {
            testDiagnostics::begin(name);
            checks += fn(fixture.getFile());
        };
        testDiagnostics::begin("parallel cache writes");
        parallelCacheWrites(fixture.getFile());
        suite("M10", m10Tests);
        suite("sound", soundTests);
        suite("locale layout", localeLayoutTests);
        suite("session management", sessionLibraryTests);
        suite("FX chains", xiaoGuoQiChuanJieTests);
        suite("project finishing", finishTests);
        testDiagnostics::begin("classifier");
        classifierTests();
        testDiagnostics::begin("table defaults");
        tableDefaults(fixture.getFile());
        testDiagnostics::begin("analysis");
        analysisTests(fixture.getFile());
        suite("processing", processingTests);
        suite("Mixer", hunYinQiTests);
        suite("music", musicTests);
        suite("EQ", dengHuaQiTests);
        testDiagnostics::begin("fixture cleanup");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAILED in " << testDiagnostics::current() << " after " << checks << " checks: " << e.what() << "\n";
        return 1;
    } catch (...) {
        std::cerr << "FAILED in " << testDiagnostics::current() << " with an unknown exception\n";
        return 1;
    }
}
