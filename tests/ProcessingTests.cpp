#include "core/Processing.h"
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>
#include "core/RenderMedia.h"
#include "core/RenderJobs.h"
#include "core/XiaoGuoQiChuanJie.h"
#include "../tools/SnapshotSession.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <iostream>
#include <map>
#include <mutex>
#include <numbers>
#include <numeric>
#include <thread>

using namespace qianzou;
namespace {
constexpr double tau = 2 * std::numbers::pi;
int count = 0;
void test(bool ok, String name) {
    ++count;
    if (!ok)
        throw std::runtime_error(("M2: " + name).toStdString());
}
Audio signal(double rate, double sec, auto fn) {
    Audio a(1, std::vector<double>((size_t)(rate * sec)));
    for (size_t i = 0; i < a[0].size(); ++i)
        a[0][i] = fn(i / rate);
    return a;
}
double rms(const Audio &a, size_t start, size_t end) {
    double sum = 0;
    for (size_t i = start; i < end; ++i)
        sum += a[0][i] * a[0][i];
    return powerDb(sum / (end - start));
}
void dsp() {
    // At 96 kHz the 27-39 kHz sweep would fold through the 48 kHz output passband.
    auto sweep = signal(96000, 1, [](double t) { return std::sin(tau * (27000 * t + 6000 * t * t)); });
    auto down = resample(sweep, 96000, 48000);
    double rejection = rms(down, 1024, 47000) + 3.01;
    test(rejection < -100, "downsampling image rejection " + String(rejection));
    auto up = resample(signal(24000, .5, [](double t) { return std::sin(tau * (3000 * t + 4500 * t * t)); }),
                       24000, 48000);
    double error = 0, total = 0;
    for (int i = 1024; i < 22500; ++i) {
        double t = i / 48000.;
        auto ref = std::sin(tau * (3000 * t + 4500 * t * t));
        error += std::pow(up[0][i] - ref, 2);
        total += ref * ref;
    }
    test(powerDb(error / total) < -100, "upsampling sweep residual");
    for (bool hp : {true, false})
        for (int slope : {12, 18, 24, 36, 48})
            for (bool zero : {true, false}) {
                auto a = signal(48000, 1, [](double t) { return std::sin(tau * 1000 * t); });
                filter(a, 48000, 1000, slope, hp, zero);
                test(std::abs(rms(a, 12000, 36000) + 6.02) < .08, "Butterworth cut response");
                if (zero) {
                    a = Audio(1, std::vector<double>(24001));
                    a[0][12000] = 1;
                    filter(a, 48000, 1000, slope, hp, true);
                    double asymmetry = 0;
                    for (int k = 1; k < 400; ++k)
                        asymmetry = std::max(asymmetry, std::abs(a[0][12000 - k] - a[0][12000 + k]));
                    test(asymmetry < 1.e-8, "zero-phase symmetry");
                }
            }
    auto hum = [](double t) {
        return .02 * std::sin(tau * 50 * t + .4) + .009 * std::sin(tau * 100 * t) + .005 * std::cos(tau * 150 * t);
    };
    auto contaminated =
        signal(48000, 3, [&](double t) { return hum(t) + (t >= 1 && t < 2 ? .3 * std::sin(tau * 100 * t) : 0); });
    auto before = rms(contaminated, 12000, 36000);
    subtractHum(contaminated, 48000, 50, false);
    test(rms(contaminated, 12000, 36000) < before - 25, "hum rejection");
    test(std::abs(rms(contaminated, 60000, 84000) - powerDb(.045)) < 1, "bass note preserved");
    auto gated =
        signal(48000, 1, [](double t) { return (t > .35 && t < .65 ? .6 : .002) * std::sin(tau * 300 * t); });
    auto g = object();
    put(g, "range", 24.);
    put(g, "threshold", -28.);
    put(g, "release", 20.);
    put(g, "ratio", 6.);
    auto bleed = rms(gated, 8000, 14000), hit = rms(gated, 22000, 28000);
    applyZaoYinMen(gated, 48000, g);
    test(std::abs(rms(gated, 8000, 14000) - bleed + 24) < .4 && std::abs(rms(gated, 22000, 28000) - hit) < .2,
         "gate range and open level");
    auto vox = signal(48000, 1, [](double t) { return t >= .3 && t < .6 ? .3 * std::sin(tau * 330 * t) : 0; });
    auto quChuJingYin = quChuJingYinSettings("Vocals");
    auto clips = quChuJingYinClips(vox, 48000, quChuJingYin);
    test(clips.size() == 1 && std::abs(clips[0].start - .275) < .004 && std::abs(clips[0].end - .75) < .004,
         "strip pre/post-roll");
    auto quietTail = signal(48000, 1, [](double t) {
        return t > .25 && t < .5 ? .1 : t >= .5 && t < .8 ? .008 : 0.;
    });
    put(quChuJingYin, "open", -30.);
    put(quChuJingYin, "close", -50.);
    put(quChuJingYin, "post", 0.);
    put(quChuJingYin, "minClosed", 30.);
    auto linked = quChuJingYinClips(quietTail, 48000, quChuJingYin);
    put(quChuJingYin, "link", false);
    auto independent = quChuJingYinClips(quietTail, 48000, quChuJingYin);
    test(linked.size() == 1 && independent.size() == 1 && std::abs(linked[0].end - .5) < .003 &&
             std::abs(independent[0].end - .8) < .003,
         "linked opening and closing threshold");
    auto gain = object(), v = object();
    put(v, "measure", "RMS");
    put(v, "target", -18.);
    put(v, "ceiling", -6.);
    put(v, "enabled", true);
    put(gain, "value", v);
    auto tone = signal(48000, 1, [](double t) { return .07 * std::sin(tau * 1000 * t); });
    auto boost = requestedGain(tone, 48000, gain, 24);
    auto m = finishAudio(tone, 48000, boost, -6);
    test(std::abs(m.rms + 18) < .1 && m.peak <= -6, "processed RMS target");
    boost = 20;
    m = finishAudio(tone, 48000, boost, -6);
    test(m.peak <= -5.9999, "final ceiling");
    for (auto rate : {44100, 48000, 88200, 96000}) {
        for (auto hz : {19500, 21900}) {
            auto band = signal(rate, .25, [hz](double t) { return .2 * std::sin(tau * hz * t); });
            double before = rms(band, 2048, band[0].size() - 2048), db = 0.;
            finishAudio(band, rate, db, 0.);
            double loss = before - rms(band, 2048, band[0].size() - 2048);
            test(hz == 19500 ? std::abs(loss) < .01 : loss > 35., "ultrasonic transition at " + String(rate));
        }
    }
    Track track;
    track.plan = object();
    put(track.plan, "gain", gain);
    auto chain = xiaoGuoQiChuanJieDefaults(), op = object();
    put(chain, "enabled", true);
    put(chain, "inputMode", "Track level");
    put(chain, "gainIn", -14.);
    put(chain, "plugins", juce::Array<var>{baoHeQiSlot()});
    put(op, "value", chain);
    put(track.plan, "xiaoGuoQiChuanJie", op);
    for (auto mode : {"RMS", "LUFS", "PEAK"}) {
        put(v, "measure", mode);
        auto audio = signal(48000, 1.5, [](double t) {
            auto edge = std::clamp(50. * std::min(t, 1.5 - t), .1, 1.);
            return .2 * edge * std::cos(tau * 1000 * t);
        });
        double db = 0.;
        auto levels = finishAudio(audio, 48000, db, -6., {}, nullptr, &track);
        double actual = String(mode) == "RMS" ? levels.rms : String(mode) == "LUFS" ? levels.integrated : levels.peak;
        test(std::abs(actual + 18.) < .08 && levels.peak <= -6. && audio[0].front() == 0. && audio[0].back() == 0.,
             "printed chain restores " + String(mode) + " target before edge fades, measured " + String(actual, 3));
    }
    put(v, "target", -1.);
    auto capped = signal(48000, 1., [](double t) { return .02 * std::sin(tau * 1000 * t); });
    double db = 0.;
    test(std::abs(finishAudio(capped, 48000, db, -6., {}, nullptr, &track).peak + 6.) < .05,
         "true peak ceiling limits post-chain makeup");
    put(chain, "enabled", false);
    auto bypass = signal(48000, 1., [](double t) { return .02 * std::sin(tau * 1000 * t); });
    db = 0.;
    test(finishAudio(bypass, 48000, db, -6., {}, nullptr, &track).peak < -32. && db == 0.,
         "bypassed chain leaves level below ceiling alone");
    auto edgePeak = signal(48000, 1., [](double t) { return .12 * std::sin(tau * 1000 * t); });
    edgePeak[0].front() = .95;
    db = 0.;
    auto edgeLevels = finishAudio(edgePeak, 48000, db, -6.);
    test(db < -4. && edgeLevels.peak < -20., "an edge peak limits gain before the fade removes it");
    std::cout << "M2 DSP passed; resampler sweep rejection " << rejection << " dB\n";
}
void names() {
    Session s;
    Review r;
    StringArray inputs{"01_KickBatter", "11_BassSynth1", "Bass.07_12", "VOX Take06_02", "Drums-Kick In-M82"};
    for (auto name : inputs) {
        auto &t = r.tracks.emplace_back();
        t.name = name + ".wav";
        t.classification = classify(t.name);
    }
    nameOutputs(r, s, object());
    StringArray expected{"Kick_In", "SynthBass_1", "Bass_1", "LeadVox", "Kick_In_M82"};
    for (int i = 0; i < inputs.size(); ++i)
        test(r.tracks[i].output.substring(3) == expected[i], "auto " + inputs[i] + " got " + r.tracks[i].output);
    r.tracks.clear();
    for (auto name : StringArray{"01_Kick In_120", "Bass DI_120", "Vox_120", "KickBatter_120"}) {
        auto &t = r.tracks.emplace_back();
        t.name = name + ".wav";
        t.classification = classify(t.name);
    }
    nameOutputs(r, s, object());
    test(r.tracks[0].output == "01_Kick_In" && r.tracks[3].output.endsWith("Kick_In_Batter"),
         "common tempo and distinguishing word");
    auto state = object(), cfg = object(), hand = object();
    s.source = File::getCurrentWorkingDirectory().getChildFile("MySong");
    put(cfg, "format", "{session}_{n}_{template}_{type}_{version}_{family}_{original}_{name}_{clean}_{auto}");
    put(cfg, "template", "Bass DI\nKick In");
    put(state, "sessionOptions", cfg);
    put(hand, "handName", "Hand/Name");
    put(state, "01_Kick In_120.wav", hand);
    nameOutputs(r, s, state);
    test(r.tracks.front().output.startsWith("MySong_01_Bass DI_Electric bass_DI_Bass_Bass DI_120_"),
         "template slots and markers");
    test(r.tracks[1].output == "Hand_Name" && r.tracks[1].handName == "Hand/Name" && r.tracks[0].handName.isEmpty(),
         "manual names retain their provenance while the output escapes separators");
    test(r.tracks[0].output.contains("Bass_DI") && !r.tracks[0].output.containsChar('{'),
         "auto and clean resolved");
}
void renderJobLimits() {
    for (auto [threads, budget] : {std::pair{2u, 20u}, std::pair{8u, 5u}}) {
        const std::vector<uint64_t> bytes{3, 3, 3, 2, 2, 2};
        std::mutex mutex;
        std::condition_variable changed;
        unsigned active = 0, peak = 0, finished = 0;
        uint64_t inUse = 0, highWater = 0;
        runRenderJobs(bytes, threads, budget, {}, [&](size_t i, const Cancel &) {
            std::unique_lock lock(mutex);
            inUse += bytes[i];
            highWater = std::max(highWater, inUse);
            peak = std::max(peak, ++active);
            changed.notify_all();
            changed.wait_for(lock, std::chrono::seconds(2), [&] { return peak >= 2; });
            lock.unlock();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            lock.lock();
            --active;
            inUse -= bytes[i];
        }, [&](size_t) { ++finished; });
        test(peak == 2 && highWater <= budget && finished == bytes.size(),
             "jobs overlap within the thread and byte limits");
    }
    bool rejected = false;
    try {
        runRenderJobs({6}, 4, 5, {}, [](size_t, const Cancel &) {}, [](size_t) {});
    } catch (const std::runtime_error &) { rejected = true; }
    test(rejected, "an oversized render unit is refused before dispatch");
}
std::map<String, String> renderContents(const File &folder) {
    std::map<String, String> contents;
    for (auto &file : folder.findChildFiles(File::findFiles, true)) {
        auto path = file.getRelativePathFrom(folder);
        if (file.getFileName() == "report.json" || file.getFileName() == "plan.yaml") {
            auto data = juce::JSON::parse(file);
            for (auto &row : *data["outputs"].getArray()) row.getDynamicObject()->removeProperty("mtime");
            contents[path] = juce::JSON::toString(data);
        } else
            contents[path] = juce::SHA256(file).toHexString();
    }
    return contents;
}
} // namespace
int processingTests(const File &root) {
    dsp();
    names();
    renderJobLimits();
    {
        juce::MemoryOutputStream header, metadata;
        uint64_t data = (1ull << 32) + 16, frames = data / 4;
        writeWaveHeader(header, metadata, data, frames);
        juce::MemoryInputStream in(header.getData(), header.getDataSize(), false);
        char id[5]{};
        in.read(id, 4);
        test(String(id) == "RF64" && in.readInt() == -1, "RF64 large size marker");
        in.setPosition(12);
        in.read(id, 4);
        test(String(id) == "ds64" && in.readInt() == 28 && in.readInt64() == data + 48 && in.readInt64() == data &&
                 in.readInt64() == frames,
             "RF64 exact 64-bit container, data and frame sizes");
    }
    auto settings = Settings::load(root.getChildFile("m2-profile"));
    auto lib = root.getChildFile("M2 library");
    auto folder = lib.getChildFile("Fixture");
    fixture::writeSession(folder);
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> f = folder.getChildFile("Ref Mix.wav").createOutputStream();
        auto w = wav.createWriterFor(
            f, juce::AudioFormatWriterOptions{}.withSampleRate(44100).withNumChannels(1).withBitsPerSample(16));
        juce::AudioBuffer<float> reference(1, 22050);
        for (int i = 0; i < reference.getNumSamples(); ++i)
            reference.setSample(0, i, .12f * (float)std::sin(tau * 701 * i / 44100.));
        test(w && w->writeFromAudioSampleBuffer(reference, 0, reference.getNumSamples()),
             "short reference fixture");
    }
    auto sessions = scanLibrary(lib, settings);
    test(sessions.size() == 1, "fixture discovery");
    AnalysisJob job(sessions[0], settings, object());
    while (!job.progress().done)
        juce::Thread::sleep(10);
    auto preset = presetData("Gentle");
    test(storePreset(settings, "Studio", preset) && loadPreset(settings, "Studio")["base"].toString() == "Gentle",
         "preset YAML");
    auto cfg = object();
    put(cfg, "format", "{original}");
    put(cfg, "preset", preset);
    test(saveWorkflow(settings, object(), cfg), "save profile defaults");
    auto other = readState(settings, Session{lib.getChildFile("Another song")});
    test(other["sessionOptions"]["format"].toString() == "{original}" &&
             other["sessionOptions"]["preset"]["base"].toString() == "Gentle",
         "cross-session format and preset");
    RenderOptions opts;
    opts.destination = root.getChildFile("Exports");
    opts.bits = 16;
    auto &s = job.session;
    auto &r = job.result;
    std::vector<double> progress;
    auto first = renderSession(s, r, settings, opts, [&](double p) { progress.push_back(p); });
    test(first.written >= 14, "fixture render");
    test(progress.size() > 2 && std::is_sorted(progress.begin(), progress.end()) && progress.back() == 1.,
         "parallel render publishes monotonic progress through completion");
    {
        auto expected = renderContents(first.folder);
        auto serial = opts;
        serial.forceSerial = true;
        serial.onlyChanged = false;
        auto rerun = renderSession(s, r, settings, serial);
        test(rerun.written == first.written && renderContents(rerun.folder) == expected,
             "serial and parallel WAVs, projects, assets and reports match apart from file timestamps");
        auto cancelOpts = opts;
        cancelOpts.destination = root.getChildFile("Cancelled export");
        bool stop = false, cancelled = false;
        try {
            renderSession(s, r, settings, cancelOpts, [&](double p) { if (p > 0 && p <= .95) stop = true; },
                          [&] { return stop; });
        } catch (const std::runtime_error &e) { cancelled = String(e.what()) == "Cancelled"; }
        test(cancelled && cancelOpts.destination.findChildFiles(File::findFiles, true).isEmpty(),
             "cancelling after a parallel unit finishes discards every staged WAV and manifest");
    }
    auto report = juce::JSON::parse(first.folder.getChildFile("Report/report.json"));
    {
        auto counts = stripClipCounts(s, r, settings, opts.rate, {});
        int strips = 0;
        for (const auto &row : *report["outputs"].getArray())
            if ((bool)row["stripped"]) {
                test(counts.at(row["original"].toString()) == row["clips"].size(), "table Strip count matches the rendered clip list");
                ++strips;
            }
        test(strips > 0, "fixture exercised a rendered Strip count");
    }
    {
        auto options = object(), render = object();
        auto elsewhere = root.getChildFile("Other renders").getFullPathName();
        put(render, "destination", elsewhere);
        put(options, "render", render);
        test(saveWorkflow(settings, {}, options), "switch global destination");
        auto reopened = readState(settings, s);
        test(reopened["sessionOptions"]["render"]["destination"].toString() == elsewhere &&
                 renderedFolder(s, reopened) == first.folder,
             "reopening recalls this session's successful render and offers the latest global destination");
    }
    auto row = report["outputs"][0];
    auto file = first.folder.getChildFile(row["path"].toString());
    auto original = juce::SHA256(file);
    juce::FileInputStream in(file);
    in.setPosition(12);
    StringArray chunks;
    while (in.getPosition() + 8 <= file.getSize()) {
        char id[5]{};
        in.read(id, 4);
        auto n = (uint32_t)in.readInt();
        auto at = in.getPosition();
        chunks.add(id);
        if (String(id) == "bext") {
            in.setPosition(at + 338);
            test(in.readInt64() == 0 && in.readShort() == 2, "BWF zero time reference and version");
            in.setPosition(at + 412);
            test(std::abs(in.readShort() * .01 - (double)row["LUFS"]) <= .0051, "BWF loudness readback");
        }
        if (String(id) == "iXML") {
            auto xml = juce::parseXML(in.readString());
            test(xml && xml->getChildElementAllSubText("PROJECT", {}) == "Fixture", "iXML project");
        }
        in.setPosition(at + n + (n % 2));
    }
    for (auto id : {"bext", "iXML", "LIST", "data"})
        test(chunks.contains(id), String("WAV chunk ") + id);
    auto project = first.folder.getChildFile("Fixture.rpp");
    auto text = project.loadFileAsString();
    test(text.contains("ISBUS 1 1") && text.contains("<ITEM") && text.contains("FILE \"Audio/") &&
             !text.contains(root.getFullPathName()),
         "Reaper folder, items and relative media");
    test(text.contains("FILE \"Reference/") && text.contains("MUTESOLO 1 0"), "muted reference");
    for (auto &out : *report["outputs"].getArray()) {
        double sr = 0;
        auto a = readAudio(first.folder.getChildFile(out["path"].toString()), sr);
        test(sr == 48000 && a[0].size() == 384000, "common session duration and rate");
    }
    auto again = renderSession(s, r, settings, opts);
    test(again.written == 0 && again.skipped == first.written, "unchanged media skipped");
    {
        auto noHtml = opts;
        noHtml.htmlReport = false;
        auto noReport = renderSession(s, r, settings, noHtml);
        auto meta = juce::JSON::parse(noReport.folder.getChildFile("Report/report.json"));
        auto mix = juce::JSON::parse(noReport.folder.getChildFile("Report/mix.json"));
        String error;
        test(noReport.written == 0 && !noReport.folder.getChildFile("Report/report.html").exists() &&
             meta["outputs"].size() > 0 && mix["channels"].isObject() && sendCuHun(noReport.folder, mix, error) &&
             !noReport.folder.getChildFile("Report/report.html").exists(),
             "HTML opt-out retires prior HTML and survives Rough mix Send");
    }
    test(project.appendText("\n// User edit\n"), "simulate user-saved project");
    opts.onlyChanged = false;
    renderSession(s, r, settings, opts);
    test(original == juce::SHA256(file), "deterministic dithered render");
    test(project.loadFileAsString().contains("User edit") &&
             first.folder.getChildFile("Fixture (new render).rpp").existsAsFile(),
         "preserve saved project");
    {
        auto grouped = r;
        grouped.tracks.erase(
            std::remove_if(grouped.tracks.begin(), grouped.tracks.end(),
                           [](auto &t) { return t.name != "Bass DI.wav" && t.name != "Bass Amp.wav"; }),
            grouped.tracks.end());
        auto state = object(), options = object(), preset = presetData("Standard"), override = object(),
             quChuJingYin = quChuJingYinSettings("Instruments");
        put(preset, "sameGain", true);
        put(options, "preset", preset);
        put(state, "sessionOptions", options);
        put(quChuJingYin, "enabled", true);
        put(quChuJingYin, "open", -13.);
        put(quChuJingYin, "minClosed", 20.);
        put(override, "quChuJingYin", quChuJingYin);
        for (auto &t : grouped.tracks)
            put(state, t.name, override);
        applyPlans(grouped, s, state);
        test(grouped.tracks.size() == 2 && grouped.tracks[0].sourceGroup == grouped.tracks[1].sourceGroup &&
                 value(grouped.tracks[0].plan["hpf"])["hz"] == value(grouped.tracks[1].plan["hpf"])["hz"],
             "paired bass microphones share source and high pass");
        auto groupOpts = opts;
        groupOpts.destination = root.getChildFile("Linked export");
        groupOpts.quChuJingYinMode = "Clips + audio";
        auto exp = renderSession(s, grouped, settings, groupOpts);
        auto outputs = juce::JSON::parse(exp.folder.getChildFile("Report/report.json"))["outputs"];
        test(outputs.size() == 2 && (double)outputs[0]["gain"] == (double)outputs[1]["gain"],
             "linked microphone gain");
        test(outputs[0]["clips"].size() > 0 &&
                 juce::JSON::toString(outputs[0]["clips"]) == juce::JSON::toString(outputs[1]["clips"]),
             "shared microphone clip boundaries");
        test(exp.folder.getChildFile("Fixture.rpp").loadFileAsString().contains("FADEIN 1 0.000000000"),
             "baked clips avoid duplicate fades");
    }
    opts.onlyChanged = true;
    auto state = object(), entry = object(), gain = object();
    put(gain, "target", -28.);
    put(entry, "gain", gain);
    put(state, "Kick In.wav", entry);
    auto edited = r;
    applyPlans(edited, s, state);
    auto partial = renderSession(s, edited, settings, opts);
    test(partial.written == 1 && partial.skipped + 1 == first.written, "only changed mic group is rendered");
    for (auto &t : edited.tracks)
        if (t.name == "Kick In.wav") {
            auto a = preview(s, edited, t, settings, 1.);
            double sr = 0;
            auto wav = readAudio(first.folder.getChildFile("Audio/" + t.output + ".wav"), sr);
            double err = 0;
            size_t start = (size_t)std::llround(a.start * sr);
            for (size_t i = 0; i < a.after.front().size(); ++i)
                err = std::max(err, std::abs(a.after[0][i] - wav[0][start + i]));
            test(a.after[0].size() == 48000 && err < .00006 && a.yinLiangPiPeiGain > 0,
                 "AFTER excerpt matches the dithered render");
        }
    auto &last = edited.tracks.back();
    String retired;
    for(const auto& row:*report["outputs"].getArray())if(row["original"].toString()==last.name)
        retired=first.folder.getChildFile(row["path"].toString()).getFileName();
    test(retired.isNotEmpty(),"locate obsolete rendered media");
    last.enabled = false;
    applyPlans(edited, s, state);
    renderSession(s, edited, settings, opts);
    test(first.folder.getChildFile("Audio/Old/" + retired).existsAsFile(), "obsolete wave archived");
    auto only = edited;
    only.tracks.erase(
        std::remove_if(only.tracks.begin(), only.tracks.end(), [](auto &t) { return t.name != "Room.wav"; }),
        only.tracks.end());
    opts.destination = root.getChildFile("Other export");
    opts.rate = 44100;
    for (int bits : {32, 24}) {
        opts.bits = bits;
        auto result = renderSession(s, only, settings, opts);
        auto wav = result.folder.getChildFile("Audio/" + only.tracks.front().output + ".wav");
        juce::WavAudioFormat format;
        std::unique_ptr<juce::AudioFormatReader> reader(
            format.createReaderFor(wav.createInputStream().release(), true));
        test(reader && reader->sampleRate == 44100 && reader->bitsPerSample == bits &&
                 reader->usesFloatingPointData == (bits == 32),
             "output sample format and rate");
    }
    auto converted = preview(s, only, only.tracks.front(), settings, .5, 44100);
    test(converted.rate == 44100 && converted.after[0].size() == 22050, "AFTER respects the chosen render rate");
    std::cout << "M2 names, metadata, preview, deterministic render, RPP and incremental render passed ("
              << first.written << " outputs, " << count << " M2 checks)\n";
    return count;
}
