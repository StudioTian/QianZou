#include "core/XiaoGuoQiChuanJie.h"
#include "core/HunYinQi.h"
#include "CompoundReader.h"
#include "../tools/SnapshotSession.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <map>
#include <numbers>
using namespace qianzou;
int xiaoGuoQiChuanJieTests(const File &root) {
    auto settings = Settings::load(root.getChildFile("fx-settings"));
    int checks = 0;
    auto expect = [&](bool ok, String why) {
        if (!ok)
            throw std::runtime_error(("FX: " + why).toStdString());
        ++checks;
    };
    {
        auto bundle = root.getChildFile("Fingerprint.vst3");
#if JUCE_MAC
        auto module = bundle.getChildFile("Contents/MacOS/Fingerprint");
#elif JUCE_LINUX
        auto module = bundle.getChildFile("Contents/native-linux/Fingerprint.so");
#else
        auto module = bundle.getChildFile("Contents/native-win/Fingerprint.vst3");
#endif
        juce::XmlElement xml("PLUGIN");
        xml.setAttribute("file", bundle.getFullPathName());
        auto entry = object(), chain = object();
        put(entry, "description", xml.toString());
        put(chain, "plugins", juce::Array<var>{entry});
        expect(module.getParentDirectory().createDirectory().wasOk() && module.replaceWithText("module"),
               "create bundle fingerprint fixture");
        auto signature = xiaoGuoQiChuanJieSignature(chain);
        expect(module.appendData("v2", 2) && xiaoGuoQiChuanJieSignature(chain) != signature,
               "an in-place update of the module invalidates the render cache");
    }
    auto earlyExit = scanVst(fixture::vst3Bundle("QianZouProbe"), settings, true, "qianzou_exit_before_ready");
    expect(earlyExit["error"].toString().startsWith("qianzou_exit_before_ready failed during startup:") &&
               !bool(earlyExit["blacklisted"]) && !earlyExit["entries"].size(),
           "helper exit before ready must report startup failure without blacklisting the plug-in: " +
               juce::JSON::toString(earlyExit, true));
    auto scan = [&](String n) { return scanVst(fixture::vst3Bundle(n), settings); };
    auto probe = scan("QianZouProbe");
    expect(probe["entries"].size() == 1, "isolated probe scan: " + probe["error"].toString());
    auto catalogue = pluginCatalogue(settings);
    probe.getDynamicObject()->removeProperty("entries");
    put(probe, "error", "Plugin helper failed during startup");
    put(catalogue, probe["path"].toString(), probe);
    expect(saveJson(settings.home.getChildFile("plugins.json"), catalogue), "seed transient probe scan error");
    probe = scan("QianZouProbe");
    expect(probe["entries"].size() == 1, "rescan probe after a transient scan error");
    auto silent = scan("QianZouSilent");
    expect(silent["entries"].size() == 1, "isolated silent scan: " + silent["error"].toString());
    auto fault = scan("QianZouScanFault");
    expect((bool)fault["blacklisted"], "scanner crash blacklist " + juce::JSON::toString(fault, true));
    expect(juce::JSON::toString(fault) == juce::JSON::toString(scan("QianZouScanFault")), "blacklist reuse");
    auto chain = xiaoGuoQiChuanJieDefaults();
    put(chain, "name", "Probe");
    put(chain, "enabled", true);
    auto slot = probe["entries"][0];
    put(chain, "plugins", juce::Array<var>{slot});
    var vals = object();
    put(slot, "values", vals);
    auto param = [&](String name) {
        for (int i = 0; i < slot["parameters"].size(); ++i) {
            auto p = slot["parameters"][i];
            if (p["name"].toString() == name)
                return p["id"].toString();
        }
        throw std::runtime_error("Probe parameter missing");
    };
    Audio x(1, std::vector<double>(8192));
    for (size_t i = 0; i < x[0].size(); ++i)
        x[0][i] = .5 * std::sin(2 * std::numbers::pi * 19 * i / 97.);
    auto run = [&](const var &cfg) {
        auto y = x;
        auto f = processXiaoGuoQiChuanJie(y, 48000, cfg);
        expect(f.notice.isEmpty(), f.notice);
        return y;
    };
    auto error = [&](const Audio &y, double gain) {
        double e = 0;
        for (size_t i = 0; i < x[0].size(); ++i)
            e = std::max(e, std::abs(y[0][i] - gain * x[0][i]));
        return e;
    };
    put(vals, param("Tail echo"), 1.);
    put(chain, "tail", .01);
    Audio impulse(1, std::vector<double>(33));
    impulse.front().back() = .25;
    auto tailResult = processXiaoGuoQiChuanJie(impulse, 48000, chain);
    expect(tailResult.notice.isEmpty() && impulse[0].size() == 513 && std::abs(impulse[0][64] - .175) < 1e-6,
           "tail clocks the hosted delay after the last input frame");
    put(vals, param("Tail echo"), 0.);
    put(chain, "tail", 0.);
    put(chain, "mix", 50.);
    auto y = run(chain);
    expect(error(y, 1) < 1e-6, "latency compensated parallel mix");
    put(chain, "mix", 100.);
    auto bell = object();
    put(bell, "hz", 3100);
    put(bell, "q", 1.2);
    put(bell, "db", 8.);
    put(chain, "bands", juce::Array<var>{bell});
    expect(error(run(chain), 1) < 1e-5, "reciprocal emphasis");
    Audio longTone(1, std::vector<double>(96000));
    for (size_t i = 0; i < longTone[0].size(); ++i)
        longTone[0][i] = .5 * std::sin(2 * std::numbers::pi * 3100 * i / 48000.) +
                         .2 * std::sin(2 * std::numbers::pi * 120 * i / 48000.);
    auto bandOutput = longTone;
    expect(processXiaoGuoQiChuanJie(bandOutput, 48000, chain).notice.isEmpty(), "band match through a linear plugin");
    double bandError = 0.;
    for (size_t i = 0; i < longTone[0].size(); ++i)
        bandError = std::max(bandError, std::abs(bandOutput[0][i] - longTone[0][i]));
    expect(bandError < 1.e-5, "band match leaves a reciprocal linear response intact after settling");
    put(vals, param("Drive"), 1.);
    bandOutput = longTone;
    auto unmatched = longTone;
    processXiaoGuoQiChuanJie(bandOutput, 48000, chain);
    put(bell, "match", false);
    processXiaoGuoQiChuanJie(unmatched, 48000, chain);
    double bandDifference = 0.;
    for (size_t i = 48000; i < longTone[0].size(); ++i)
        bandDifference += std::abs(bandOutput[0][i] - unmatched[0][i]);
    expect(bandDifference > .1, "band match compensates a saturated emphasis band");
    put(vals, param("Drive"), 0.);
    put(chain, "bands", juce::Array<var>{});
    auto m = object(), map = object();
    put(map, "slot", 0);
    put(map, "param", param("Gain"));
    put(m, "maps", juce::Array<var>{map});
    put(m, "value", .25);
    put(chain, "macros", juce::Array<var>{m});
    expect(error(run(chain), .5) < 2e-5, "macro drives native gain");
    {
        auto mixed=chain.clone(), sat=baoHeQiSlot();
        put(mixed,"plugins",juce::Array<var>{mixed["plugins"][0],sat});
        auto expected=run(chain);applyBaoHeQi(expected,48000,sat);
        expect(run(mixed)==expected,"native macro and latency preserved before local Saturation");
        put(map,"param","$mix");put(map,"min",0.);put(map,"max",0.);
        put(mixed,"macros",juce::Array<var>{m});
        expect(run(mixed)==x,"global macro bypasses the entire mixed rack");
        put(map,"param",param("Gain"));put(map,"max",1.);
    }
    {
        XiaoGuoQiChuanJieHost h(chain, 48000, 1);
        auto saved = h.state();
        juce::MemoryBlock preset;
        expect(preset.fromBase64Encoding(saved["plugins"][0]["vstPreset"].toString()) && preset.getSize() > 48 &&
                   std::memcmp(preset.getData(), "VST3", 4) == 0,
               "portable VST3 preset header");
        expect(saved["plugins"][0]["state"].toString().isNotEmpty(), "native state capture");
        put(saved, "macros", juce::Array<var>{});
        expect(error(run(saved), .5) < 2e-5, "restored VST3 state");
    }
    put(chain, "macros", juce::Array<var>{});
    put(vals, param("Drive"), 1.);
    auto normal = run(chain);
    expect(normal == run(chain), "deterministic nonlinear rendering");
    put(slot, "os", 4);
    auto high = run(chain);
    auto alias = [&](const Audio &a) {
        double c = 0, s = 0;
        int begin = 970, end = 7760;
        for (int i = begin; i < end; ++i) {
            double p = 2 * std::numbers::pi * 57 * i / 97.;
            s += a[0][i] * std::sin(p);
            c += a[0][i] * std::cos(p);
        }
        return std::hypot(s, c);
    };
    expect(alias(high) < .05 * alias(normal), "oversampling rejects folded third harmonic");
    put(slot, "os", 1);
    auto reading = baoHeTianMiDian(chain, x, 48000);
    expect(reading.available && !reading.response.empty() && !reading.crestLoss.empty(),
           "measured saturation drive recommendation");
    expect(reading.aliasDb > -45. && reading.warnings.contains("Aliasing") && reading.figures.contains("THD"),
           "saturation readout measures stretch and folded harmonics");
    put(vals, param("Drive"), 0.);
    auto neutral = baoHeTianMiDian(chain, x, 48000);
    expect(!neutral.available && neutral.kind.contains("Linear"), "linear chain has no saturation proposal");
    expect(neutral.aliasDb < -100 && std::abs(neutral.hitChange) < .01 && std::abs(neutral.loudnessChange) < .01 &&
               std::abs(neutral.toneChange) < .01,
           "transparent chain leaves measured stretch unchanged");
    put(vals, param("Drive"), 1.);
    auto quiet = chain.clone();
    put(quiet, "plugins", juce::Array<var>{silent["entries"][0]});
    auto z = x;
    auto notice = processXiaoGuoQiChuanJie(z, 48000, quiet);
    expect(notice.notice.contains("No sound") && error(z, 0) == 0, "silent plugin detection");
    put(quiet, "mix", 25.);
    z = x;
    expect(processXiaoGuoQiChuanJie(z, 48000, quiet).notice.contains("No sound"), "partly dry mix reports silent insert");
    put(vals, param("Simulate host failure"), 1.);
    z = x;
    notice = processXiaoGuoQiChuanJie(z, 48000, chain);
    expect(notice.notice.contains("silenced") && error(z, 0) == 0, "isolated host failure");
    {
        auto linear = xiaoGuoQiChuanJieDefaults();
        put(linear, "enabled", true);
        auto e = probe["entries"][0].clone();
        put(e, "values", object());
        put(linear, "plugins", juce::Array<var>{e});
        XiaoGuoQiChuanJieHost monitor(linear, 48000, 1, true);
        std::array<float, wire::frames> b;
        for (int j = 0; j < 64; ++j) {
            for (int k = 0; k < wire::frames; ++k)
                b[k] = .125f * (float)std::sin((j * wire::frames + k) * std::numbers::pi / 24);
            monitor.block(b.data());
        }
        auto reading = monitor.health();
        expect(reading["outputSpectrum"].size() == 31 && (double)reading["tpOut"] > -20 &&
                   std::abs((double)reading["lufsIn"] - (double)reading["lufsOut"]) < .01,
               "live-host meters and aligned monitoring to memory");
    }
    auto width = kuanDuDefaults(true);
    auto wide = x;
    applyKuanDu(wide, 48000, width);
    auto image = stereoImage(wide, nullptr, 48000), both = stereoImage(wide, &x, 48000);
    expect(std::abs(image.correlation + 1) < 1e-8 && image.monoLoss < -100, "side-only WIDTH");
    expect(std::abs(both.monoLoss + 1.2) < .05 && !both.x.empty() && both.bands.size() == 20,
           "goniometer and mono residual");
    expect(std::abs(stereoImage({x[0], x[0]}, nullptr, 48000).correlation - 1.) < 1e-10, "in-phase correlation");
    Review r;
    Track t;
    t.name = "Kick In.wav";
    t.classification = classify(t.name);
    t.output = "01_Kick_In";
    t.outputNumber = 1;
    t.data = object();
    put(t.data, "rate", 48000);
    put(t.data, "samples", 8192);
    put(t.data, "channels", 1);
    t.hunYinQi = true;
    r.tracks.push_back(t);
    auto state = object();
    auto v2 = addCopy(state, r, t, false, false), fx1 = addCopy(state, r, t, true, true);
    insertCopies(r, state);
    expect(r.tracks.size() == 3 && r.tracks[1].output == "01_Kick_In_v2" &&
               r.tracks[2].output == "01_Kick_In_fx1" && r.tracks[2].outputNumber == 0,
           "copy placement and identity");
    auto e = state.getProperty(v2, {});
    put(e, "removed", true);
    r.tracks.resize(1);
    insertCopies(r, state);
    expect(r.tracks[1].removed, "copy removed");
    put(e, "removed", false);
    r.tracks.resize(1);
    put(r.tracks[0].plan = object(), "hpf", 10);
    insertCopies(r, state);
    expect(!r.tracks[1].removed && (int)r.tracks[2].plan["hpf"] == 10, "restore identity and follow parent");
    Session session;
    session.source = root.getChildFile("FX delivery");
    session.trackRoot = session.source;
    session.trackRoot.createDirectory();
    session.tracks.add("Keys.wav");
    auto wave = session.trackRoot.getChildFile("Keys.wav");
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = wave.createOutputStream();
        auto writer = wav.createWriterFor(
            stream,
            juce::AudioFormatWriterOptions{}.withSampleRate(48000).withNumChannels(1).withBitsPerSample(24));
        juce::AudioBuffer<float> b(1, (int)x[0].size());
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample(0, i, (float)x[0][i]);
        expect(writer && writer->writeFromAudioSampleBuffer(b, 0, b.getNumSamples()), "fixture audio");
    }
    auto data = analyse(wave, settings.cache);
    std::map<String, var> measurements{{"Keys.wav", data}};
    auto sessionState = object(), opts = object(), entry = object();
    put(opts, "preset", presetData("As recorded"));
    put(sessionState, "sessionOptions", opts);
    put(vals, param("Simulate host failure"), 0.);
    put(slot, "os", 1);
    put(chain, "tail", .02);
    put(entry, "xiaoGuoQiChuanJie", chain);
    put(entry, "hunYinQi", true);
    put(sessionState, "Keys.wav", entry);
    auto sessionReview = review(session, measurements, {}, sessionState);
    auto primary = sessionReview.tracks.front();
    {
        RenderOptions o;
        o.destination = root.getChildFile("Live rack");
        o.liveChains = o.originals = true;
        auto folder = renderSession(session, sessionReview, settings, o).folder;
        auto manifest = [&] { return juce::JSON::parse(folder.getChildFile("Report/report.json")); };
        auto row = manifest()["outputs"][0];
        auto device = row["devices"][0];
        auto preset = folder.getChildFile(device["path"].toString());
        juce::ZipFile zip(folder.findChildFiles(File::findFiles, false, "*.dawproject")[0]);
        auto packed = zip.getIndexOfFileName(device["path"]);
        expect(row["devices"].size() == 1 && packed >= 0 && preset.existsAsFile(), "portable FX state in both destinations");
        std::unique_ptr<juce::InputStream> state(zip.createStreamForEntry(packed));
        auto external = preset.createInputStream();
        expect(juce::SHA256(*external) == juce::SHA256(*state), "Reaper preset matches the embedded VST3 state");
        std::unique_ptr<juce::InputStream> xml(zip.createStreamForEntry(zip.getIndexOfFileName("project.xml")));
        auto projectXml = xml->readEntireStreamAsString();
        expect(projectXml.contains("<Vst3Plugin") && projectXml.contains("deviceName=\"" + device["name"].toString() + "\"") &&
               int(row["xiaoGuoQiChuanJieLatencySamples"]) == 0,
               "live VST3 device on dry project track");
        auto parsed = juce::XmlDocument::parse(projectXml);
        auto *folderTrack = parsed->getChildByName("Structure")->getChildByAttribute("name", "Originals");
        expect(folderTrack && folderTrack->getChildByName("Channel")->getChildByName("Mute")->getBoolAttribute("value"),
               "original tracks route through a muted DAWproject group");
        auto printed = sessionReview;
        printed.tracks.front().plan = primary.plan.clone();
        auto cfg = value(printed.tracks.front().plan["xiaoGuoQiChuanJie"]);
        for (int pass = 0; pass < 4; ++pass) {
            put(cfg,"mix",pass == 0 ? 75. : 100.);
            put(cfg,"bands",pass == 1 ? var(juce::Array<var>{bell}) : var(juce::Array<var>{}));
            o.liveSet = pass == 2;
            o.aaf = pass == 3;
            renderSession(session, printed, settings, o);
            auto fallback = manifest()["outputs"][0];
            expect(!fallback.hasProperty("devices") && int(fallback["xiaoGuoQiChuanJieLatencySamples"]) == 32 &&
                   !preset.existsAsFile(), "wet mix, Emphasis, Live Set and AAF print the chain");
        }
    }
    {
        auto pair = sessionReview;
        auto second = primary;
        second.name = second.sourceGroup = "Second keys.wav";
        second.output = "02_Keys";
        auto source = session.trackRoot.getChildFile(second.name);
        expect(wave.copyFileTo(source), "second independent FX input");
        second.data = primary.data.clone();
        put(second.data, "mtime", source.getLastModificationTime().toMilliseconds());
        second.plan = primary.plan.clone();
        auto fx = value(second.plan["xiaoGuoQiChuanJie"]);
        put(fx, "gainIn", -12.);
        pair.tracks.push_back(second);
        RenderOptions options;
        options.destination = root.getChildFile("Independent chains");
        options.onlyChanged = false;
        auto run = [&] {
            auto result = renderSession(session, pair, settings, options);
            expect(result.written == 2 && result.xiaoGuoQiChuanJieNotices.isEmpty(), "both VST3 chains completed");
            StringArray hashes;
            for (auto &t : pair.tracks)
                hashes.add(juce::SHA256(result.folder.getChildFile("Audio/" + t.output + ".wav")).toHexString());
            return hashes;
        };
        auto parallelHashes = run();
        options.forceSerial = true;
        expect(run() == parallelHashes, "isolated VST3 helpers produce the same WAVs in parallel and serial");
    }
    {
        auto typed = object(), options = object(), all = object(), config = object(), typeFx = object();
        auto preset = presetData("As recorded");
        expect(storeXiaoGuoQiChuanJie(settings, "Keys rack", chain), "named chain saved");
        put(typeFx, "preset", "Keys rack");
        put(typeFx, "mix", 60.);
        put(config, "xiaoGuoQiChuanJie", typeFx);
        put(all, types()[primary.classification.type].name, config);
        put(preset, "types", all);
        put(options, "preset", preset);
        put(typed, "sessionOptions", options);
        resolveChains(typed, settings);
        auto inherited = value(review(session, measurements, {}, typed).tracks.front().plan["xiaoGuoQiChuanJie"]);
        expect(inherited["plugins"].size() == 1 && (double)inherited["mix"] == 60.,
               "type preset inherits the library rack and supplies a local blend");
        auto change = object(), local = object();
        put(change, "mix", 30.);
        put(local, "xiaoGuoQiChuanJie", change);
        put(typed, "Keys.wav", local);
        auto applied = value(review(session, measurements, {}, typed).tracks.front().plan["xiaoGuoQiChuanJie"]);
        expect(applied["plugins"].size() == 1 && (double)applied["mix"] == 30. &&
                   (double)readXiaoGuoQiChuanJie(settings, "Keys rack")["mix"] == 100.,
               "track retouch preserves type and library settings");
    }
    auto dup = addCopy(sessionState, sessionReview, primary, false, false);
    auto parallel = addCopy(sessionState, sessionReview, primary, true, true);
    auto xiaoGuoQiChuanJieEntry = sessionState.getProperty(parallel, {});
    auto w = kuanDuDefaults(false);
    put(xiaoGuoQiChuanJieEntry, "kuanDu", w);
    resolveChains(sessionState, settings);
    expect(saveState(stateFile(settings, session), sessionState), "session state write");
    expect(!juce::JSON::parse(stateFile(settings, session)).hasProperty("xiaoGuoQiChuanJieLibrary"),
           "session stores only its own chain edits");
    sessionReview = review(session, measurements, {}, readState(settings, session));
    auto &tracks = sessionReview.tracks;
    expect(tracks.size() == 3 && tracks[1].name == dup && tracks[2].name == parallel &&
               !enabled(tracks[2].plan["xiaoGuoQiChuanJie"]),
           "state round-trip with independent FX return");
    HunYinQiDesk rack(sessionReview, sessionReview.mix);
    expect(rack.channels.size() == 3 && rack.channels[1].mute && rack.channels[2].mute, "desk copies born muted");
    auto aud = preview(session, sessionReview, tracks[0], settings, 12, 48000);
    auto stems = renderMixGroup(session, sessionReview, tracks[0], settings, 48000, {});
    expect(stems.size() == 1 && aud.after == stems[0].after, "preview equals Mixer stem");
    auto parallelAudio = renderMixGroup(session, sessionReview, tracks[2], settings, 48000, {});
    expect(parallelAudio[0].after.size() == 2 && parallelAudio[0].after[0] == parallelAudio[0].after[1],
           "WIDTH off duplicates mono into L/R");
    RenderOptions o;
    o.destination = root.getChildFile("fx-render");
    o.quChuJingYinMode = "Audio";
    o.aaf = o.liveSet = true;
    o.drumMidi = false;
    auto folder = renderSession(session, sessionReview, settings, o).folder;
    auto rendered = [&](int i) {
        double sr = 0;
        return readAudio(folder.getChildFile("Audio/" + tracks[i].output + ".wav"), sr);
    };
    auto pcm = rendered(0);
    expect(pcm.front().size() == x.front().size() + 960 && aud.after.front().size() == pcm.front().size(),
           "FX tail in render, preview and Mixer");
    expect(pcm == rendered(1), "duplicate is sample-identical to v1");
    double maxErr = 0;
    for (size_t i = 0; i < pcm[0].size(); ++i)
        maxErr = std::max(maxErr, std::abs(pcm[0][i] - aud.after[0][i]));
    expect(maxErr < 1e-6, "render equals FX audition");
    auto report = juce::JSON::parse(folder.getChildFile("Report/report.json"));
    for (auto &t : tracks) {
        auto channel = report["desk"]["channels"].getProperty(t.name, {});
        expect(channel.hasProperty("db") && (double)channel["db"] == 0. &&
                   (bool)channel["mute"] == t.parent.isNotEmpty(),
               "copies created before opening the miniMix export muted at unity");
    }
    expect(report["outputs"].size() == 3 && report["outputs"][1]["parent"].toString() == "Keys.wav" &&
               (int)report["outputs"][0]["xiaoGuoQiChuanJieLatencySamples"] == 32,
           "report identity and latency");
    auto format = [&](String ext) { return folder.findChildFiles(File::findFiles, false, "*." + ext)[0]; };
    juce::ZipFile zip(format("dawproject"));
    std::unique_ptr<juce::InputStream> project(zip.createStreamForEntry(zip.getIndexOfFileName("project.xml")));
    auto live = format("als").createInputStream();
    juce::GZIPDecompressorInputStream gz(live.get(), false, juce::GZIPDecompressorInputStream::gzipFormat);
    auto inOrder = [&](String text) {
        int last = -1;
        for (auto &row : tracks) {
            auto offset = text.indexOf(last + 1, row.output);
            if (offset <= last)
                return false;
            last = offset;
        }
        return true;
    };
    expect(project && inOrder(project->readEntireStreamAsString()) && inOrder(gz.readEntireStreamAsString()) &&
               inOrder(format("rpp").loadFileAsString()),
           "copy placement in DAWproject, Live and Reaper");
    cfbtest::Reader aaf(format("aaf"));
    String mob = "/Header-2/Content-3b03/Mobs-1901{0}/Slots-4403";
    for (int i = 0; i < 3; ++i) {
        auto bytes = aaf.property(mob + "{" + String(i) + "}", 0x4802);
        String label(juce::CharPointer_UTF16((const juce::CharPointer_UTF16::CharType *)bytes.data()));
        expect(label.startsWith(tracks[i].output), "AAF slot order including muted copies");
    }
    auto v3 = addCopy(sessionState, sessionReview, tracks[1], false, false);
    auto rec = sessionState.getProperty(dup, {});
    put(rec, "removed", true);
    auto remaining = review(session, measurements, {}, sessionState);
    expect(remaining.tracks[3].name == v3 && remaining.tracks[3].copyTag == "v3" &&
               remaining.tracks[3].parent == "Keys.wav",
           "copy-of-copy keeps v1 and stable version numbers");
    put(rec, "removed", false);
    put(entry, "enabled", false);
    auto without = review(session, measurements, {}, sessionState);
    expect(!without.tracks[0].enabled && without.tracks[1].enabled && without.tracks[2].enabled,
           "copies independent of parent inclusion");
    std::cout << "Isolated VST3 scan, host, DSP and copies passed\n";
    return checks;
}
