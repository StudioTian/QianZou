#include "core/DengHuaQi.h"
#include "core/HunYinQi.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <iostream>
#include <numbers>
#include <random>

using namespace qianzou;
namespace {
constexpr int rate = 48000;
constexpr double tau = 2 * std::numbers::pi;
int checks = 0;
void check(bool ok, String what) {
    if (!ok)
        throw std::runtime_error(("M5: " + what).toStdString());
    ++checks;
}
Audio signal(double seconds, auto f) {
    Audio a(1, std::vector<double>((size_t)(seconds * rate)));
    for (size_t i = 0; i < a[0].size(); ++i)
        a[0][i] = f(i / (double)rate);
    return a;
}
void writeWave(const File &f, const Audio &a) {
    auto stream = f.createOutputStream();
    if (!stream)
        throw std::runtime_error("Cannot create tone fixture");
    std::unique_ptr<juce::OutputStream> out = std::move(stream);
    auto w = juce::WavAudioFormat().createWriterFor(
        out, juce::AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(1).withBitsPerSample(24));
    if (!w)
        throw std::runtime_error("Cannot encode tone fixture");
    std::vector<float> samples;
    for (double x : a[0])
        samples.push_back((float)x);
    const float *ch[]{samples.data()};
    if (!w->writeFromFloatArrays(ch, 1, (int)samples.size()))
        throw std::runtime_error("Truncated tone fixture");
}
double band(const Audio &a, double hz, double first, double end) {
    std::complex<double> v{};
    int n = 0;
    for (int i = (int)(first * rate); i < (int)(end * rate); ++i) {
        v += a[0][i] * std::polar(1., tau * i * hz / rate);
        ++n;
    }
    return powerDb(4 * std::norm(v) / (n * (double)n));
}
double maxDiff(const std::vector<double> &a, const std::vector<double> &b) {
    if (a.size() != b.size())
        return 1e10;
    double e = 0;
    for (size_t i = 0; i < a.size(); ++i)
        e = std::max(e, std::abs(a[i] - b[i]));
    return e;
}
double tilt(const var &data) {
    auto p = data["spectrum"];
    double bin = data["binHz"];
    auto energy = [&](double lo) {
        double e = 0;
        for (int i = (int)std::ceil(lo / bin); i < (int)std::ceil(2 * lo / bin); ++i)
            e += std::pow(10., (double)p[i] / 10.);
        return powerDb(e);
    };
    return energy(6500) - energy(130);
}
} // namespace
int dengHuaQiTests(const File &root) {
    auto dir = root.getChildFile("Tone");
    dir.createDirectory();
    auto settings = Settings::load(dir.getChildFile("settings"));
    settings.cache = dir.getChildFile("cache");
    Track t;
    t.name = "Piano.wav";
    t.classification = classify(t.name);
    std::mt19937 gen(34);
    std::uniform_real_distribution<double> noise(-.8, .8);
    auto pink = signal(3., [&](double) { return noise(gen); });
    std::vector<double> transfer(8192);
    for (int i = 0; i < 8192; ++i) {
        double hz = std::max(30., std::min(i, 8192 - i) * rate / 8192.);
        // Pink energy per octave, with a known 5.5 dB high shelf.
        transfer[i] = std::sqrt(30 / hz) * std::pow(10., 5.5 / (1 + std::pow(2300 / hz, 3.)) / 20.);
    }
    zeroPhaseResponse(pink, transfer);
    auto f = dir.getChildFile("Tilt.wav");
    writeWave(f, pink);
    t.data = analyse(f, settings.cache);
    auto eq = dengHuaQiProposal(t, "Standard");
    updateDengHuaQiTrim(eq, t.data);
    put(eq, "gongZhenYiZhi", false);
    auto corrected = pink;
    applyDengHuaQi(corrected, rate, eq, t.data);
    auto correctedFile = dir.getChildFile("Corrected.wav");
    writeWave(correctedFile, corrected);
    auto prior = tilt(t.data), remaining = tilt(analyse(correctedFile, settings.cache));
    check(prior > 4 && std::abs(remaining) < 2. && std::abs(remaining) < prior * .45,
          "pink-noise shelf residual " + String(remaining, 2) + " dB from " + String(prior, 2));
    check(dengHuaQiParameter("mid", 2.17) == 2.2 && dengHuaQiParameter("midHz", 1250.2) == 1250,
          "point and dial share gain and Hz quantisation");
    t.name = "Ldvox.wav";
    t.classification = classify(t.name);
    auto vox = signal(2., [&](double s) {
        double vowel = .10 * std::sin(tau * 287 * s) + .05 * std::sin(tau * 521 * s);
        double quChiYin = (s > .42 && s < .62) ? .4 * std::sin(tau * 7100 * s) + .2 * std::sin(tau * 6680 * s) : 0.;
        double blast = (s > 1.12 && s < 1.29) ? .7 * std::sin(tau * 66 * s) : 0.;
        return vowel + quChiYin + blast;
    });
    writeWave(dir.getChildFile(t.name), vox);
    t.data = analyse(dir.getChildFile(t.name), settings.cache);
    auto de = dengHuaQiProposal(t, "Standard");
    check((double)de["quChiYinDb"] == 5. && (double)de["quPenMaiDb"] == 10., "factory vocal reduction depths");
    check(t.data["sibilants"].size() > 0 && (bool)de["quChiYin"], "measured sibilance proposal");
    check(t.data["plosives"].size() > 0 && (bool)de["quPenMai"], "measured plosive proposal");
    for (auto k : {"autolow", "automid", "autohigh"})
        put(de, k, 0.);
    put(de, "gongZhenYiZhi", false);
    put(de, "tone", 0.);
    put(de, "fix", 0.);
    auto vocalsOnly = vox;
    applyDengHuaQi(vocalsOnly, rate, de, t.data);
    put(de, "enabled", false);
    auto untouched = vox;
    applyDengHuaQi(untouched, rate, de, t.data);
    check(untouched == vox, "Disabling EQ bypasses both vocal corrections");
    put(de, "enabled", true);
    put(de, "tone", 100.);
    auto clean = vox;
    applyDengHuaQi(clean, rate, de, t.data);
    check(clean == vocalsOnly, "Zero Tone and Fix retain both vocal event corrections");
    double essLoss = band(clean, 7100, .47, .59) - band(vox, 7100, .47, .59),
           boomLoss = band(clean, 66, 1.16, 1.25) - band(vox, 66, 1.16, 1.25);
    check(essLoss < -4., "sibilant attenuation " + String(essLoss, 2));
    check(boomLoss < -6., "plosive attenuation " + String(boomLoss, 2));
    check(std::abs(band(clean, 287, .72, 1.0) - band(vox, 287, .72, 1.0)) < .5, "vowel preserved");
    Track ring;
    ring.name = "Snare Top.wav";
    ring.classification = classify(ring.name);
    auto ringing = signal(2., [&](double s) { return .25 * std::sin(tau * 3100 * s) + .028 * noise(gen); });
    auto ringFile = dir.getChildFile(ring.name);
    writeWave(ringFile, ringing);
    ring.data = analyse(ringFile, settings.cache);
    auto peaks = ring.data["resonances"];
    bool found = false;
    for (int i = 0; i < peaks.size(); ++i)
        found |= std::abs((double)peaks[i]["hz"] - 3100) < 10;
    check(found, "persistent 3.1 kHz resonance");
    auto reso = dengHuaQiProposal(ring, "Standard");
    for (auto k : {"autolow", "automid", "autohigh"})
        put(reso, k, 0.);
    for (size_t i = 0; i < ringing[0].size(); ++i)
        ringing[0][i] += .05 * std::sin(tau * 3740 * i / rate);
    auto damped = ringing;
    applyDengHuaQi(damped, rate, reso, ring.data);
    check(band(damped, 3100, .4, 1.8) - band(ringing, 3100, .4, 1.8) < -5., "resonance attenuation");
    check(std::abs(band(damped, 3740, .4, 1.8) - band(ringing, 3740, .4, 1.8)) < .5,
          "neighbour of resonance preserved");
    auto hit = signal(
        1.5, [](double t) { return (.13 + .67 * std::exp(-100 * std::fmod(t, .2))) * std::sin(tau * 1000 * t); });
    auto in = measure(hit, rate);
    auto cv = object();
    put(cv, "enabled", true);
    put(cv, "shave", 4.);
    put(cv, "peakMatch", true);
    for (auto c : {"Soft", "Medium", "Hard", "Tube"}) {
        put(cv, "character", c);
        auto a = hit;
        auto r = applyXiaoFengQi(a, rate, cv, in.peak);
        auto out = measure(a, rate);
        check(out.peak <= in.peak + 1e-7 && std::abs(out.peak - in.peak) < .01, String(c) + " true peak match");
        check(out.rms > in.rms + 1.2 && r.reduction > 1.5, String(c) + " more RMS at same peak");
        auto delta = difference(a, hit);
        bool exact = true;
        for (size_t i = 0; i < a[0].size(); ++i)
            exact &= delta[0][i] == a[0][i] - hit[0][i];
        check(exact, String(c) + " sample-exact delta");
        auto limited = hit;
        applyXiaoFengQi(limited, rate, cv, -10);
        check(measure(limited, rate).peak <= -10 + 1.e-7, String(c) + " lower ceiling");
    }
    auto bright = signal(.5, [](double t) { return .82 * std::sin(tau * 9700 * t); });
    auto os = bright;
    put(cv, "character", "Hard");
    put(cv, "peakMatch", false);
    auto measured = applyXiaoFengQi(os, rate, cv, 0);
    double cap = std::pow(10., measured.knee / 20);
    auto raw = bright;
    for (auto &x : raw[0])
        x = cap * xiaoFengQiCurve(x / cap, "Hard");
    auto folded = band(os, 18900, .1, .4), alias = band(raw, 18900, .1, .4);
    check(folded < -57 && folded < alias - 28,
          "4x folded third harmonic " + String(folded, 1) + " dBFS vs " + String(alias, 1));
    Session session;
    session.source = session.trackRoot = dir;
    session.tracks.add(ring.name);
    auto st = object(), entry = object(), tone = object();
    put(tone, "enabled", true);
    put(tone, "high", -3);
    put(entry, "dengHuaQi", tone);
    put(entry, "xiaoFengQi", cv);
    put(entry, "hunYinQi", true);
    put(st, ring.name, entry);
    auto r = review(session, {{ring.name, ring.data}}, {}, st);
    auto &tr = r.tracks.front();
    check(enabled(tr.plan["dengHuaQi"]) && enabled(tr.plan["xiaoFengQi"]), "both stages in the active plan");
    RenderOptions opts;
    opts.destination = root.getChildFile("M5 renders");
    opts.quChuJingYinMode = "Audio";
    auto rendered = renderSession(session, r, settings, opts);
    double sr = 0;
    auto wave = readAudio(rendered.folder.getChildFile("Audio/" + tr.output + ".wav"), sr);
    auto previewed = preview(session, r, tr, settings);
    HunYinQiDesk desk(r, {});
    auto section = prepareSection(session, r, desk, settings, rate, {0, 2});
    std::vector<double> stem;
    for (auto &block : section->blocks)
        for (auto &s : block->stems)
            if (s.id == tr.name)
                stem.insert(stem.end(), s.after.front().begin(), s.after.front().end());
    check(maxDiff(previewed.after[0], wave[0]) < 1.e-6 && maxDiff(stem, wave[0]) < 1.e-6,
          "both stages match preview, Mixer and rendered PCM");
    auto eqOff = st.clone();
    auto off = eqOff[juce::Identifier(ring.name)]["dengHuaQi"];
    put(off, "enabled", false);
    auto audibleReview = review(session, {{ring.name, ring.data}}, {}, eqOff);
    auto bypassed = preview(session, audibleReview, audibleReview.tracks.front(), settings);
    check(maxDiff(previewed.after[0], bypassed.after[0]) > .001, "EQ affects samples in the shared chain");
    auto audition = processAudition(session, r, tr, settings, true, {}, 0);
    check(maxDiff(audition.sound.after[0], wave[0]) < 1.e-6 && audition.clip.reduction > 0,
          "Clipper editor AFTER matches render");
    auto manifest = rendered.folder.getChildFile("Report/report.json").loadFileAsString();
    auto html = rendered.folder.getChildFile("Report/report.html").loadFileAsString();
    check(manifest.contains("xiaoFengQiReductionDb") && manifest.contains("dengHuaQiTrimDb") &&
              manifest.contains("dengHuaQi") && html.contains("Clipper reduction") && html.contains("<li>EQ ("),
          "tone and clipper in both reports");
    auto monitor = object(), levels = object(), perSource = object();
    put(monitor, "enabled", true);
    put(levels, ring.name, -12.);
    put(monitor, "levels", levels);
    put(perSource, tr.sourceGroup, monitor);
    put(st, "dengHuaQiSource", perSource);
    auto solo = processAudition(session, r, tr, settings, false, {}, 0);
    auto attenuated = processAudition(session, r, tr, settings, false, monitor, 0);
    check(std::abs(attenuated.after.rms - solo.after.rms + 12.) < .01, "SOURCE volume changes audition");
    auto monitorReview = review(session, {{ring.name, ring.data}}, {}, st);
    auto unchanged = renderSession(session, monitorReview, settings, opts);
    check(unchanged.skipped == 1 && unchanged.written == 0, "SOURCE edit leaves render hash intact");
    auto vocalCache = cachedAnalysis(dir.getChildFile(t.name), settings.cache);
    check(vocalCache["sibilants"].size() == t.data["sibilants"].size() &&
              vocalCache["plosives"].size() == t.data["plosives"].size(),
          "event measurements survive cache reload");
    check(saveJson(stateFile(settings, session), st), "save correction state");
    auto restored = readState(settings, session);
    check((double)restored["dengHuaQiSource"].getProperty(tr.sourceGroup, {})["levels"].getProperty(ring.name, 0.) ==
              -12.,
          "SOURCE volume persists with the session");
    auto trial = restored.clone();
    auto temp = trial[juce::Identifier(ring.name)]["dengHuaQi"];
    put(temp, "tone", 42.);
    check(restored[juce::Identifier(ring.name)]["dengHuaQi"]["tone"].isVoid(), "discard isolated tone draft");
    auto sample = review(session, {{ring.name, ring.data}}, {}, restored);
    check((double)value(sample.tracks[0].plan["dengHuaQi"])["high"] == -3 &&
              value(sample.tracks[0].plan["xiaoFengQi"])["character"].toString() == "Hard",
          "SAVE restores both overrides");
    std::cout << "EQ shelf residual " << remaining << " dB; sibilance " << essLoss << " dB; plosives "
              << boomLoss << " dB; clip alias " << folded << " dBFS (" << checks << " checks)\n";
    return checks;
}
