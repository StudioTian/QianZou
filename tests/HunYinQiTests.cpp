#include "core/HunYinQi.h"
#include "gui/ReviewModel.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <future>
#include <map>
#include <numbers>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace qianzou;
namespace {
Track channel(String name, String type) {
    Track t;
    t.name = name;
    t.classification.type = findType(type);
    t.hunYinQi = true;
    t.output = name;
    t.data = object();
    put(t.data, "rate", 48000);
    put(t.data, "samples", 48000 * 200);
    return t;
}
double errorBetween(const std::vector<double> &a, const std::vector<double> &b, size_t offset = 0) {
    if (b.size() < offset + a.size())
        return 1e9;
    double err = 0;
    for (size_t i = 0; i < a.size(); ++i)
        err = std::max(err, std::abs(a[i] - b[i + offset]));
    return err;
}
} // namespace

int hunYinQiTests(const File &root) {
    HunYinQiSection opening;
    opening.rate = 1000; opening.stretch.length = 4;
    opening.ready = 4000; opening.preparingAfter = true;
    if (opening.canStart(false) || !opening.canStart(true)) throw std::runtime_error("First opening must wait for AFTER");
    opening.preparingAfter = false; opening.ready = 500;
    if (opening.canStart(false)) throw std::runtime_error("First opening must wait for the entire stretch");
    opening.ready = 4000;
    if (!opening.canStart(false)) throw std::runtime_error("Complete stretch can initialize the starting faders");
    int count = 0;
    auto test = [&](bool ok, const char *why) {
        if (!ok)
            throw std::runtime_error(std::string("Mixer: ") + why);
        ++count;
    };
    {
        auto block = [](int start, int frames) {
            auto b = std::make_shared<HunYinQiBlock>();
            b->frames = frames;
            b->rate = 48000;
            b->start = 3. + start / b->rate;
            auto lane = [&](int id) {
                std::vector<double> samples(frames);
                for (int i = 0; i < frames; ++i)
                    samples[i] = id + (start + i) / 4096.;
                return samples;
            };
            b->stems.push_back({"mono", {lane(1)}, {lane(2), lane(3)}, {}});
            b->stems.push_back({"stereo", {lane(4), lane(5)}, {lane(6)}, {}});
            b->reference = {lane(7), lane(8)};
            return b;
        };
        std::promise<void> resume;
        auto producer = std::this_thread::get_id();
        auto pages = MixerPages::stream(
            64, 527, [block, producer, gate = resume.get_future().share()](size_t pos, size_t n) {
                if (std::this_thread::get_id() != producer) gate.wait();
                return block(int(pos), int(n));
            });
        bool primed = true;
        for (size_t i = 0; i < 4; ++i) {
            int slot = -1;
            if (!pages->acquire(i, slot, false)) primed = false;
            pages->release(slot);
        }
        resume.set_value();
        test(primed, "playback published before its initial read-ahead window was available");
        struct Seek {
            std::promise<void> started, resume;
            std::promise<size_t> next;
            std::atomic<bool> record{false};
        };
        auto seek = std::make_shared<Seek>();
        auto started = seek->started.get_future();
        auto next = seek->next.get_future();
        auto refreshing = MixerPages::stream(
            64, 1024, [block, seek, gate = seek->resume.get_future().share()](size_t pos, size_t n) {
                if (pos == 640) {
                    seek->started.set_value();
                    gate.wait();
                } else if (seek->record.exchange(false)) {
                    seek->next.set_value(pos);
                }
                return block(int(pos), int(n));
            });
        int seekSlot = -1;
        refreshing->acquire(10, seekSlot);
        refreshing->release(seekSlot);
        auto loading = started.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
        refreshing->acquire(1, seekSlot);
        refreshing->release(seekSlot);
        refreshing->refresh();
        seek->record = true;
        seek->resume.set_value();
        test(loading && next.wait_for(std::chrono::seconds(5)) == std::future_status::ready && next.get() == 256,
             "refresh reread playable audio before loading the next missing page");
        auto pin = [&](int i, int &slot) {
            auto until = juce::Time::getMillisecondCounterHiRes() + 3000.;
            const HunYinQiBlock *b = nullptr;
            while (!(b = pages->acquire(i, slot)) && juce::Time::getMillisecondCounterHiRes() < until)
                juce::Thread::sleep(1);
            test(b != nullptr, "seek with a reader holding an older page");
            return b;
        };
        int held = -1;
        auto *first = pin(1, held);
        for (int i : {6, 7, 8, 5, 0, 2, 4, 3, 1}) {
            int slot = -1;
            auto *b = pin(i, slot);
            auto expected = block(i * 64, i == 8 ? 15 : 64);
            test(b->start == expected->start && b->reference == expected->reference, "packed reference and time");
            for (size_t j = 0; j < expected->stems.size(); ++j) {
                auto &stem = b->stems.at(j);
                auto &e = expected->stems[j];
                test(stem.id == e.id && stem.before == e.before && stem.after == e.after, "packed stem lanes");
            }
            pages->release(slot);
        }
        test(first->reference == block(64, 64)->reference, "pinned mixer page survives seeks");
        pages->release(held);
        auto single = []<class Pages>(auto reader, auto track, auto ref) {
            if constexpr (requires { typename Pages::Offline; })
                return Pages::stream(64, 16000, reader, typename Pages::Offline{track, ref});
            else
                return Pages::stream(64, 16000, reader);
        };
        auto reads = std::make_shared<std::atomic<int>>(0);
        int offline = 0;
        HunYinQiSection section;
        section.rate = section.ready = 16000;
        section.pages = single.template operator()<MixerPages>(
            [block, reads](size_t start, size_t n) {
                ++*reads;
                return block(start, n);
            },
            [&, block](size_t i, size_t start, size_t n, bool after) {
                test(i == 0 && after, "offline mix opened a muted stem or the wrong bank");
                ++offline;
                return block(start, n)->stems[i].after;
            },
            [block](size_t start, size_t n) { return block(start, n)->reference; });
        section.blocks = {section.pages->firstBlock()};
        Review review;
        review.tracks = {channel("mono", "Electric guitar"), channel("stereo", "Electric guitar")};
        HunYinQiDesk desk(review, {});
        desk.channels[1].mute = true;
        auto result = referenceMatch(section, desk, -3);
        test(std::isfinite(result) && offline == 1 && *reads <= 4,
             "offline reference match reread every track and bank for each playback page");
    }
    test(ui::unitLabel(-40.1748, " dB") == "-40.2 dB" && ui::unitLabel(111.3, " Hz") == "111 Hz" &&
             ui::unitLabel(39.7, " ms") == "40 ms",
         "table and card units");
    test(faderGain(faderDb(0)) == 0 && faderDb(1) == 12 && faderPosition(46) == 1 && faderPosition(-96) == 0,
         "fader ends");
    bool increasing = true, inverse = true;
    for (double db = faderFloor + 1; db <= faderTop; db += .25) {
        double pos = faderPosition(db);
        increasing &= pos > faderPosition(db - .25);
        inverse &= std::abs(faderDb(pos) - db) < 1e-9;
    }
    test(increasing && inverse, "monotonic fader taper and inverse");
    for (double law : {0., -3., -4.5, -6.}) {
        auto [l, r] = panGains(0, law);
        test(std::abs(l - r) < 1e-9 && std::abs(powerDb(l * l) - law) < .011, "centre attenuation");
        test(panGains(-1, law) == std::pair{1., 0.} && panGains(1, law) == std::pair{0., 1.}, "hard pans");
    }
    Review r;
    auto linkedVisits = [&](int n) {
        HunYinQiDesk desk({}, {});
        desk.channels.resize(n);
        for (int i = 0; i < n; ++i) {
            desk.channels[i].id = String(i);
            desk.channels[i].link = i + 1 < n ? String(i + 1) : String{};
            desk.picked.insert(i);
        }
        size_t visits = 0;
        auto changed = desk.moveFader(0, 1., false, &visits);
        test(changed.size() == size_t(n) && visits > 0, "linked edit must reach every selected fader");
        return visits;
    };
    auto small = linkedVisits(32);
    test(linkedVisits(128) <= 4 * small + 3, "linked fader visits grew faster than the channel count");
    auto sample = panSample({{1., 1.}, {.5}}, 1, 1., 1.);
    test(sample.l == 0. && sample.r == 0., "short right lane must silence both outputs");
    test(!HunYinQiDesk(r, {}).audible(0), "an empty desk has no audible channel at index zero");
    r.tracks = {channel("OH.wav", "Overheads"),
                channel("Kick In.wav", "Kick"),
                channel("Bass.wav", "Electric bass"),
                channel("Lead.wav", "Lead vocal"),
                channel("BV.wav", "Backing vocals"),
                channel("Guitar.wav", "Electric guitar"),
                channel("Guitar Dbl.wav", "Electric guitar")};
    HunYinQiDesk d(r, {});
    test(d.channels.size() == 7 && d.channels[5].link == d.channels[6].id && d.channels[5].pan < 0 &&
             d.channels[6].pan > 0,
         "guitar double link/spread");
    auto vr = r;
    vr.tracks = {channel("Vox.wav", "Lead vocal"), channel("Vox Dbl.wav", "Backing vocals")};
    HunYinQiDesk vox(vr, {});
    test(vox.channels[0].link == vox.channels[1].id && vox.channels[0].pan == 0 && vox.channels[1].pan == 0,
         "vocal doubles centred");
    std::map<String, double> levels;
    for (auto &c : d.channels)
        levels[c.id] = -20;
    d.startFaders(levels);
    test(d.channels[5].db == -35 && d.channels[6].db == -35 && d.channels[3].db == -3, "initial levels");
    test(d.channels[1].db > d.channels[0].db && d.channels[2].db > d.channels[4].db,
         "relative kit and backing levels");
    d.moveFader(1, 2, true);
    double touched = d.channels[1].db;
    auto base = d.save();
    r.tracks.push_back(channel("Late snare.wav", "Snare"));
    r.tracks[0].classification.type = findType("Electric guitar");
    r.tracks[1].classification.type = findType("Snare");
    HunYinQiDesk changed(r, base);
    changed.startFaders(levels);
    test(changed.channels.back().db == -35 && changed.channels[0].db == -35,
         "late entry and individual type reset");
    test(changed.channels[1].db == touched && changed.channels[2].db == d.channels[2].db,
         "preserve hand movement and unchanged channels");
    d.channels[0].db = 11;
    d.channels[1].db = -79;
    d.link(0);
    d.moveFader(0, 5);
    test(d.channels[0].db == 16 && faderPosition(d.channels[0].db) == 1 && d.channels[1].db == -74,
         "linked upper virtual position");
    d.moveFader(1, -8);
    test(d.channels[0].db == 8 && d.channels[1].db == -82 && faderGain(-82) == 0, "linked lower virtual position");
    d.moveFader(0, 2, true);
    test(d.channels[0].db == 10 && d.channels[1].db == -82, "Alt-alone");
    d.link(2, true);
    test(d.channels[0].link == d.channels[1].id && d.channels[1].link == d.channels[2].id &&
             d.channels[2].link == d.channels[3].id,
         "Shift link range");
    d.select(4);
    d.select(6, true);
    double a = d.channels[4].db, b = d.channels[6].db;
    d.moveFader(4, 2);
    test(d.channels[4].db == a + 2 && d.channels[6].db == b + 2, "multiselected faders");
    d.select(4);
    d.listen(4, true);
    test(d.audible(4) && !d.audible(0), "solo isolation");
    d.select(0);
    test(d.channels[0].solo && !d.channels[4].solo, "single solo follows selection");
    d.listen(0, false);
    test(d.channels[0].mute && !d.channels[0].solo && d.audible(1), "mute clears solo");
    d.select(1);
    d.select(3, false, true);
    d.listen(1, true);
    test(d.audible(1) && d.audible(2) && d.audible(3) && !d.audible(4), "multi-solo");
    auto idx = d.addPart(50, "Bridge");
    d.addPart(10, "Verse");
    test(idx == 1 && d.parts[1].name == "Verse" && d.parts[2].name == "Bridge", "marker insert/renumber");
    test(d.stretchAt(12).start == 10 && d.stretchAt(12).length == 40, "jump between part markers");
    d.movePart(1, 100);
    test(d.parts[1].at < 50 && d.parts[1].at > 49.99, "marker upper neighbour");
    d.movePart(1, -3);
    test(d.parts[1].at > 0 && d.parts[1].at < .0001, "marker lower neighbour");
    d.parts.erase(d.parts.begin() + 1);
    test(d.parts[1].name == "Bridge", "marker deletion renumbers");
    std::vector<double> envelope(200, 0);
    std::fill(envelope.begin() + 71, envelope.begin() + 101, 1);
    auto proposed = proposeStretch(envelope, 200);
    test(proposed.start == 71 && proposed.length == 30, "loudest stretch");
    auto bars = proposeStretch(envelope, 200, 120);
    test(bars.length == 16 && std::fmod(bars.start, 2) == 0, "8 bar proposal");
    test(clampStretch({300, -1}, 200).start == 196 && clampStretch({1, 121}, 200).length == 120 &&
             clampStretch({1, 9}, 3).length == 3,
         "stretch limits");
    auto file = root.getChildFile("Mixer session.json");
    auto state = object();
    put(state, "hunYinQi", d.save());
    test(saveJson(file, state), "save mix state");
    HunYinQiDesk saved(r, juce::JSON::parse(file)["hunYinQi"]);
    test(saved.parts[1].name == "Bridge" && saved.channels[0].db == d.channels[0].db &&
             saved.channels[0].link == d.channels[0].link && !saved.channels[0].mute && !saved.channels[1].solo,
         "state round-trip and transient listen switches");
    auto broken = object();
    put(broken, "channels", juce::Array<var>{1});
    HunYinQiDesk recovered(r, broken);
    test(recovered.save()["channels"].getDynamicObject() != nullptr, "recover invalid stored channel map");
    auto untouched = file.loadFileAsString();
    {
        HunYinQiDesk draft(r, juce::JSON::parse(file)["hunYinQi"]);
        draft.moveFader(2, 9, true);
        draft.addPart(25);
    }
    test(untouched == file.loadFileAsString(), "discard leaves disk intact");
    HunYinQiMeter meter(48000);
    for (int i = 0; i < 4 * 48000; ++i) {
        double sample =
            std::sqrt(2.) * std::pow(10., -18. / 20) * std::sin(2 * std::numbers::pi * 1000 * i / 48000);
        meter.push(sample, sample);
    }
    auto reading = meter.reading();
    test(std::abs(reading.integrated + 15) < .15 && std::abs(reading.shortTerm + 15) < .15 &&
             std::abs(reading.rms + 18) < .03,
         "stereo RMS and gated BS.1770 LUFS");
    for (int ms : {300, 600}) {
        meter.reset(48000);
        meter.setBallistics(ms);
        for (int i = 0; i < 4 * 48000; ++i) {
            const double sine = std::sqrt(2.) * std::sin(2 * std::numbers::pi * 1000 * i / 48000);
            const double input = sine * .1; // Selected track at -20 dBFS RMS before its fader.
            const double output = sine * std::pow(10., -26. / 20);
            meter.push(output, output, input * input);
        }
        auto settled = meter.reading();
        test(std::abs(settled.rms + 26.) < .05 && std::abs(settled.masterVu(-18) + 8.) < .5 &&
                 std::abs(settled.masterVu(-14) + 12.) < .5, "settled master VU at both calibrations");
        test(std::abs(settled.channelVu(-23)) < .05 && std::abs(settled.channelVu(-18) + 5.) < .05,
             "pre-fader channel VU zero is track Out level plus 3 dB");
        for (int i = 0; i < 4800; ++i)
            meter.push(0, 0);
        const double afterGap = settled.rms - 10. * std::log10(std::numbers::e) * 100. / ms;
        auto tail = meter.reading();
        test(std::abs(tail.rms - afterGap) < .01 && std::abs(tail.masterVu(-18) - (afterGap + 18.)) < .01,
             "RMS and needle follow the same ballistic decay through a gap");
    }
    meter.reset(48000);
    for (int i = 0; i < 48000; ++i) {
        double x = 1.19 * std::sin(std::numbers::pi * .5 * i + std::numbers::pi / 4);
        meter.push(x, x);
    }
    test(meter.reading().truePeak > 0 && meter.reading().peak < 0 && meter.reading().maximum > 0,
         "inter-sample OVER latch");
    meter.reset(48000);
    test(meter.reading().maximum == silenceDb, "reset OVER");
    Audio trimmed(2, std::vector<double>(10000));
    std::fill(trimmed[1].begin() + 500, trimmed[1].begin() + 5800, .2);
    trimMix(trimmed, 48000);
    test(trimmed[0].size() == 5300 && trimmed[1][0] == 0 && trimmed[1].back() == 0 && trimmed[1][300] == .2,
         "whole-song trim and edge fades");
    test(exportGain(3, OverDecision::cancel) < 0 && exportGain(3, OverDecision::asIs) == 1 &&
             std::abs(exportGain(3, OverDecision::lower) * std::pow(10., 3. / 20) - 1) < 1e-12,
         "over-level decisions");

    auto prefs = Settings::load(root.getChildFile("m2-profile"));
    auto sessions = scanLibrary(root.getChildFile("M2 library"), prefs);
    test(sessions.size() == 1, "M2 fixture discovery");
    AnalysisJob job(sessions[0], prefs, object());
    while (!job.progress().done)
        juce::Thread::sleep(10);
    auto review = job.result;
    auto &session = job.session;
    review.tracks.erase(std::remove_if(review.tracks.begin(), review.tracks.end(),
                                       [](auto &t) { return t.name != "Room.wav" && t.name != "Ldvox.wav"; }),
                        review.tracks.end());
    test(review.tracks.size() == 2, "two fixture stems");
    for (auto &t : review.tracks) {
        t.enabled = true;
        t.hunYinQi = true;
    }
    applyPlans(review, session, object());
    HunYinQiDesk desk(review, {});
    int rate = mixSampleRate(review);
    desk.startFaders({});
    desk.channels[0].db = -3;
    desk.channels[0].pan = -1;
    desk.channels[1].db = -6;
    desk.channels[1].pan = 1;
    desk.addPart(1, "Verse");
    desk.master = -1;
    review.mix = desk.save();
    RenderOptions opts;
    opts.destination = root.getChildFile("Mixer render");
    opts.rate = rate;
    opts.quChuJingYinMode = "Audio";
    opts.levelEnvelope=false; // This test compares the rendered WAV directly with Mixer AFTER.
    auto render = renderSession(session, review, prefs, opts);
    auto projects = render.folder.findChildFiles(File::findFiles, false, "*.rpp");
    auto project = projects.isEmpty() ? String{} : projects[0].loadFileAsString();
    test(project.contains("MARKER 2 1.000000000") && project.contains("Verse") &&
             project.contains("VOLPAN 0.707945784 -1.000000") && project.contains("MASTER_VOLUME 0.891250938"),
         "Reaper markers, master, per-channel fader and pan");
    desk.select(1);
    desk.listen(1, true);
    size_t firstReady = 0;
    String firstId;
    int publications = 0;
    auto sec = prepareSection(session, review, desk, prefs, rate, {.25, 4}, [&](auto part) {
        if (!publications++) {
            firstReady = part->ready;
            firstId = part->blocks[0]->stems[0].id;
        }
    });
    test(firstReady == 2 * rate && sec->ready == 4 * rate && publications == 2 && firstId == desk.channels[1].id,
         "progressive solo-first section");
    desk.listen(1, true);
    Audio expected(2, std::vector<double>(sec->ready));
    for (int c = 0; c < 2; ++c) {
        double sr = 0;
        auto f = render.folder.getChildFile("Audio/" + review.tracks[c].output + ".wav");
        auto actual = readAudio(f, sr);
        test(sr == rate && !actual.empty(), "rendered track decode");
        size_t pos = 0;
        double err = 0;
        for (auto &block : sec->blocks) {
            auto it = std::find_if(block->stems.begin(), block->stems.end(),
                                   [&](auto &stem) { return stem.id == desk.channels[c].id; });
            test(it != block->stems.end(), "prepared stem identity");
            size_t from = (size_t)(rate * .25) + pos;
            err = std::max(err, errorBetween(it->after[0], actual[0], from));
            for (size_t n = 0; n < block->frames; ++n)
                expected[c][pos + n] = actual[c == 0 ? 0 : actual.size() - 1][from + n] *
                                       std::pow(10., (desk.channels[c].db + desk.master) / 20);
            pos += block->frames;
        }
        test(err < 1e-6, "Mixer AFTER equals M2 render");
    }
    auto mix = mixSection(*sec, desk, -3);
    test(errorBetween(mix[0], expected[0]) < 1e-6 && errorBetween(mix[1], expected[1]) < 1e-6,
         "independent two-stem offline sum");
    auto dest = render.folder.getChildFile("Exports");
    File wav;
    for (auto format : StringArray{"WAV", "AIFF", "FLAC", "OGG"}) {
        auto written = exportMix(mix, rate, dest, "Section", format, 32, rate, prefs, 1);
        double sr = 0;
        auto decoded = readAudio(written, sr);
        test(written.existsAsFile() && decoded.size() == 2 && sr == rate && decoded[0].size() == sec->ready,
             "encoded section decode");
        if (format == "WAV") {
            wav = written;
            test(errorBetween(decoded[0], expected[0]) < 1e-6 && errorBetween(decoded[1], expected[1]) < 1e-6,
                 "exported float WAV equals offline sum");
        }
    }
    Audio tone(2, std::vector<double>(4800));
    for (int n = 0; n < 4800; ++n)
        tone[0][n] = tone[1][n] = .125 * std::sin(n * .1);
    Session phaseSession;
    phaseSession.trackRoot = dest;
    Review phase;
    for (int phaseSign : {1, -1}) {
        for (auto &ch : tone)
            for (auto &x : ch)
                x *= phaseSign;
        auto file = exportMix(tone, 48000, dest, "Phase " + String(phaseSign), "WAV", 32, 48000, prefs, 1);
        phase.tracks.push_back(channel(file.getFileName(), "Room"));
    }
    auto envelopeSum = songOverview(phaseSession, phase);
    test(*std::max_element(envelopeSum.begin(), envelopeSum.end()) < 1.e-16,
         "phase cancellation in signed song overview");
    phase.tracks.pop_back();
    envelopeSum = songOverview(phaseSession, phase);
    test(*std::max_element(envelopeSum.begin(), envelopeSum.end()) > .015, "audible single-channel overview");
    auto actualState = readState(prefs, session);
    put(actualState, "hunYinQi", desk.save());
    test(saveJson(stateFile(prefs, session), actualState) &&
             juce::JSON::toString(readState(prefs, session)["hunYinQi"]["markers"]) == juce::JSON::toString(desk.save()["markers"]),
         "session state path round trip");
    test(referenceFile(session, review, desk).getFileName() == "Ref Mix.wav", "prefer session reference");
    desk.reference = "-";
    test(referenceFile(session, review, desk) == File{}, "remember removed reference");
    test(exportDescription("AIFF", 32, 48000, 320).contains("24 bit") &&
             exportDescription("WAV", 32, 44100, 320).contains("44.1 kHz"),
         "effective encoder settings in menu");
    auto hash = juce::SHA256(wav);
    auto second = exportMix(mix, rate, dest, "Section", "WAV", 32, rate, prefs, 1);
    test(second.getFileName() == "Section (2).wav" && juce::SHA256(wav) == hash, "export never overwrites a take");
    prefs.vuMs = 600;
    prefs.vuZero = -14;
    prefs.panLaw = -4.5;
    prefs.mixRate = 96000;
    prefs.mixBits = 24;
    prefs.mp3Kbps = 192;
    test(prefs.save(), "mix preferences write");
    auto loaded = Settings::load(prefs.home);
    test(loaded.vuMs == 600 && loaded.vuZero == -14 && loaded.panLaw == -4.5 && loaded.mixRate == 96000 &&
             loaded.mixBits == 24 && loaded.mp3Kbps == 192,
         "mix preferences round-trip");
    std::cout << "Mixer desk, metering, AFTER parity, encoders and Reaper: " << count << " checks passed\n";
    return count;
}
