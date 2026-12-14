#include "core/HunYinQi.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <map>
#include <numbers>
#include <stdexcept>

using namespace qianzou;
namespace {
using Signal = std::vector<double>;
constexpr double rate = 8000, tau = 2 * std::numbers::pi;
void wave(const File &f, const Signal &samples) {
    std::unique_ptr<juce::OutputStream> stream = f.createOutputStream();
    juce::WavAudioFormat wav;
    auto w = wav.createWriterFor(
        stream, juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(24));
    if (!w)
        throw std::runtime_error("Create music fixture");
    juce::AudioBuffer<float> buf(1, 1024);
    for (size_t i = 0; i < samples.size(); i += 1024) {
        int n = (int)std::min<size_t>(1024, samples.size() - i);
        for (int j = 0; j < n; ++j)
            buf.setSample(0, j, (float)samples[i + j]);
        if (!w->writeFromAudioSampleBuffer(buf, 0, n))
            throw std::runtime_error("Write music fixture");
    }
}
void pdfFixture(const File &f, bool scanned) {
    juce::MemoryOutputStream compressed;
    {
        juce::GZIPCompressorOutputStream zip(compressed, 6);
        auto content = scanned ? String("q 1 0 0 1 0 0 cm Q")
                               : String("BT /F1 12 Tf (Tempo 128) Tj [( solo) -40 ( at 2:10)] TJ ET");
        zip.write(content.toRawUTF8(), content.getNumBytesAsUTF8());
    }
    juce::MemoryOutputStream pdf;
    pdf << "%PDF-1.4\n";
    std::vector<int64_t> offsets;
    auto obj = [&](String value) {
        offsets.push_back(pdf.getPosition());
        pdf << String((int)offsets.size()) << " 0 obj\n" << value << "\nendobj\n";
    };
    obj("<< /Type /Catalog /Pages 2 0 R >>");
    obj("<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    obj("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /Font << /F1 4 0 R >> >> /Contents 5 "
        "0 R >>");
    obj("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    offsets.push_back(pdf.getPosition());
    pdf << "5 0 obj\n<< /Length " << String((int)compressed.getDataSize()) << " /Filter /FlateDecode >>\nstream\n";
    pdf.write(compressed.getData(), compressed.getDataSize());
    pdf << "\nendstream\nendobj\n";
    auto xref = pdf.getPosition();
    pdf << "xref\n0 6\n0000000000 65535 f \n";
    for (auto pos : offsets)
        pdf << String((juce::int64)pos).paddedLeft('0', 10) << " 00000 n \n";
    pdf << "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n" << String(xref) << "\n%%EOF";
    if (!f.replaceWithData(pdf.getData(), pdf.getDataSize()))
        throw std::runtime_error("Create PDF");
}
double err(const Signal &x, const Signal &y) {
    if (x.size() != y.size())
        return 1e9;
    double peak = 0;
    for (size_t i = 0; i < x.size(); ++i)
        peak = std::max(peak, std::abs(x[i] - y[i]));
    return peak;
}
} // namespace
int musicTests(const File &root) {
    int count = 0;
    auto check = [&](bool ok, String name) {
        if (!ok)
            throw std::runtime_error(("M4: " + name).toStdString());
        ++count;
    };
    auto dir = root.getChildFile("Music tests");
    dir.createDirectory();
    auto settings = Settings::load(dir.getChildFile("profile"));
    {
        auto source = object(), detected = object(), state = object(), timing = object(), notes = object();
        put(detected, "bpm", 80.); put(detected, "fixed", false); put(detected, "key", "C major");
        put(source, "detected", detected);
        put(notes, "message", "Tempo 125, in D minor."); put(state, "notes", notes);
        auto m = musicalDecisions(source, state);
        check((double)m["bpm"] == 125 && keyLetters(m["key"]) == "Dm" && !(bool)m["measuredFixed"],
              "Notes default preserves the measured unsteady beat");
        put(timing, "tempoSource", "detected"); put(timing, "keySource", "detected"); put(state, "timing", timing);
        m = musicalDecisions(source, state);
        check((double)m["bpm"] == 80 && !(bool)m["fixed"] && keyLetters(m["key"]) == "C",
              "Measured tempo and key remain selectable with notes present");
        put(timing, "keySource", "manual"); put(timing, "key", "Ebm");
        check(musicalDecisions(source, state)["key"].toString() == "Ebm" && keyLetters("bad key").isEmpty(),
              "Manual key in DAW spelling and invalid input");
        std::array<double,12> fifths{}, bass{};
        fifths[0] = 1.; fifths[7] = .8; bass[0] = 1.;
        double confidence;
        check(musicalKey(fifths, bass, confidence).contains("mode unclear"), "Fifths alone do not imply a major key");
    }
    auto notes = parseNotes("tempo 128, 3/4, in D minor. Solo at 2:10. Good take 3. Don't use take 2.");
    check((double)notes["bpm"] == 128 && (int)notes["numerator"] == 3 && notes["key"].toString() == "D minor",
          "English tempo, metre and key");
    check(notes["goodTake"].toString() == "3" && notes["excludeTake"].toString() == "2" &&
              (double)notes["markers"][0]["at"] == 130,
          "English takes and marker");
    auto spanish =
        parseNotes("Tempo 96, en re menor, el solo empieza a las 2:10. No usar la toma 2. Usar la toma 4.");
    check(spanish["key"].toString() == "D minor" && spanish["excludeTake"].toString() == "2" &&
              spanish["goodTake"].toString() == "4" && (double)spanish["markers"][0]["at"] == 130,
          "Spanish directions");
    auto zh = parseNotes("速度 128，6/8，調性 D小調。獨奏在 2:10，不要用第2，保留第4。第33小節改為140"_js);
    check((double)zh["bpm"] == 128 && zh["key"].toString() == "D minor" && (double)zh["markers"][0]["at"] == 130 &&
              zh["excludeTake"].toString() == "2" && (int)zh["changes"][0]["bar"] == 33,
          "Chinese directions and compound metre");
    auto excluded = parseNotes("Do not use \"Room Far.wav\".");
    check(excluded["excludeTracks"][0].toString() == "room far.wav", "explicit track exclusions");
    auto changes = parseNotes("120 bpm, changes to 140 at bar 33");
    check((double)changes["changes"][0]["bpm"] == 140 && (int)changes["changes"][0]["bar"] == 33, "tempo change");
    {
        auto music = changes.clone();
        put(music, "fixed", true);
        put(music, "downbeat", .35);
        auto grid = beatGrid(music);
        check(std::abs(grid.atBar(33) - (.35 + 64 + 240. / 140)) < 1e-8 &&
                  std::abs(grid.nearest(66.1) - grid.atBar(33)) < 1e-8,
              "bar snapping crosses tempo change");
    }
    {
        auto m = parseNotes("120 bpm, changes to 90 at 0:13.");
        put(m, "fixed", true);
        auto g = beatGrid(m);
        check((double)m["changes"][0]["at"] == 13 && std::abs(g.atBar(6.5) - 13) < 1.e-7 &&
                  std::abs(g.atBar(7.5) - (13 + 240. / 90)) < 1.e-7,
              "timestamp tempo change");
    }
    auto rtf = dir.getChildFile("notes.rtf");
    rtf.replaceWithText(R"({\rtf1{\fonttbl{\f0 Arial;}}Tempo \b 128\b0\par Solo \u65?})");
    check(documentText(rtf) == "Tempo 128\nSolo A", "RTF controls, skipped destination and unicode fallback");
    auto xml = dir.getChildFile("word.xml");
    xml.replaceWithText(
        R"(<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:body><w:p><w:r><w:t>Tempo </w:t></w:r><w:r><w:t>128</w:t></w:r></w:p></w:body></w:document>)");
    auto doc = dir.getChildFile("notes.docx");
    {
        auto ct = dir.getChildFile("types.xml"), rel = dir.getChildFile("rels.xml");
        ct.replaceWithText(
            R"(<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/></Types>)");
        rel.replaceWithText(
            R"(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/></Relationships>)");
        juce::ZipFile::Builder z;
        z.addFile(xml, 5, "word/document.xml");
        z.addFile(ct, 5, "[Content_Types].xml");
        z.addFile(rel, 5, "_rels/.rels");
        auto stream = doc.createOutputStream();
        check(stream && z.writeToStream(*stream, nullptr), "create DOCX fixture");
    }
    check(documentText(doc) == "Tempo 128", "DOCX run text");
    auto pdf = dir.getChildFile("text.pdf");
    pdfFixture(pdf, false);
    check(documentText(pdf).contains("Tempo 128") && documentText(pdf).contains("solo at 2:10"),
          "Flate PDF literal and array");
    auto scan = dir.getChildFile("scan.pdf");
    pdfFixture(scan, true);
    check(documentText(scan).contains("scanned"), "image-only PDF");
    auto state = object();
    auto gridResult = var{};
    for (int bpm : {90, 120, 174, 0}) {
        Session s;
        s.source = s.trackRoot = dir.getChildFile("click" + String(bpm));
        s.trackRoot.createDirectory();
        Signal clicks(20 * (int)rate);
        int beat = 0, meter = bpm == 90 ? 3 : 4;
        for (double t = .35; t < 19.9; ++beat) {
            for (int i = 0; i < 90; ++i)
                clicks[(size_t)std::round(t * rate) + i] =
                    ((beat % meter) ? .27 : .78) * std::exp(-i / 17.) * std::cos(tau * 1500 * i / rate);
            t += 60. / (bpm ? bpm : (beat < 16 ? 93 : 142));
        }
        auto f = s.trackRoot.getChildFile("Click.wav");
        wave(f, clicks);
        s.tracks.add(f.getFileName());
        auto data = analyse(f, settings.cache);
        auto r = review(s, {{f.getFileName(), data}}, {}, state);
        analyseMusic(s, r, settings, state);
        if (!bpm) {
            check(!(bool)r.music["fixed"], "variable tempo rejected");
            continue;
        }
        check((bool)r.music["fixed"] && std::abs((double)r.music["bpm"] - bpm) <= .5,
              "click BPM " + String(bpm) + " got " + r.music["bpm"].toString());
        check(std::abs((double)r.music["downbeat"] - .35) < .02 && (int)r.music["numerator"] == meter,
              "downbeat and metre " + String(bpm));
        if (bpm == 120)
            gridResult = r.music;
    }
    {
        Review r;
        r.music = gridResult;
        Track t;
        t.name = "Click.wav";
        t.enabled = true;
        t.hunYinQi = true;
        t.data = object();
        put(t.data, "rate", 8000);
        put(t.data, "samples", 480000);
        r.tracks.push_back(t);
        HunYinQiDesk d(r, {});
        auto grid = beatGrid(r.music);
        check(std::abs(d.stretch.length - 8 * grid.bar()) < 1e-6 &&
                  std::abs(d.stretch.start - grid.downbeat) < 1e-6,
              "eight bars starting on measured one");
        int k = d.addPart(6.8);
        d.movePart(k, 9.7);
        check(std::abs(d.parts[k].at - grid.nearest(9.7)) < 1e-9, "marker drag follows measured grid");
        auto edited = d.save();
        HunYinQiDesk saved(r, edited);
        check(saved.parts.size() == d.parts.size() && saved.parts[k].at == d.parts[k].at,
              "manual markers survive regeneration");
    }
    for (auto [rootNote, minor, key] :
         {std::tuple{60, false, "C major"}, {57, true, "A minor"}, {66, false, "F# major"}}) {
        Session s;
        s.source = s.trackRoot = dir.getChildFile("chords" + String(rootNote));
        s.trackRoot.createDirectory();
        Signal chords(8 * (int)rate), bass(chords.size());
        int intervals[]{0, 5, 7, 0};
        for (size_t i = 0; i < chords.size(); ++i) {
            int bar = (int)(i / rate / 2);
            int root = rootNote + intervals[bar];
            double t = i / rate;
            bool m = minor && bar != 2;
            for (int k : {0, m ? 3 : 4, 7})
                chords[i] += .09 * std::sin(tau * 440 * std::exp2((root + k - 69) / 12.) * t);
            bass[i] = .22 * std::sin(tau * 440 * std::exp2((root - 12 - 69) / 12.) * t);
        }
        std::map<String, var> data;
        for (auto [name, a] : {std::pair{"Piano.wav", &chords}, {"Bass DI.wav", &bass}}) {
            auto f = s.source.getChildFile(name);
            wave(f, *a);
            s.tracks.add(name);
            data[name] = analyse(f, settings.cache);
        }
        auto r = review(s, data, {}, state);
        analyseMusic(s, r, settings, state);
        check(r.music["key"].toString() == key,
              String("chord progression ") + key + " got " + r.music["key"].toString());
    }
    {
        Session s;
        s.source = s.trackRoot = dir.getChildFile("Sections");
        s.source.createDirectory();
        Signal arrangement(24 * (int)rate);
        for (size_t i = 0; i < arrangement.size(); ++i) {
            double t = i / rate;
            double hz = t >= 8 && t < 16 ? 369.994 : 261.626;
            arrangement[i] = .25 * std::sin(tau * hz * t);
        }
        auto f = s.source.getChildFile("Piano.wav");
        wave(f, arrangement);
        s.tracks.add("Piano.wav");
        auto sections = review(s, {{"Piano.wav", analyse(f, settings.cache)}}, {}, state);
        analyseMusic(s, sections, settings, state);
        auto parts = sections.music["markers"];
        check(parts.size() == 3 && std::abs((double)parts[1]["at"] - 8.) < .8 &&
                  std::abs((double)parts[2]["at"] - 16.) < .8,
              "section novelty on recorded A/B/A audio");
    }
    std::vector<Signal> features(96, Signal(3));
    for (int i = 0; i < 96; ++i)
        features[i][i >= 32 && i < 64 ? 1 : 0] = 1;
    auto parts = findSections(features, .25, {120});
    check(parts.size() == 3 && (double)parts[1]["at"] == 8 && (double)parts[2]["at"] == 16, "A/B/A sections");
    auto nonaligned = [](double t) {
        return .23 * std::sin(tau * 80 * t) + .13 * std::sin(tau * 147 * t + .3) + .07 * std::sin(tau * 317 * t) +
               .05 * std::sin(tau * 971 * t);
    };
    Signal x(12000), y(x.size());
    for (size_t i = 0; i < x.size(); ++i) {
        x[i] = nonaligned(i / rate);
        y[i] = -nonaligned(i / rate - .0023);
    }
    auto m = measureDuiQi(x, y, rate, true);
    auto best = m["options"]["AUTO"];
    check((bool)m["enabled"] && (bool)best["invert"], "polarity flip");
    check(std::abs((double)best["ms"] + 2.3) < .05, "fractional delay " + best["ms"].toString());
    Audio corrected{y};
    applyMicDuiQi(corrected, rate, best);
    double a = 0, b = 0;
    for (size_t i = 100; i + 100 < x.size(); ++i) {
        a += std::pow(x[i] + y[i], 2);
        b += std::pow(x[i] + corrected[0][i], 2);
    }
    check(b > a * 1.6, "coherent band sum after alignment");
    auto rot = object();
    put(rot, "phaseHz", 85.);
    Audio quadrature{x};
    applyMicDuiQi(quadrature, rate, rot);
    auto phase = measureDuiQi(x, quadrature[0], rate, true);
    check((double)phase["options"]["D"]["correlation"] > .999 && (double)phase["options"]["D"]["phaseHz"] == 85 &&
              (bool)phase["options"]["D"]["reverse"],
          "90 degree all-pass solution");
    Session session;
    session.source = session.trackRoot = dir.getChildFile("Matched pair");
    session.source.createDirectory();
    std::map<String, var> data;
    for (auto [name, v] : {std::pair{"Kick In.wav", &x}, {"Kick Out.wav", &y}}) {
        auto f = session.source.getChildFile(name);
        wave(f, *v);
        session.tracks.add(name);
        data[name] = analyse(f, settings.cache);
    }
    auto r = review(session, data, {}, state);
    analyseMusic(session, r, settings, state);
    auto &mic = *std::find_if(r.tracks.begin(), r.tracks.end(), [](auto &t) { return t.name == "Kick Out.wav"; });
    check(enabled(mic.plan["duiQi"]), "real session mic grouping");
    {
        auto checked = [&](const Track &track, String name) {
            return std::any_of(track.warnings.begin(), track.warnings.end(), [&](const auto &w) {
                return w.name == name && w.checked;
            });
        };
        check(checked(mic, "Align") && checked(mic, "Polarity") && enabled(mic.plan["invertTrack"]),
              "the table shows aligned timing and polarity on the measured microphone");
        auto edited = state.clone(), entry = copyObject(edited.getProperty(mic.name, {})), flip = object();
        put(flip, "enabled", false); put(entry, "invertTrack", flip); put(edited, mic.name, entry);
        auto revised = review(session, data, {}, edited);
        auto it = std::find_if(revised.tracks.begin(), revised.tracks.end(), [&](const auto &t) { return t.name == mic.name; });
        check(it != revised.tracks.end() && checked(*it, "Align") && !checked(*it, "Polarity") &&
              enabled(it->plan["duiQi"]) && !enabled(it->plan["invertTrack"]), "polarity is independently switchable");
        auto wet = prepareAudio(session, mic, rate, settings, true).audio;
        auto off = prepareAudio(session, *it, rate, settings, true).audio;
        bool signal = false;
        for (size_t i = 0; i < wet.front().size(); ++i) {
            if (std::abs(wet.front()[i] + off.front()[i]) > 1.e-8) throw std::runtime_error("polarity did not invert PCM");
            signal |= std::abs(wet.front()[i]) > .01;
        }
        check(signal, "per-track polarity changes audible PCM with alignment still on");
    }
    auto u = object(), entry = object();
    put(u, "enabled", true);
    put(u, "option", "USER");
    put(u, "ms", -2.31);
    put(u, "invert", true);
    put(entry, "duiQi", u);
    put(state, mic.name, entry);
    saveJson(stateFile(settings, session), state);
    auto saved = readState(settings, session);
    applyPlans(r, session, saved);
    auto it = std::find_if(r.tracks.begin(), r.tracks.end(), [](auto &t) { return t.name == "Kick Out.wav"; });
    check(value(it->plan["duiQi"])["option"].toString() == "USER" &&
              std::abs((double)value(it->plan["duiQi"])["ms"] + 2.31) < 1e-8,
          "USER survives session reload");
    RenderOptions opts;
    opts.destination = dir.getChildFile("Exports");
    opts.quChuJingYinMode = "Audio";
    auto rendered = renderSession(session, r, settings, opts);
    double outputRate = 0;
    auto audio = readAudio(rendered.folder.getChildFile("Audio/" + it->output + ".wav"), outputRate);
    auto previewed = preview(session, r, *it, settings, 2);
    HunYinQiDesk desk(r, {});
    auto section = prepareSection(session, r, desk, settings, (int)rate, {0, 1.5});
    Signal stem;
    for (auto &block : section->blocks)
        for (auto &s : block->stems)
            if (s.id == it->name)
                stem.insert(stem.end(), s.after[0].begin(), s.after[0].end());
    check(err(previewed.after[0], audio[0]) < 1e-6 && err(stem, audio[0]) < 1e-6,
          "preview, Mixer and rendered aligned PCM");
    auto parsed = juce::JSON::parse(rendered.folder.getChildFile("Report/report.json"));
    check(juce::JSON::toString(parsed["outputs"]).contains("-2.31") &&
              rendered.folder.getChildFile("Report/report.html").loadFileAsString().contains("-2.31"),
          "shift in both reports");
    auto timing = object(), document = object();
    put(document, "message", "120 bpm, changes to 140 at bar 33. Solo at 0:01.");
    put(state, "notes", document);
    put(timing, "bpm", 125.);
    put(state, "timing", timing);
    applyPlans(r, session, state);
    check((double)r.music["bpm"] == 125 && r.music["tempoSource"].toString() == "manual",
          "manual wins over Notes");
    state.getDynamicObject()->removeProperty("timing");
    applyPlans(r, session, state);
    check((double)r.music["bpm"] == 120 && r.music["tempoSource"].toString() == "from Notes",
          "Notes wins over audio");
    put(r.music, "downbeat", .25);
    opts.snapToGrid = true;
    rendered = renderSession(session, r, settings, opts);
    auto project = rendered.folder.getChildFile("Matched pair.rpp").loadFileAsString();
    check(project.contains("TEMPO 120.000000 4 4") && project.contains("PT 64.250000000 140.000000") &&
              project.contains("solo"),
          "Reaper tempo, change and Notes markers");
    check((double)juce::JSON::parse(rendered.folder.getChildFile("Report/report.json"))["gridLeadInSeconds"] == 0,
          "tempo maps preserve timeline");
    put(r.music, "changes", juce::Array<var>{});
    put(r.music,"measuredBpm",120.);put(r.music,"measuredFixed",true);
    rendered = renderSession(session, r, settings, opts);
    auto padded = readAudio(rendered.folder.getChildFile("Audio/" + it->output + ".wav"), outputRate);
    check(padded[0].size() == audio[0].size() + 14000 &&
              std::all_of(padded[0].begin(), padded[0].begin() + 14000, [](auto v) { return v == 0; }),
          "render pads 1.75 s before first downbeat");
    {
        auto baseline = object(), doc = object();
        put(doc, "message", "Verse at 0:01");
        put(baseline, "notes", doc);
        auto r = review(session, data, {}, baseline);
        HunYinQiDesk d(r, {});
        check(d.parts.size() == 2, "Notes sections reach desk");
        d.parts[1].name = "My verse";
        auto mix = d.save();
        put(doc, "message", "Verse at 0:01. Intro at 0:00. Chorus at 0:08.");
        auto music = musicalDecisions(session.musicalAnalysis, baseline);
        auto combined = sessionMarkers(music, mix);
        check(juce::JSON::toString(combined).contains("My verse") &&
                  juce::JSON::toString(combined).contains("chorus"),
              "user marker rename survives new Notes sections");
    }
    {
        Review fresh;
        for (auto name : {"OH L.wav", "OH R.wav", "Room.wav", "Kick In.wav"}) {
            Track tr;
            tr.name = name;
            tr.classification = classify(name);
            tr.plan = object();
            fresh.tracks.push_back(tr);
        }
        planDuiQi(fresh, session, object(), false);
        check(std::none_of(fresh.tracks.begin(), fresh.tracks.end(),
                           [](const Track &t) {
                               return value(t.plan["duiQi"])["option"].toString() == "USER" ||
                                      t.plan["duiQi"]["user"].isObject();
                           }),
              "fresh session has no USER align state");
    }
    Signal env(200), guide(200);
    for (int i = 50; i < 85; ++i) {
        env[i] = .4;
        guide[i - 8] = .4;
    }
    check(vocalMap(juce::Array<var>{.1, .3}, juce::Array<var>{}, 100, 0).size() == 0,
          "malformed cached vocal events are skipped");
    auto map = vocalMap(vocalEvents(env, .005), vocalEvents(guide, .005), 100, 10);
    check(map.size() == 2 && std::abs(mappedTime(.25, map) - .21) < 1e-7, "vocal onset and release anchors");
    Audio syllable{Signal(8000)};
    for (int i = 2000; i < 3400; ++i)
        syllable[0][i] = .3 * std::sin(tau * 200 * i / rate);
    duiQiSyllables(syllable, rate, map);
    double moved = 0;
    for (int i = 1750; i < 1950; ++i)
        moved += syllable[0][i] * syllable[0][i];
    check(moved > 4, "pitch-preserving syllable advance");
    {
        auto voices = object();
        Review vocals;
        Session group;
        group.musicalAnalysis = object();
        for (auto [id, kind, lag] : {std::tuple{"Ldvox.wav", "Lead vocal", 0.},
                                     {"Vox Dbl.wav", "Lead vocal double", .04},
                                     {"BV.wav", "Backing vocals", .02},
                                     {"BV Dbl.wav", "Backing vocals", .06}}) {
            Track t;
            t.name = id;
            t.classification.type = findType(kind);
            t.plan = object();
            vocals.tracks.push_back(t);
            juce::Array<var> events;
            events.add(juce::Array<var>{.3 + lag, .5 + lag});
            put(voices, id, events);
        }
        put(group.musicalAnalysis, "voices", voices);
        auto user = object(), bv = object(), override = object();
        put(override, "guide", "Ldvox.wav");
        put(override, "enabled", true);
        put(bv, "duiQi", override);
        put(user, "BV.wav", bv);
        planDuiQi(vocals, group, user, false);
        check((double)value(vocals.tracks[0].plan["duiQi"])["tolerance"] == 10. &&
                  (double)value(vocals.tracks[1].plan["duiQi"])["tolerance"] == 10.,
              "lead vocal double leaves offsets within 10 ms alone");
        check(!enabled(vocals.tracks[0].plan["duiQi"]) && enabled(vocals.tracks[1].plan["duiQi"]) &&
                  value(vocals.tracks[3].plan["duiQi"])["guide"].toString() == "BV.wav",
              "guide stays put and doubles follow their own part");
        auto anchors = value(vocals.tracks[3].plan["duiQi"])["map"];
        check(anchors.size() == 2 && std::abs((double)anchors[0][1] - .3) < 1.e-8,
              "backing double follows its guide after guide alignment");
    }
    std::cout << "Tempo, metre, chromagram, Notes documents, alignment, grid and render parity: " << count
              << " checks\n";
    return count;
}
