#include "core/TiaoPingQi.h"
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include "core/RenderMedia.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
#include <numbers>
#include <optional>
#include <random>
using namespace qianzou;
int projectTests(const File&,const Session&,Review,const Settings&);
namespace {
constexpr int sr = 16000;
constexpr double tau = 2 * std::numbers::pi;
using Signal = std::vector<double>;
void wave(const File &f, const Signal &x, int rate = sr, std::optional<juce::int64> stamp = {}) {
    std::unique_ptr<juce::OutputStream> out = f.createOutputStream();
    auto format = juce::AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(1).withBitsPerSample(24);
    if (stamp) format = format.withMetadataValues({{juce::WavAudioFormat::bwavTimeReference, String(*stamp)},
                                                   {juce::WavAudioFormat::bwavDescription, "Timing fixture"}});
    auto writer = juce::WavAudioFormat().createWriterFor(
        out, format);
    std::vector<float> pcm;
    pcm.reserve(x.size());
    for (auto s : x)
        pcm.push_back((float)s);
    const float *p[]{pcm.data()};
    if (!writer || !writer->writeFromFloatArrays(p, 1, (int)x.size()))
        throw std::runtime_error("M6 fixture write");
}
double difference(const Signal &a, const Signal &b, size_t shift = 0) {
    if (b.size() != a.size() + shift)
        return 100.;
    double peak = 0;
    for (size_t i = 0; i < a.size(); ++i)
        peak = std::max(peak, std::abs(a[i] - b[i + shift]));
    return peak;
}
var rowFor(const var &manifest, String name) {
    auto rows = manifest["outputs"];
    for (int i = 0; i < rows.size(); ++i)
        if (rows[i]["original"].toString() == name)
            return rows[i];
    return {};
}
Signal read(const File &f) {
    double rate = 0;
    return readAudio(f, rate).at(0);
}
std::vector<std::tuple<int, double, int>> notes(const File &f) {
    auto stream = f.createInputStream();
    juce::MidiFile midi;
    if (!stream || !midi.readFrom(*stream))
        throw std::runtime_error("M6 MIDI read");
    midi.convertTimestampTicksToSeconds();
    std::vector<std::tuple<int, double, int>> out;
    for (auto e : *midi.getTrack(0))
        if (e->message.isNoteOn() && e->message.getChannel() == 10)
            out.emplace_back(e->message.getNoteNumber(), e->message.getTimeStamp(), e->message.getVelocity());
    return out;
}
} // namespace
int finishTests(const File &root) {
    int count = 0;
    auto check = [&](bool ok, String msg) {
        if (!ok)
            throw std::runtime_error(("M6: " + msg).toStdString());
        ++count;
    };
    {
        auto dir = root.getChildFile("filter and pair order");
        check(dir.createDirectory().wasOk(), "Create filter fixture");
        Session session{dir};
        session.trackRoot = dir;
        Settings settings;
        Track t;
        t.name = "Drift.wav";
        t.plan = object();
        auto enable = [](Track &track, const char *key) {
            auto op = object(), v = object();
            put(v, "enabled", true);
            put(op, "value", v);
            put(track.plan, key, op);
            return v;
        };
        auto dc = enable(t, "dc");
        Signal source(8 * sr);
        for (size_t i = 0; i < source.size(); ++i)
            source[i] = .06 + .03 * std::sin(tau * .5 * i/sr) + .08 * std::sin(tau * 100 * i/sr);
        auto file = dir.getChildFile(t.name);
        wave(file, source);
        check(double(analyse(file, dir.getChildFile("cache"))["dcDrift"]) > .02, "Measure slow DC drift");
        auto run = [&] { return prepareAudio(session, t, sr, settings, true).audio[0]; };
        auto automatic = run();
        settings.dcMode = "mean";
        check(automatic == run(), "Auto subtracts mean without filtering drift");
        settings.dcMode = "off";
        auto dry = read(file);
        check(run() == dry && std::abs(dry[sr]-automatic[sr]-.06) < 1.e-5, "Off preserves the measured offset");
        settings.dcMode = "filter";
        auto wet = run();
        auto projection = [&](double hz, bool cosine) {
            double sum = 0;
            for (int i = 2*sr; i < 6*sr; ++i)
                sum += wet[i] * (cosine ? std::cos(tau*hz*i/sr) : std::sin(tau*hz*i/sr));
            return sum / (2*sr);
        };
        check(std::abs(projection(.5, false)) < .005 && std::abs(projection(100, false)-.08) < .0001 &&
              std::abs(projection(.5, true)) < 1.e-5, "Drift filter rejects subsonic drift with zero phase");
        put(dc, "enabled", false);
        check(run() == dry, "Per-track DC bypass overrides filter mode");
        auto hp = enable(t, "hpf");
        put(hp, "hz", 200.);
        put(hp, "phase", "Min");
        for (int order : {1, 2, 4}) {
            settings.hpfOrder = order;
            for (String option : {"A", "B"}) {
                put(hp, "option", option);
                auto expected = Audio{dry};
                filter(expected, sr, 200., option == "A" ? 12 : order*12, true, false);
                check(run() == expected[0], "A/B use the same cutoff and selected HPF order");
            }
        }
        put(hp, "slope", 18);
        auto manual = Audio{dry};
        filter(manual, sr, 200., 18, true, false);
        check(run() == manual[0], "Explicit HPF slope overrides global order");
        Signal shortMic(sr/8);
        shortMic.back() = .5;
        wave(dir.getChildFile("Short.wav"), shortMic);
        Track partner;
        partner.plan = object();
        auto align = enable(partner, "duiQi");
        put(align, "ms", 10.);
        put(align, "invert", true);
        t.plan = object();
        put(t.plan, "joinTrack", "Short.wav");
        put(t.plan, "joinPlan", partner.plan);
        put(t.plan, "joinGain", .5);
        auto pair = prepareAudio(session, t, sr, settings, true).audio;
        check(pair.size() == 2 && pair[0] == dry && pair[1].size() == dry.size() &&
              std::abs(pair[1][shortMic.size()-1+sr/100] + .25) < 1.e-6,
              "Pair formation preserves the short mic's inverted, level-matched hit after Align");
        StringArray path;
        for (auto stage : processingPath) path.add(stage.key);
        check(path[0] == "format" && path[1] == "hum" && path[2] == "duiQi" &&
              path.indexOf("dc") == path.indexOf("lpf")+1 && !path.contains("quLouYin"),
              "Displayed processing order and independent bleed control");
    }
    const size_t frames = sr * 4;
    Signal voice(frames), beat(frames);
    for (size_t i = 0; i < frames; ++i) {
        double sec = i / (double)sr, age = std::fmod(sec, 1.);
        if (age >= .1 && age < .65)
            voice[i] = std::pow(10., ((int)sec % 2 ? -18. : -6.) / 20.) * std::sin(tau * 250 * sec);
    }
    auto v = tiaoPingQiSettings("Firm");
    auto ride = levelRide(vocalLevels({voice}, sr), .02, v);
    Audio printed{voice};
    applyRide(printed, sr, ride.points);
    auto final = levelRide(vocalLevels(printed, sr), .02, v);
    check(ride.phrases.size() == 4 && ride.beforeSpread > 11 && final.beforeSpread < 1.,
          "phrase riding narrows a 12 dB spread");
    auto phraseEdit=object(),manual=object();put(phraseEdit,"db",6.);put(phraseEdit,"strength",100.);
    put(manual,"p0",phraseEdit);auto adjusted=v.clone();put(adjusted,"manual",manual);put(adjusted,"up",50.);
    check(std::abs(levelRide(vocalLevels({voice},sr),.02,adjusted).phrases.front().db-3.)<.001,"hand-set phrase follows the Up control");
    Signal stepped(sr);
    for (int i = 0; i < sr; ++i)
        stepped[i] = (i < sr / 3 || i > 2 * sr / 3 ? .4 : .1) * std::sin(tau * 250 * i / sr);
    put(v, "phrases", false);
    auto words = levelRide(vocalLevels({stepped}, sr), .02, v);
    Audio even{stepped};
    applyRide(even, sr, words.points);
    check(!words.words.empty() && std::abs(even[0][sr / 2 + 16]) > 2.3 * std::abs(stepped[sr / 2 + 16]),
          "word ride lifts a quiet interior word");
    put(v, "words", false);
    auto off = levelRide(vocalLevels({voice}, sr), .02, v);
    Audio untouched{voice};
    applyRide(untouched, sr, off.points);
    check(off.points.empty() && untouched[0] == voice, "disabled gain layers are bit-identical");
    for (auto [at, level] : {std::pair{.125, .28}, {.625, .52}, {1.125, .9}}) {
        int onset = juce::roundToInt(sr * at);
        for (int j = 0; j < sr / 12; ++j)
            beat[onset + j] = level * std::exp(-75. * j / sr) * std::cos(tau * 82 * j / sr);
    }
    for (auto kind : {"Kick", "Snare", "Tom"}) {
        auto hits = drumHits({beat}, sr, kind);
        check(hits.size() == 3, String(kind) + " hit count");
        for (int j = 0; j < 3; ++j) {
            check(std::abs(hits[j].frame / (double)sr - (.125 + .5 * j)) < .001, "sample-refined onset");
            if (j)
                check(hits[j].velocity > hits[j - 1].velocity, "velocity follows attack strength");
        }
        check(drumNote(kind, 0) == (String(kind) == "Kick"    ? 35
                                    : String(kind) == "Snare" ? 38
                                                              : 50),
              "channel 10 note map");
    }
    auto m = object();
    put(m, "fixed", true);
    put(m, "bpm", 120.);
    put(m, "measuredFixed", true);
    put(m, "measuredBpm", 120.);
    put(m, "downbeat", .125);
    auto lead = leadFrames(m, sr, true);
    check(lead == 30000, "first downbeat on a four-beat boundary");
    auto ticks = beatFrames(m, sr, frames + lead, lead, true);
    check(ticks.size() > 4 && ticks[0] == 0 && ticks[4] == lead + sr / 8, "count-in from project start");
    for (size_t i = 1; i < ticks.size(); ++i)
        check(ticks[i] - ticks[i - 1] == sr / 2, "equal beat spacing");
    auto eligibility = m.clone();
    for (auto bpm : {60., 120., 240., 110.}) {
        put(eligibility, "bpm", bpm);
        check(clickAvailable(eligibility) == (bpm != 110.), "click only for measured pulse or half/double");
    }
    put(eligibility, "measuredFixed", false);
    check(!clickAvailable(eligibility) && renderGrid(eligibility).bpm == 120,
          "variable pulse uses average grid with no click");
    put(eligibility, "measuredBpm", 0.);
    check(leadFrames(eligibility, sr, true) == 0, "no measured pulse gives no padding");
    auto withMap = m.clone();
    put(withMap, "changes", juce::Array<var>{object()});
    check(!clickAvailable(withMap) && leadFrames(withMap, sr, true) == 0, "Notes changes preserve song time");
    auto dir = root.getChildFile("M6 session");
    dir.createDirectory();
    auto home = root.getChildFile("M6 home");
    Settings settings;
    settings.home = home;
    settings.cache = home.getChildFile("cache");
    Session session;
    session.source = session.trackRoot = dir;
    auto detected = object();
    put(detected, "bpm", 120.);
    put(detected, "fixed", true);
    put(detected, "downbeat", .125);
    session.musicalAnalysis = object();
    put(session.musicalAnalysis, "detected", detected);
    auto state = object(), opts = object();
    put(opts, "preset", presetData("As recorded"));
    put(state, "sessionOptions", opts);
    std::map<String, var> data;
    auto add = [&](String name, const Signal &x) {
        auto f = dir.getChildFile(name);
        wave(f, x);
        session.tracks.add(name);
        data[name] = analyse(f, settings.cache);
        auto e = object();
        put(e, "hunYinQi", true);
        if (name == "Ldvox.wav") {
            auto op = tiaoPingQiSettings("Firm");
            put(op, "enabled", true);
            put(e, "tiaoPingQi", op);
        }
        put(state, name, e);
    };
    add("Ldvox.wav", voice);
    add("Kick In.wav", beat);
    auto r = review(session, data, {}, state);
    auto vocal = std::find_if(r.tracks.begin(), r.tracks.end(), [](auto &t) { return t.name == "Ldvox.wav"; });
    check(vocal != r.tracks.end() && enabled(vocal->plan["tiaoPingQi"]), "track-specific leveler");
    {
        auto stampedDir = root.getChildFile("BWF takes");
        stampedDir.createDirectory();
        Session aligned = session;
        aligned.source = aligned.trackRoot = stampedDir;
        constexpr juce::int64 origin = 321987;
        constexpr int oddRate = 16001;
        aligned.tracks.add("Room.wav");
        wave(stampedDir.getChildFile("Room.wav"), Signal(voice.begin(),voice.begin()+sr), 48000, origin * 48000);
        wave(stampedDir.getChildFile("Ldvox.wav"), voice, sr, origin * sr + sr/5);
        wave(stampedDir.getChildFile("Kick In.wav"), beat, oddRate, origin * oddRate + 8001);
        auto measured = data;
        measured.try_emplace("Room.wav");
        for (auto &[name, d] : measured) d = analyse(stampedDir.getChildFile(name), settings.cache);
        auto placedState = state.clone();
        auto vocalEntry = placedState["Ldvox.wav"];
        auto strip = quChuJingYinSettings("Vocals");
        put(strip, "enabled", true);
        put(vocalEntry, "quChuJingYin", strip);
        auto placed = review(aligned, measured, {}, placedState);
        RenderOptions o;
        o.rate = 48000;
        o.snapToGrid = o.spikes = o.originals = true;
        o.destination = root.getChildFile("BWF export");
        auto stamped = renderSession(aligned, placed, settings, o).folder;
        auto report = juce::JSON::parse(stamped.getChildFile("Report/report.json"));
        auto row = rowFor(report, "Kick In.wav");
        auto framesIn = std::llround(beat.size() * 48000. / oddRate);
        auto shift = std::llround(8001. * 48000. / oddRate);
        auto gridLead = std::llround(48000. * double(report["gridLeadInSeconds"]));
        auto attacks = drumHits(resample({beat}, oddRate, 48000), 48000, "Kick");
        check(attacks.size() == 3, "independent rate conversion retains three attacks");
        auto expected = shift + gridLead + attacks.front().frame;
        auto midi = notes(stamped.getChildFile("Drum MIDI/Kick MIDI.mid"));
        auto spikes = read(stamped.getChildFile("Audio/Kick spikes.wav"));
        auto renderedData = analyse(stamped.getChildFile(row["path"].toString()), settings.cache);
        check((juce::int64)renderedData["timeReference"] == origin * 48000 - gridLead,
              "rendered BWF carries the absolute start of its padded timeline");
        auto voiceRow = rowFor(report, "Ldvox.wav");
        auto points = readEnvelope(voiceRow["levelEnvelope"]);
        auto vocalStart = gridLead / 48000. + .2;
        check(voiceRow["clips"].size() && !points.empty() &&
                  std::abs(double(voiceRow["clips"][0][0]) - (vocalStart + .075)) < .02 &&
                  std::abs(points.front().at - (vocalStart + .1)) < .025,
              "strip clips and Leveler phrases follow the stamped vocal and grid lead");
        check((juce::int64)measured["Kick In.wav"]["timeReference"] == origin * oddRate + 8001 &&
                  (juce::int64)report["lengthSamples"] == shift + framesIn + gridLead &&
                  read(stamped.getChildFile(row["path"].toString())).size() == spikes.size(),
              "64-bit BWF time references use each file's rate and the last placed frame");
        auto firstSpike = std::find_if(spikes.begin(), spikes.end(), [](double x) { return x > .1; }) - spikes.begin();
        check(!midi.empty() && std::abs(std::get<1>(midi.front()) * 48000 - firstSpike) < 2 &&
                  std::abs(firstSpike - expected) <= 2,
              "grid lead, BWF drum MIDI and spike WAV share the attack (expected " + String(expected) +
              ", spike " + String((juce::int64)firstSpike) + ", MIDI " +
              (midi.empty() ? String("empty") : String(std::get<1>(midi.front()) * 48000, 2)) + ")");
        auto ref = stampedDir.getChildFile("Ref.wav");
        wave(ref, voice, sr, origin * sr + sr / 4);
        check(std::abs(referenceTiming(aligned, placed, settings, ref).offset + .25) < 1.e-9,
              "external reference uses its own absolute BWF time");
        o.aaf = o.liveSet = true;
        auto again = renderSession(aligned, placed, settings, o).folder;
        auto saved = again.getChildFile("Originals/Room.wav");
        check(saved.existsAsFile() && juce::SHA256(saved) == juce::SHA256(stampedDir.getChildFile("Room.wav")),
              "unchanged-rate original preserves every byte");
        auto rpp = again.getChildFile("BWF takes.rpp").loadFileAsString();
        check(rpp.contains("NAME \"Originals\"\n    ISBUS 1 1") && rpp.contains("MUTESOLO 1 0") &&
                  rpp.contains("Originals/Kick In.wav"), "Reaper originals folder and converted media");
    }
    check(std::any_of(vocal->warnings.begin(), vocal->warnings.end(),
                      [](auto &w) { return w.name == "Dynamics" && w.checked && w.severity == Warning::grey; }),
          "Dynamics turns grey after correction");
    auto bypassState = state.clone();
    auto u = bypassState.getProperty(vocal->name, {})["tiaoPingQi"];
    put(u, "enabled", false);
    auto bypassReview = review(session, data, {}, bypassState);
    auto bypassTrack = std::find_if(bypassReview.tracks.begin(), bypassReview.tracks.end(),
                                    [](auto &t) { return t.name == "Ldvox.wav"; });
    auto bypass = tiaoPingQiAudition(session, bypassReview, *bypassTrack, settings);
    check(bypass.sound.before == bypass.sound.after, "bypassed processor is transparent");
    auto noteState = state.clone();
    auto n = object();
    put(n, "message", "Tempo 134 bpm");
    put(noteState, "notes", n);
    auto mismatch = review(session, data, {}, noteState);
    check(std::any_of(mismatch.warnings.begin(), mismatch.warnings.end(),
                      [](auto &w) { return w.name == "Notes tempo"; }),
          "warn about Notes tempo discrepancy");
    put(n, "message", "Tempo 60 bpm");
    check(!(bool)musicalDecisions(session.musicalAnalysis, noteState)["tempoMismatch"],
          "Notes half-time accepted");
    auto marker = object();
    put(marker, "at", 1.25);
    put(marker, "name", "Middle");
    put(r.music, "markers", juce::Array<var>{marker});
    RenderOptions render;
    render.destination = root.getChildFile("M6 exports");
    render.click = true;
    render.spikes = true;
    render.snapToGrid = true;
    auto folder = renderSession(session, r, settings, render).folder,
         report = folder.getChildFile("Report/report.json");
    auto manifest = juce::JSON::parse(report);
    auto vocalRow = rowFor(manifest, "Ldvox.wav"), kickRow = rowFor(manifest, "Kick In.wav");
    auto dry = read(folder.getChildFile(vocalRow["path"].toString()));
    auto points = readEnvelope(vocalRow["levelEnvelope"]);
    check(points.size() >= 6, "editable DAW envelope serialized");
    check(dry.size() == frames + lead, "padded WAV length");
    check(std::all_of(dry.begin(), dry.begin() + lead, [](double x) { return x == 0; }), "WAV lead-in silent");
    auto kick = read(folder.getChildFile(kickRow["path"].toString())),
         spikes = read(folder.getChildFile("Audio/Kick spikes.wav")),
         click = read(folder.getChildFile("Reference/Click.wav"));
    size_t firstHit = lead + sr / 8;
    check(kick[firstHit] > .1 && spikes[firstHit] > .1 && click[firstHit] > .1 && click.front() > .1,
          "WAV, spikes and click share the padded attack sample");
    auto midi = notes(folder.getChildFile("Drum MIDI/Kick MIDI.mid"));
    check(midi.size() == 3 && std::get<0>(midi[0]) == 35 && std::abs(std::get<1>(midi[0]) * sr - firstHit) < 1.,
          "MIDI attack aligns to padded audio");
    juce::MemoryBlock bytes;
    folder.getChildFile(kickRow["path"].toString()).loadFileAsData(bytes);
    std::string_view raw(static_cast<const char *>(bytes.getData()), bytes.getSize());
    check(raw.find("lead-in 1.875000 s") != raw.npos && (double)manifest["gridLeadInSeconds"] == 1.875,
          "BWF and report lead-in");
    auto project = folder.getChildFile(manifest["project"].toString());
    auto rpp = project.loadFileAsString();
    check(rpp.contains("MARKER 1 3.125000000") && rpp.contains("POSITION 3.125000000") &&
              rpp.contains("LENGTH 3.125000000"),
          "part and adjacent items at identical padded time");
    check(rpp.contains("SOFFS 3.125000000") && rpp.contains("FADEIN 1 0.000000000") && rpp.contains("<VOLENV") &&
              rpp.contains("<SOURCE MIDI"),
          "split source offsets, gain envelope and inline MIDI");
    double itemStart = 0, pointError = 0;
    int envelopeLines = 0;
    bool inEnvelope = false;
    for (auto line : StringArray::fromLines(rpp)) {
        line = line.trim();
        auto fields = StringArray::fromTokens(line, " ", "");
        if (line.startsWith("POSITION "))
            itemStart = fields[1].getDoubleValue();
        else if (line == "<VOLENV")
            inEnvelope = true;
        else if (line == ">")
            inEnvelope = false;
        else if (inEnvelope && line.startsWith("PT ")) {
            auto at = itemStart + fields[1].getDoubleValue();
            ++envelopeLines;
            pointError = std::max(
                pointError, std::abs(20 * std::log10(fields[2].getDoubleValue() / envelopeGain(points, at))));
        }
    }
    check(envelopeLines >= (int)points.size() && pointError < .01,
          "Reaper item-local envelope points equal printed gain through part split");
    auto editor = tiaoPingQiAudition(session, r, *vocal, settings);
    for (auto p : editor.ride.points)
        check(std::abs(20 * std::log10(envelopeGain(points, p.at + lead / (double)sr) / p.gain)) < .01,
              "export gain equals pencil gain at envelope point");
    Audio composed{dry};
    applyRide(composed, sr, points);
    std::shared_ptr<const HunYinQiSection> cuHunSection;
    prepareCuHunSection(folder, manifest, [&](auto s) { cuHunSection = s; }, {}, {});
    auto renderedTracks = cuHunTracks(manifest, r);
    auto desk = cuHunDesk(renderedTracks, manifest, {});
    auto firstMix = juce::JSON::parse(folder.getChildFile("Report/mix.json"));
    {
        auto uiFolder = root.getChildFile("Rough editor").getChildFile(folder.getFileName());
        check(folder.copyDirectoryTo(uiFolder), "Copy Rough mix UI fixture");
        juce::ChildProcess process;
        check(process.start({File::getSpecialLocation(File::currentExecutableFile).getFullPathName(),
                        "--rough-mix", uiFolder.getFullPathName()}), "Launch Rough mix UI checks");
        auto log = process.readAllProcessOutput();
        check(process.waitForProcessToFinish(5000) && process.getExitCode() == 0, "Rough mix UI actions: " + log);
    }
    check(firstMix["sessionId"] == manifest["sessionId"] &&
          juce::JSON::toString(firstMix["channels"]) == juce::JSON::toString(manifest["desk"]["channels"]) &&
          !cuHunLevelsChanged(firstMix, cuHunState(desk)), "Render writes the actual faders and pan to Report/mix.json");
    check(desk.channels.size() == 2 && desk.stretch.length == dry.size() / (double)sr, "whole rendered desk");
    for (auto &c : desk.channels)
        check(c.db == 0. && (double)manifest["desk"]["channels"][juce::Identifier(c.id)]["db"] == 0.,
              "skipping the miniMix exports unity for every channel");
    auto trial = manifest.clone(), hunYinQiButton = object(), channelsById = object(), editedChannel = object();
    put(editedChannel, "db", -8.);
    put(editedChannel, "pan", -.30);
    put(channelsById, vocal->name, editedChannel);
    put(hunYinQiButton, "channels", channelsById);
    put(hunYinQiButton, "opened", true);
    put(trial, "desk", hunYinQiButton);
    auto fromMini = cuHunDesk(renderedTracks, trial, {});
    for (auto &c : fromMini.channels) {
        check(c.id == vocal->name ? (c.db == -8. && c.pan == -.3) : c.db == -35.,
              "Rough mix recalls the desk and parks the absent kick at -35 dB");
    }
    put(hunYinQiButton, "firstDesk", var(StringArray{vocal->name}));
    channelsById.getDynamicObject()->removeProperty(vocal->name);
    auto discarded = cuHunDesk(renderedTracks, trial, {});
    for (auto &c : discarded.channels)
        check(c.db == (c.id == vocal->name ? 0. : -35.),
              "discarding the first balance retains unity only for channels on that desk");
    Ride labels;
    labels.phrases = {{0, 1, -20, 0}, {1, 2, -12, 3}};
    labels.words = {{1, 2, -10, -2}};
    check(labels.counts() == "1 phrase, 1 word ride" && labels.summary().startsWith(labels.counts()),
          "one count for Leveler header and footer");
    Signal audible;
    for (auto &block : cuHunSection->blocks)
        for (auto &stem : block->stems)
            if (stem.id == vocal->name)
                audible.insert(audible.end(), stem.after[0].begin(), stem.after[0].end());
    check(difference(audible, composed[0]) < 1.e-8, "rough desk reads dry render with take automation");
    auto channel =
        std::find_if(desk.channels.begin(), desk.channels.end(), [&](auto &c) { return c.id == vocal->name; });
    channel->mute = true;
    channel->db = -4;
    channel->pan = .37;
    desk.master = -2;
    auto mix = cuHunState(desk);
    check(cuHunLevelsChanged(firstMix, mix), "Changed Rough mix levels qualify for Send on Save");
    auto restored = cuHunDesk(renderedTracks, manifest, mix);
    check(std::any_of(restored.channels.begin(), restored.channels.end(),
                      [&](auto &c) { return c.id == vocal->name && c.mute && c.pan == .37 && c.db == -4; }) &&
              restored.master == -2,
          "rough mute, pan, fader and master round-trip");
    rpp = rpp.replaceFirstOccurrenceOf("<ITEM", "CUSTOMCOLOR 198392\n    <ITEM\n      VOLPAN 0.234567 0.456789",
                                       false);
    project.replaceWithText(rpp, false, false, nullptr);
    String error;
    auto beforeSend = juce::SHA256(project);
    check(saveCuHun(folder, mix, false, error) && juce::SHA256(project) == beforeSend &&
          !cuHunLevelsChanged(juce::JSON::parse(folder.getChildFile("Report/mix.json")), mix),
          "Save mix only updates mix.json independently of DAW faders");
    check(cuHunProjectsEdited(folder, manifest), "Detect external DAW edits before updating");
    check(sendCuHun(folder, mix, error), "send mix: " + error);
    rpp = project.loadFileAsString();
    check(rpp.contains("CUSTOMCOLOR 198392") && rpp.contains("VOLPAN 0.234567 0.456789") &&
              rpp.contains("0.370000") && rpp.contains("MUTESOLO 1 0"),
          "send preserves unrelated REAPER edit and sets channel values");
    {
        auto metaFile = folder.getChildFile("Report/report.json");
        auto current = juce::JSON::parse(metaFile);
        auto editable = cuHunDesk(cuHunTracks(current, r), current, mix);
        auto part = editable.addPart(editable.renderLeadIn + .61, {}, true);
        editable.movePart(part, editable.renderLeadIn + .75, true);
        editable.parts[part].name = "Middle eight";
        auto oldRow = rowFor(current, editable.channels[0].id);
        auto oldFile = folder.getChildFile(oldRow["path"].toString());
        auto audioHash = juce::SHA256(oldFile);
        auto name = renameCuHunChannel(editable, 0, editable.channels.at(1).output);
        check(name.endsWith("_2"), "Resolve duplicate output name on the Rough desk");
        editable.channels[0].db = -19.;
        auto edits = cuHunState(editable);
        auto newFile = folder.getChildFile("Audio/" + name + ".wav");
        check(!saveCuHun(folder, edits, false, error, [] { return false; }) &&
              oldFile.existsAsFile() && !newFile.exists() && juce::SHA256(oldFile) == audioHash,
              "Failed session save restores the original stem and projects");
        check(saveCuHun(folder, edits, false, error), "Save Rough mix marker and tape edits: " + error);
        auto updated = juce::JSON::parse(metaFile);
        auto updatedRow = rowFor(updated, editable.channels[0].id);
        auto reaper = folder.getChildFile(updated["project"].toString()).loadFileAsString();
        String dawXml;
        for (const auto &projectName : *updated["writtenProjects"].getArray()) {
            if (!projectName.toString().endsWith(".dawproject")) continue;
            juce::ZipFile daw(folder.getChildFile(projectName.toString()));
            const int xml = daw.getIndexOfFileName("project.xml");
            if (xml >= 0)
                if (std::unique_ptr<juce::InputStream> stream{daw.createStreamForEntry(xml)})
                    dawXml = stream->readEntireStreamAsString();
        }
        check(!oldFile.exists() && juce::SHA256(newFile) == audioHash && updatedRow["output"].toString() == name &&
              reaper.contains("Audio/" + name + ".wav") && reaper.contains("Middle eight") &&
              reaper.contains(String(editable.parts[part].at, 9)), "Rename WAV and rewrite project on rendered timeline");
        check(dawXml.contains(name) && dawXml.contains("Middle eight"), "DAWproject carries the renamed channel and marker");
        auto recall = cuHunDesk(cuHunTracks(updated, r), updated, juce::JSON::parse(folder.getChildFile("Report/mix.json")));
        check(recall.parts[part].name == "Middle eight" && std::abs(recall.parts[part].at - editable.parts[part].at) < 1.e-9 &&
              recall.channels[0].db == -19. && double(updated["desk"]["channels"].getProperty(editable.channels[0].id, {})["db"]) != -19.,
              "Marker and name rewrite retains the DAW balance when fader Send is declined");
    }
    render.levelEnvelope = false;
    render.destination = root.getChildFile("M6 printed");
    auto printedFolder = renderSession(session, r, settings, render).folder;
    auto wav = read(printedFolder.getChildFile(vocalRow["path"].toString()));
    check(difference(wav, composed[0]) < 1.e-6, "printed samples equal take envelope playback");
    auto previewed = preview(session, r, *vocal, settings);
    auto stems = renderMixGroup(session, r, *vocal, settings, sr, {});
    check(difference(previewed.after[0], wav, lead) < 1.e-6 && difference(stems[0].after[0], wav, lead) < 1.e-6,
          "render, preview, Mixer leveler parity");
    std::vector<HunYinQiChannel> channels(16);
    for (size_t i = 0; i < channels.size(); ++i)
        channels[i].family = i < 11 ? "Drums and percussion" : "Vocals";
    check(cuHunRowBreak(channels) == 11, "two rows keep entire drum kit together");
    Signal sum(sr * 6), ref;
    std::mt19937 eng(16);
    std::uniform_real_distribution<double> noise(-1, 1);
    size_t delay = juce::roundToInt(.1234 * sr);
    ref.resize(sum.size() + delay);
    for (size_t i = 0; i < sum.size(); ++i) {
        double t = i / (double)sr;
        sum[i] = noise(eng) * (.07 + .35 * std::pow(std::sin(7 * t + t * t), 8));
        ref[i + delay] = .4 * sum[i];
    }
    auto timing = compareReference(sum, ref, sr);
    check(timing.agreed >= 3 && std::abs(timing.offset - .1234) < .001, "reference aligned within 1 ms");
    auto rf = dir.getChildFile("Reference.wav");
    wave(rf, ref);
    auto aligned = alignedReference(rf, sr, sum.size(), timing.offset);
    double before = measure({sum}, sr).integrated, after = measure(aligned, sr).integrated;
    double gain = std::pow(10., (before - after) / 20.);
    for (auto &x : aligned[0])
        x *= gain;
    check(difference(sum, aligned[0]) < 1.e-5, "aligned loudness-matched reference reproduces sum");
    auto block = std::make_shared<HunYinQiBlock>();
    block->rate = sr;
    block->frames = sum.size();
    block->stems.push_back({vocal->name, {}, {sum}, {}});
    block->reference = {alignedReference(rf, sr, sum.size(), timing.offset)[0]};
    HunYinQiSection scene;
    scene.rate = sr;
    scene.ready = sum.size();
    scene.blocks = {block};
    HunYinQiDesk matchDesk(r, {});
    for (auto &c : matchDesk.channels) {
        c.db = 0;
        c.pan = -1;
    }
    auto yinLiangPiPeiGain = referenceMatch(scene, matchDesk, -3);
    check(std::abs(powerDb(yinLiangPiPeiGain * yinLiangPiPeiGain) - (-20 * std::log10(.4) - 3.0103)) < .04,
          "desk reference uses whole-song integrated loudness, including mono panning");
    Session refSession;
    refSession.source = refSession.trackRoot = root.getChildFile("Offset song");
    refSession.source.createDirectory();
    wave(refSession.source.getChildFile("Synth.wav"), sum);
    refSession.tracks.add("Synth.wav");
    refSession.references.add("Ref.wav");
    wave(refSession.source.getChildFile("Ref.wav"), ref);
    refSession.musicalAnalysis = session.musicalAnalysis;
    auto rr =
        review(refSession, {{"Synth.wav", analyse(refSession.source.getChildFile("Synth.wav"), settings.cache)}},
               {}, state);
    auto refOptions = render;
    refOptions.drumMidi = refOptions.spikes = false;
    auto refFolder = renderSession(refSession, rr, settings, refOptions).folder;
    auto rm = juce::JSON::parse(refFolder.getChildFile("Report/report.json"));
    auto refPath = rm["referencePath"].toString();
    auto delivered = read(refFolder.getChildFile(refPath));
    check(refPath.startsWith("Reference/") &&
              refFolder.getChildFile("Reference/Original/Ref.wav")
                  .hasIdenticalContentTo(refSession.source.getChildFile("Ref.wav")),
          "render retains aligned reference and its original");
    check(std::abs((double)rm["referenceOffset"] - .1234) < .001 && delivered.size() == sum.size() + lead &&
              std::all_of(delivered.begin(), delivered.begin() + lead, [](double x) { return x == 0.; }),
          "aligned REF shares the session lead-in");
    std::shared_ptr<const HunYinQiSection> refDesk;
    prepareCuHunSection(refFolder, rm, [&](auto s) { refDesk = s; }, {}, {});
    check(refDesk && !refDesk->blocks[0]->reference.empty() &&
              refDesk->blocks[0]->reference[0][lead + 10] == delivered[lead + 10],
          "rough monitor reads the reference WAV from the render");
    auto e = object();
    put(e, "enabled", false);
    Track dbl = *vocal;
    dbl.name = "Lead Dbl.wav";
    dbl.plan = vocal->plan.clone();
    put(dbl.plan, "levelGuide", vocal->name);
    auto linked = r;
    linked.tracks.push_back(dbl);
    auto linkedState = state.clone();
    editTiaoPingQi(linkedState, linked, *vocal, e);
    check(linkedState.getProperty(dbl.name, {})["tiaoPingQi"].hasProperty("enabled") &&
              !(bool)linkedState.getProperty(dbl.name, {})["tiaoPingQi"]["enabled"],
          "bypass follows the vocal double");
    for (auto [type, note] : {std::pair{"Snare", 38}, {"Tom", 50}}) {
        auto f = root.getChildFile(String(type) + ".mid");
        writeDrumMidi(f, drumHits({beat}, sr, type), drumNote(type, 0), sr, lead, renderGrid(m));
        auto events = notes(f);
        check(events.size() == 3 && std::get<0>(events[0]) == note &&
                  std::abs(std::get<1>(events[2]) - 3.) < .001 && std::get<2>(events[0]) < std::get<2>(events[2]),
              String(type) + " MIDI readback");
    }
    std::cout << "Leveler, print/envelope parity, drum assets, grid and rough desk: " << count
              << " checks passed\n";
    return count + projectTests(root,session,r,settings);
}
