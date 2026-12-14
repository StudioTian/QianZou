#include "core/Yamnet.h"
#include "core/Locale.h"
#include "gui/ReviewModel.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <map>
#include <numbers>
#include <random>
#include <regex>
#include <set>
#include <iostream>
#include <span>

using namespace qianzou;
namespace {
Activation referenceLayer(const Activation &x, const Yamnet::Layer &l) {
    if (l.kind == 3) {
        std::vector<float> out(l.output);
        for (int oc = 0; oc < l.output; ++oc) {
            double sum = l.bias[oc];
            for (int p = 0; p < x.rows * x.cols; ++p)
                for (int c = 0; c < x.channels; ++c)
                    sum += double(x.data[p * x.channels + c]) * l.weights[c * l.output + oc] / (x.rows * x.cols);
            out[oc] = (float)(1. / (1. + std::exp(-sum)));
        }
        return {1, 1, l.output, out};
    }
    int k = l.kind >= 2 ? 1 : 3, h = (x.rows + l.stride - 1) / l.stride, w = (x.cols + l.stride - 1) / l.stride;
    int py = std::max(0, (h - 1) * l.stride + k - x.rows) / 2,
        px = std::max(0, (w - 1) * l.stride + k - x.cols) / 2;
    Activation y{h, w, l.output, std::vector<float>(h * w * l.output)};
    for (int oc = 0; oc < l.output; ++oc)
        for (int i = 0; i < h; ++i)
            for (int j = 0; j < w; ++j) {
                double sum = l.bias[oc];
                for (int c = 0; c < l.input; ++c) {
                    if (l.kind == 1 && c != oc)
                        continue;
                    for (int a = 0; a < k; ++a)
                        for (int b = 0; b < k; ++b) {
                            int row = l.stride * i + a - py, col = l.stride * j + b - px;
                            if (row < 0 || row >= x.rows || col < 0 || col >= x.cols)
                                continue;
                            int weight = (a * k + b) * l.input + c;
                            if (l.kind != 1)
                                weight = weight * l.output + oc;
                            sum += double(x.data[(row * x.cols + col) * l.input + c]) * l.weights[weight];
                        }
                }
                y.data[(i * w + j) * l.output + oc] = (float)std::max(0., sum);
            }
    return y;
}
} // namespace
int soundTests(const File &dir) {
    int checks = 0;
    auto expect = [&](bool ok, String why) {
        if (!ok)
            throw std::runtime_error(why.toStdString());
        ++checks;
    };
    auto settings = Settings::load(dir.getChildFile("sound-profile"));
    expect(Yamnet::installed(settings)->layers.empty() && Yamnet::installed(settings)->status.contains("disabled"),
           "Missing weights leave name rules enabled");
    expect(Yamnet::patchCount(0) == 1 && Yamnet::patchCount(15600) == 1 && Yamnet::patchCount(15601) == 2 &&
               Yamnet::patchCount(23280) == 2 && Yamnet::patchCount(23281) == 3,
           "96 frame, 48 frame hop patch framing");
    std::vector<float> wave(23280);
    for (size_t i = 0; i < wave.size(); ++i)
        wave[i] = (float)(.5 * std::sin(2 * std::numbers::pi * (i < 7680 ? 1000. : 2000.) * i / 16000));
    auto patch = Yamnet::frontend(wave), following = Yamnet::frontend(wave, 1);
    auto peakBin = [](const Activation &a) {
        return std::max_element(a.data.begin(), a.data.begin() + 64) - a.data.begin();
    };
    auto mel = [](double hz) { return 1127. * std::log1p(hz / 700.); };
    auto bin = [&](double hz) {
        return (int)std::round((mel(hz) - mel(125.)) / (mel(7500.) - mel(125.)) * 65 - 1);
    };
    expect(patch.rows == 96 && patch.cols == 64 && std::abs(peakBin(patch) - bin(1000)) <= 1 &&
               std::abs(peakBin(following) - bin(2000)) <= 1,
           "sine mel peak in successive patches");
    expect(std::equal(following.data.begin(), following.data.begin() + 48 * 64, patch.data.begin() + 48 * 64),
           "overlap has identical features");
    double magnitude = 0;
    int b = (int)peakBin(patch);
    for (int k = 1; k <= 256; ++k) {
        double pos = (mel(k * 16000. / 512) - mel(125.)) / (mel(7500.) - mel(125.)) * 65 - 1;
        if (std::abs(pos - b) >= 1.)
            continue;
        std::complex<double> dft{};
        for (int n = 0; n < 400; ++n)
            dft += double(wave[n]) * (.5 - .5 * std::cos(2 * std::numbers::pi * n / 400)) *
                   std::polar(1., -2 * std::numbers::pi * k * n / 512);
        magnitude += std::abs(dft) * (1. - std::abs(pos - b));
    }
    expect(std::abs(patch.data[b] - std::log(magnitude + .001)) < 1.e-5,
           "unnormalised magnitude and mel triangles");
    expect(std::abs(Yamnet::frontend({}).data[0] - std::log(.001)) < 1.e-6, "short audio zero padding");
    auto file = dir.getChildFile("random-yamnet.bin");
    Yamnet generated;
    {
        auto out = file.createOutputStream();
        expect(out != nullptr, "open test weights");
        out->write("QZYAM001", 8);
        out->writeInt(521);
        out->writeInt(28);
        StringArray labels{"Snare drum", "Singing", "Piano"};
        for (int i = labels.size(); i < 521; ++i)
            labels.add("Test class " + String(i));
        for (auto &label : labels) {
            out->writeInt(label.length());
            out->write(label.toRawUTF8(), label.length());
        }
        std::mt19937 rng(1731);
        std::uniform_real_distribution<float> dist(-.3f, .4f);
        int ci = 1;
        for (int i = 0; i < 28; ++i) {
            int stage = (i + 1) / 2,
                kind = i == 27  ? 3
                       : i == 0 ? 0
                       : i % 2  ? 1
                                : 2,
                co = kind == 1 ? ci
                     : i == 27 ? 521
                               : 2 + stage % 3;
            int stride = i == 0 || (kind == 1 && (stage == 2 || stage == 4 || stage == 6 || stage == 12)) ? 2 : 1;
            Yamnet::Layer layer{kind, ci, co, stride};
            for (int field : {kind, ci, co, stride})
                out->writeInt(field);
            int count = kind == 1 ? 9 * ci : ci * co * (i ? 1 : 9);
            for (int k = 0; k < count; ++k) {
                float w = dist(rng);
                layer.weights.push_back(w);
                out->writeFloat(w);
            }
            for (int k = 0; k < co; ++k) {
                float bias = .13f + dist(rng);
                layer.bias.push_back(bias);
                out->writeFloat(bias);
            }
            generated.layers.push_back(std::move(layer));
            ci = co;
        }
    }
    auto model = Yamnet::read(file, false);
    expect(model.classes.size() == 521 && model.layers.size() == 28, "synthetic weight file");
    expect(Yamnet::read(file).layers.empty(), "installed model must have official shape");
    Activation ref = patch;
    int layer = 0;
    auto scores = model.predict(patch, [&](const Activation &actual) {
        if (layer == 27) {
            double error = 0;
            for (int c = 0; c < ref.channels; ++c) {
                double sum = 0;
                int count = ref.rows * ref.cols;
                for (int j = 0; j < count; ++j)
                    sum += ref.data[j * ref.channels + c];
                error = std::max(error, std::abs(actual.data[c] - sum / count));
            }
            expect(error < 1.e-5, "global mean pooling parity");
            ++layer;
            return;
        }
        ref = referenceLayer(ref, generated.layers[layer < 27 ? layer : 27]);
        ++layer;
        expect(ref.rows == actual.rows && ref.cols == actual.cols && ref.channels == actual.channels,
               "layer shape");
        double error = 0;
        for (size_t n = 0; n < ref.data.size(); ++n)
            error = std::max(error, std::abs(double(ref.data[n]) - actual.data[n]));
        expect(error < 1.e-5, "numeric parity at YAMNet layer " + String(layer));
    });
    expect(layer == 29 && scores.size() == ref.data.size() &&
               std::equal(scores.begin(), scores.end(), ref.data.begin(),
                          [](auto a, auto b) { return std::abs(a - b) < 1.e-5f; }),
           "all MobileNet layers and 521-head algorithm exercised");
    auto sourceFile = dir.getChildFile("model-test.wav");
    {
        std::unique_ptr<juce::OutputStream> out = sourceFile.createOutputStream();
        const auto options =
            juce::AudioFormatWriterOptions{}.withSampleRate(16000).withNumChannels(1).withBitsPerSample(16);
        auto writer = juce::WavAudioFormat{}.createWriterFor(out, options);
        juce::AudioBuffer<float> buffer(1, (int)wave.size());
        buffer.copyFrom(0, 0, wave.data(), (int)wave.size());
        expect(writer && writer->writeFromAudioSampleBuffer(buffer, 0, (int)wave.size()),
               "audio inference fixture");
    }
    auto votes = soundAnalysis(sourceFile, settings.cache, model, {});
    expect(votes.size() > 0, "analysis produces sound suggestions");
    auto cached = soundAnalysis(sourceFile, settings.cache, model, [] { return true; });
    expect(juce::JSON::toString(votes) == juce::JSON::toString(cached), "cached scores avoid inference");
    model.fingerprint += "changed";
    expect(soundAnalysis(sourceFile, settings.cache, model, [] { return true; }).isVoid(),
           "changed model invalidates cache");
    {
        auto installed = settings.home.getChildFile("models/yamnet.bin");
        expect(installed.getParentDirectory().createDirectory().wasOk(), "create model fixture directory");
        auto out = installed.createOutputStream();
        expect(out != nullptr, "create installed model fixture");
        out->write("QZYAM001", 8);
        out->writeInt(521);
        out->writeInt(28);
        for (auto label : model.classes) {
            out->writeInt(label.length());
            out->write(label.toRawUTF8(), label.length());
        }
        constexpr int widths[]{32, 64, 128, 128, 256, 256, 512, 512, 512, 512, 512, 512, 1024, 1024};
        int channels = 1;
        for (int i = 0; i < 28; ++i) {
            auto &layer = model.layers[i];
            int count = layer.kind == 3 ? 521 : layer.kind == 1 ? channels : widths[(i + 1) / 2];
            for (auto field : {layer.kind, channels, count, layer.stride}) out->writeInt(field);
            int weights = layer.kind == 1 ? 9 * channels : (i ? 1 : 9) * channels * count;
            juce::MemoryBlock zeros(sizeof(float) * (weights + count), true);
            out->write(zeros.getData(), zeros.getSize());
            channels = count;
        }
        out.reset();
        expect(Yamnet::installed(settings)->layers.size() == 28, "installed fixture matches model dimensions");
        auto archive = dir.getChildFile("manual-analyze.zip");
        juce::ZipFile::Builder zip;
        zip.addFile(sourceFile, 1, "One.wav");
        zip.addFile(sourceFile, 1, "Two.wav");
        auto compressed = archive.createOutputStream();
        expect(compressed && zip.writeToStream(*compressed, nullptr), "create manual Analyze fixture");
        compressed.reset();
        auto opened = ui::openCached(Session{archive, true}, settings);
        expect(opened.pending == 2 && !opened.session.trackRoot.exists(),
               "installed classifier does not extract audio when opening a session");
        AnalysisJob job(opened.session, settings, {});
        while (!job.progress().done) juce::Thread::sleep(10);
        expect(job.progress().error.isEmpty(), "Analyze failed: " + job.progress().error);
        auto warm = ui::openCached(opened.session, settings);
        for (String name : {"One.wav", "Two.wav"}) {
            expect(job.measurements.count(name) && job.measurements.at(name)["heard"].size() > 0,
                   "Analyze did not measure and classify " + name);
            expect(warm.data.count(name) && juce::JSON::toString(warm.data.at(name)["heard"]) ==
                                               juce::JSON::toString(job.measurements.at(name)["heard"]),
                   "Reopening analyzed archive did not recall classifier votes for " + name);
        }
        expect(warm.pending == 0, "Reopening analyzed archive left " + String(warm.pending) +
                                  " tracks pending after recalling both sets of votes. " + warm.session.error);
        auto soundFile = settings.cache.getChildFile("analysis").getChildFile(
            fileId(opened.session.trackRoot.getChildFile("One.wav")) + ".sound.json");
        expect(soundFile.deleteFile() && ui::openCached(opened.session, settings).pending == 1 && !soundFile.exists(),
               "a missing classification cache waits for Analyze even with cached measurements");
    }
    auto heard = [](std::initializer_list<const char *> labels, std::initializer_list<float> values) {
        StringArray names;
        for (auto s : labels)
            names.add(s);
        return heardTypes(names, std::span(values.begin(), values.size()));
    };
    auto single = heard({"Snare drum"}, {.93f}), ambiguous = heard({"Piano", "Electric guitar"}, {.56f, .53f});
    auto mix = heard({"Music", "Singing", "Snare drum", "Piano"}, {.96f, .7f, .62f, .7f});
    auto kit = heard({"Drum kit", "Snare drum", "Hi-hat"}, {.8f, .75f, .62f});
    expect(mix[0]["type"].toString() == "Mix" && kit[0]["type"].toString() == "Drum Stem", "mix and kit rules");
    auto session = Session{};
    std::map<String, var> data;
    for (auto [name, heard] : {std::pair{"Audio 05.wav", ambiguous},
                               {"Kick In.wav", single},
                               {"Audio 06.wav", heard({"Singing"}, {.89f})},
                               {"Audio 07.wav", heard({"Singing"}, {.87f})},
                               {"SN Top.wav", single}}) {
        auto d = object();
        put(d, "heard", heard);
        put(d, "samples", 48000);
        put(d, "rate", 48000);
        put(d, "channels", 1);
        put(d, "pcmHash", name);
        put(d, "gap", -88.);
        put(d, "activity", 30.);
        put(d, "rms", -20.);
        put(d, "samplePeak", -3.);
        data[name] = d;
        session.tracks.add(name);
    }
    auto reviewed = review(session, data, {}, {});
    int leads = 0, backing = 0;
    for (auto &t : reviewed.tracks) {
        auto has = [&](String warn) {
            return std::any_of(t.warnings.begin(), t.warnings.end(), [&](auto &w) { return w.name == warn; });
        };
        if (t.name == "Audio 05.wav")
            expect(t.classification.type == findType("Piano") && t.classification.confidence < .75,
                   "uncertain type");
        if (t.name == "Kick In.wav")
            expect(t.classification.type == findType("Kick") && has("Type"), "name wins conflict");
        if (t.name == "SN Top.wav")
            expect(t.classification.version == "Top" && has("Sample?"), "isolated mic asks about samples");
        leads += t.classification.type == findType("Lead vocal");
        backing += t.classification.type == findType("Backing vocals");
    }
    expect(leads == 1 && backing == 1, "single lead by sound");
    Review mics;
    for (String name : {"ElecGtr1DI.wav", "ElecGtr1.wav"}) {
        Track t;
        t.name = name;
        t.data = object();
        put(t.data, "heard", heard({"Electric guitar"}, {.9f}));
        juce::Array<var> env;
        for (int n = 0; n < 20; ++n)
            env.add(n % 3 ? -56. : -16.);
        put(t.data, "vocalLevels", env);
        t.classification = classify(name);
        mics.tracks.push_back(std::move(t));
    }
    applySoundTypes(mics, {});
    expect(mics.tracks.back().classification.version == "Amp", "complementary mic by matching envelopes");
    Review pair;
    for (int n = 0; n < 2; ++n) {
        auto t = mics.tracks[n];
        t.name = n ? "Kick Out.wav" : "Kick In.wav";
        t.classification = classify(t.name);
        t.data = t.data.clone();
        juce::Array<var> band;
        for (int bin = 0; bin < 65; ++bin)
            band.add(bin < 6 ? -20. : n ? -24. : -66.);
        put(t.data, "spectrum", band);
        put(t.data, "binHz", 100.);
        put(t.data, "heard", heard({"Bass drum"}, {.95f}));
        pair.tracks.push_back(t);
    }
    applySoundTypes(pair, {});
    expect(pair.tracks[0].classification.version == "In" && pair.tracks[0].heardVersion == "Out",
           "named version remains, contrary spectrum offered");
    Review chosen;
    auto hand = object(), entry = object();
    put(entry, "type", "Kick");
    put(entry, "version", "In");
    put(hand, pair.tracks[0].name, entry);
    for (auto t : pair.tracks) {
        t.heardVersion.clear();
        t.warnings.clear();
        chosen.tracks.push_back(t);
    }
    applySoundTypes(chosen, hand);
    expect(chosen.tracks[0].heardVersion.isEmpty(), "hand version settles conflict");
    Review singleDrum;
    Track drum;
    drum.name = "Audio 08.wav";
    drum.classification = classify(drum.name);
    drum.data = object();
    put(drum.data, "heard", heard({"Hi-hat"}, {.95f}));
    singleDrum.tracks.push_back(drum);
    applySoundTypes(singleDrum, {});
    expect(singleDrum.tracks[0].classification.type == findType("Drum Stem"), "sole drum stem");
    settings.language = "zh-Hant";
    settings.theme = "Air";
    settings.familyColours["Bass"] = "c33142";
    expect(settings.save(), "save theme and language");
    auto again = Settings::load(settings.home);
    expect(again.theme == "Air" && again.language == "zh-Hant" && again.familyColours == settings.familyColours,
           "preference round-trip");
    expect(resolveLanguage("auto", "es-MX") == "es" && resolveLanguage("auto", "zh-TW") == "zh-Hant" &&
               resolveLanguage("en", "es") == "en",
           "Windows language selection");
    setLanguage("es");
    expect(displayText("Align") == "Alinear" && displayText("ALIGN") == "ALINEAR" &&
               displayText("Render") == "Renderizar" && displayText("AFTER") == "DESPUÉS"_js &&
               displayText("after") == "después"_js, "toolbar, column, card and transport casing");
    expect(displayText("Kick · In"_js).endsWith("Interior") && displayText("Kick · Out"_js).endsWith("Exterior") &&
               juce::translate("Meter input", "IN") == "Ent." && juce::translate("Meter output", "OUT") == "Sal.",
           "Spanish meter and microphone labels");
    expect(displayText("Dynamics") == "Dinámica"_js && displayText("✓ Bleed/Noise"_js) == "✓ Filtración/ruido"_js,
           "Spanish warning chips, including the plan tick");
    expect(displayText("44.1 kHz") == "44,1 kHz" && TRANS("Theme") == "Tema", "Spanish number format");
    expect(displayHtml("<p>Track 44.1 kHz</p><h2>Bass</h2>", {"Bass"}) == "<p>Pista 44,1 kHz</p><h2>Bass</h2>",
           "HTML preserves track names");
    expect(displayHtml("<th>Track</th><td>44.1 kHz</td><h2>Bass</h2>", {"Bass"}) ==
               "<th>Pista</th><td>44,1 kHz</td><h2>Bass</h2>", "HTML preserves track names and formats measurements");
    expect(displayText("from name: 'kick'") == "por el nombre: 'kick'", "preserve the musician's spelling");
    expect(displayText("Correlation 0.24 to 0.85, summed band 2.10 dB over 8 attack windows.")
               .contains("0,85, suma en la banda"),
           "localized alignment figures");
    setLanguage("zh-Hant");
    expect(displayText("Kick · In"_js).endsWith("內側"_js) && displayText("Kick · Out"_js).endsWith("外側"_js) &&
               juce::translate("Meter input", "IN") == "輸入"_js && juce::translate("Meter output", "OUT") == "輸出"_js,
           "Traditional Chinese meter and microphone labels");
    expect(displayText("Dynamics") == "動態"_js && displayText("✓ Bleed/Noise"_js) == "✓ 串音／噪音"_js,
           "Traditional Chinese warning chips, including the plan tick");
    expect(TRANS("Theme") == "主題"_js && displayText("44.1 kHz") == "44.1 kHz", "Traditional Chinese locale");
    for (String locale : {"es", "zh-Hant"}) {
        setLanguage(locale);
        const String unknown = "Cannot save Analysis after 1.5 seconds for Track";
        expect(displayText(unknown) == unknown &&
                   displayHtml("<p>" + unknown + "</p>", {"Track"}) == "<p>" + unknown + "</p>",
               "An uncatalogued sentence stays intact in the UI and report");
        const String filename = "Save {0} · Analysis 1.5.wav"_js;
        const auto error = locale == "es" ? "No se pudo guardar la caché de análisis"_js : "無法儲存分析快取"_js;
        expect(displayMessage("{0} · {1}"_js, {displayText("Cannot save analysis cache"), filename}) ==
                   error + " · "_js + filename, "Cache warning translates only the complete message and preserves the filename");
        expect(displayMessage("Could not save {0}", {filename}).endsWith(filename),
               "Placeholder characters in the filename are literal");
    }
    setLanguage("en");
    auto source = File(QIANZOU_SOURCE_DIR);
    expect(source.isDirectory(), "UI translation source inventory");
    // Warning names stay canonical in the model until their chips are drawn. Include both
    // literal warning constructors and NEEDS_TRANS markers for names selected from tables.
    std::regex token(R"pat((?:\b(?:NEEDS_)?TRANS\s*\(\s*|\baddWarning\s*\(\s*|\bwarnings\.(?:push_back|emplace_back)\s*\(\s*\{?\s*)"([^"]+)")pat");
    std::set<std::string> keys;
    for (auto f : source.findChildFiles(File::findFiles, true, "*.cpp;*.h")) {
        auto s = f.loadFileAsString().toStdString();
        for (std::sregex_iterator i(s.begin(), s.end(), token), last; i != last; ++i)
            keys.insert((*i)[1].str());
    }
    expect(keys.size() >= 8, "translation lookup inventory");
    expect(keys.contains("Dynamics") && keys.contains("Bleed/Noise") && keys.contains("Sibilance"),
           "direct, analysis and spectral warning producers are covered");
    for (auto &k : keys)
        expect(hasTranslation("es", String::fromUTF8(k.c_str())) &&
                   hasTranslation("zh-Hant", String::fromUTF8(k.c_str())),
               "missing translation: " + String(k));
    std::cout << "YAMNet frontend, layer parity, type decisions and locale: " << checks << " checks passed\n";
    return checks;
}
