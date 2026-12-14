#include "XiaoGuoQiChuanJie.h"
#include "Platform.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <numbers>
#include <optional>
#include <set>
#if !JUCE_WINDOWS
#include <unistd.h>
#endif
namespace qianzou {
namespace {
struct Link {
    juce::NamedPipe pipe;
    juce::ChildProcess child;
    explicit Link(String helper) {
        auto exe = File::getSpecialLocation(File::currentExecutableFile).getSiblingFile(
            executableName(helper));
        if (!exe.existsAsFile())
            throw std::runtime_error(("Missing plugin helper: " + exe.getFullPathName()).toStdString());
#if !JUCE_WINDOWS
        if (access(exe.getFullPathName().toRawUTF8(), X_OK) != 0)
            throw std::runtime_error(("Plugin helper is not executable: " + exe.getFullPathName()).toStdString());
#endif
        String name = "QianZou-" + juce::Uuid().toString();
        if (!pipe.createNewPipe(name, true) || !child.start(StringArray{exe.getFullPathName(), name}, 0))
            throw std::runtime_error(("Cannot start " + helper).toStdString());
        try {
            if (wire::read(pipe, 8000).command != wire::ready)
                throw std::runtime_error("Unexpected startup reply");
        } catch (const std::exception& error) {
            if (child.isRunning()) child.kill();
            throw std::runtime_error((helper + " failed during startup: " + String::fromUTF8(error.what())).toStdString());
        }
    }
    ~Link() {
        if (child.isRunning()) {
            try {
                wire::send(pipe, wire::quit, nullptr, 0, 150);
            } catch (...) {
            }
            if (!child.waitForProcessToFinish(600))
                child.kill();
        }
        pipe.close();
    }
    wire::Packet receive(int wait) {
        auto p = wire::read(pipe, wait);
        if (p.command == wire::failure)
            throw std::runtime_error(wire::decode(p).toString().toStdString());
        if (p.command != wire::reply)
            throw std::runtime_error("Unexpected plugin reply");
        return p;
    }
    var request(wire::Command c, const var &v, int wait = 8000) {
        wire::json(pipe, c, v, wait);
        return wire::decode(receive(wait));
    }
};
File catalogueFile(const Settings &s) { return s.home.getChildFile("plugins.json"); }
File libraryFile(const Settings &s, String name) {
    return s.home.getChildFile("chains").getChildFile(safeName(name) + ".json");
}
File pluginModule(const File& bundle) {
    if (!bundle.isDirectory())
        return bundle;
#if JUCE_MAC
    auto directory = bundle.getChildFile("Contents/MacOS");
    auto executable = directory.getChildFile(bundle.getFileNameWithoutExtension());
    if (executable.existsAsFile()) return executable;
    auto modules = directory.findChildFiles(File::findFiles, false);
#elif JUCE_LINUX
    auto modules = bundle.getChildFile("Contents").findChildFiles(File::findFiles, true, "*.so");
#else
    auto modules = bundle.findChildFiles(File::findFiles, true, "*.vst3");
#endif
    return modules.isEmpty() ? bundle : modules[0];
}
} // namespace
class XiaoGuoQiChuanJieHost::Connection : public Link {
  public:
    Connection() : Link("qianzou_pluginhost") {}
};
XiaoGuoQiChuanJieHost::XiaoGuoQiChuanJieHost(const var &chain, double sr, int n, bool live) : link(std::make_unique<Connection>()), channels(n) {
    auto r = object();
    put(r, "chain", chain);
    put(r, "rate", sr);
    put(r, "channels", n);
    put(r, "live", live);
    latency = link->request(wire::load, r, 20000)["latency"];
}
XiaoGuoQiChuanJieHost::~XiaoGuoQiChuanJieHost() = default;
var XiaoGuoQiChuanJieHost::configure(const var &c) {
    auto r = link->request(wire::settings, c);
    latency = r["latency"];
    return r;
}
var XiaoGuoQiChuanJieHost::state() { return link->request(wire::state, {}); }
var XiaoGuoQiChuanJieHost::health() { return link->request(wire::health, {}); }
void XiaoGuoQiChuanJieHost::editor(int i) { link->request(wire::editor, i); }
void XiaoGuoQiChuanJieHost::listen(const Audio &source) {
    if (source.empty() || source[0].empty())
        throw std::runtime_error("Empty listening section");
    std::vector<float> samples;
    for (int c = 0; c < channels; ++c) {
        auto &x = source[std::min(c, (int)source.size() - 1)];
        std::transform(x.begin(), x.end(), std::back_inserter(samples),
                       [](double y) { return static_cast<float>(y); });
    }
    wire::send(link->pipe, wire::audition, samples.data(), samples.size() * sizeof(float), 5000);
    link->receive(10000);
}
void XiaoGuoQiChuanJieHost::stop() { link->request(wire::stop, {}); }
void XiaoGuoQiChuanJieHost::block(float *data) {
    size_t size = wire::frames * channels * sizeof(float);
    wire::send(link->pipe, wire::audio, data, size, 2500);
    auto p = link->receive(2500);
    if (p.bytes.getSize() != size)
        throw std::runtime_error("Incomplete audio from plugin host");
    std::memcpy(data, p.bytes.getData(), size);
}
String xiaoGuoQiChuanJieSignature(const var &chain) {
    String key;
    for (int i = 0; i < chain["plugins"].size(); ++i) {
        auto xml = juce::parseXML(chain["plugins"][i]["description"].toString());
        if (!xml)
            continue;
        auto path = xml->getStringAttribute("file");
        if (!File::isAbsolutePath(path))
            continue;
        auto binary = pluginModule(File(path));
        key += "|" + String(binary.getSize()) + "/" + String(binary.getLastModificationTime().toMilliseconds());
    }
    return key;
}
var pluginCatalogue(const Settings &s) {
    auto v = juce::JSON::parse(catalogueFile(s));
    return v.isObject() ? v : object();
}
var scanVst(const File &f, const Settings &s, bool retry, const char *helper) {
    if (!f.getFileName().endsWithIgnoreCase(".vst3") || !f.exists())
        throw std::runtime_error("Select an existing VST3 bundle");
    auto key = f.getFullPathName();
    auto saved = pluginCatalogue(s).getProperty(key, {});
    auto file = pluginModule(f);
    auto stamp = file.getLastModificationTime().toMilliseconds();
    if (!retry && (saved["entries"].isArray() || (bool)saved["blacklisted"]) &&
        saved["mtime"] == var(stamp) && saved["bytes"] == var(file.getSize()))
        return saved;
    auto record = object();
    put(record, "path", key);
    put(record, "mtime", stamp);
    put(record, "bytes", file.getSize());
    try {
        Link probe(helper);
        try {
            auto entries = probe.request(wire::scan, key, 18000);
            put(record, "entries", entries);
            if (!entries.size())
                put(record, "error", "No audio effects found");
        } catch (const std::exception &e) {
            String msg = String::fromUTF8(e.what());
            put(record, "blacklisted", !probe.child.isRunning() || msg.contains("timed out"));
            put(record, "error", msg);
        }
    } catch (const std::exception &e) {
        put(record, "error", String::fromUTF8(e.what()));
    }
    juce::InterProcessLock lock("QianZou-plugins-" + fileId(s.home));
    if (!lock.enter(3000))
        throw std::runtime_error("Plugin catalogue is busy");
    auto all = pluginCatalogue(s);
    put(all, key, record);
    if (!saveJson(catalogueFile(s), all))
        throw std::runtime_error("Cannot save plugin catalogue");
    return record;
}
std::vector<File> vstBundles(const var &folders) {
    std::set<File> files;
    std::function<void(File)> visit = [&](File f) {
        if (f.isSymbolicLink())
            return;
        if (f.getFileName().endsWithIgnoreCase(".vst3"))
            files.insert(f);
        else if (f.isDirectory())
            for (auto child : f.findChildFiles(File::findFilesAndDirectories, false))
                visit(child);
    };
    for (int i = 0; i < folders.size(); ++i) {
        auto path = folders[i].toString();
        if (File::isAbsolutePath(path))
            visit(File(path));
    }
    return {files.begin(), files.end()};
}
var xiaoGuoQiChuanJieDefaults() {
    auto c = object();
    put(c, "name", "None");
    put(c, "enabled", false);
    put(c, "offered", true);
    put(c, "mix", 100.);
    put(c, "gainIn", 0.);
    put(c, "inputMode", "Auto drum hits");
    put(c, "inputDb", -18.);
    put(c, "plugins", juce::Array<var>{});
    return c;
}
StringArray xiaoGuoQiChuanJieNames(const Settings &s) {
    StringArray names;
    for (auto f : s.home.getChildFile("chains").findChildFiles(File::findFiles, false, "*.json"))
        names.add(f.getFileNameWithoutExtension());
    names.sort(true);
    return names;
}
var readXiaoGuoQiChuanJie(const Settings &s, String name) {
    auto v = juce::JSON::parse(libraryFile(s, name));
    return v.isObject() ? v : xiaoGuoQiChuanJieDefaults();
}
bool storeXiaoGuoQiChuanJie(const Settings &s, String name, const var &chain) {
    if (name.trim().isEmpty() || safeName(name) != name || name == "None")
        return false;
    return saveJson(libraryFile(s, name), chain);
}
void resolveChains(var &state, const Settings &s) {
    if (!state.isObject())
        state = object();
    auto list = object();
    for (auto n : xiaoGuoQiChuanJieNames(s))
        put(list, n, readXiaoGuoQiChuanJie(s, n));
    overlayProperties(list, state["portableChains"]);
    put(state, "xiaoGuoQiChuanJieLibrary", list);
}
double xiaoGuoQiChuanJieTailSeconds(const var &chain) {
    return chain["enabled"] && chain["plugins"].size() ? std::clamp((double)chain["tail"], 0., 20.) : 0.;
}
double xiaoGuoQiChuanJieInputTrim(const Audio &a, const var &chain) {
    auto mode = chain["inputMode"].toString();
    bool hits = mode == "By hits" || (mode == "Auto drum hits" && (bool)chain["drum"]);
    if (!hits && mode != "Custom RMS")
        return 0.;
    double peak = 0, power = 0;
    size_t active = 0;
    std::vector<double> blocks;
    for (const auto &lane : a) {
        double block = 0;
        for (size_t i = 0; i < lane.size(); ++i) {
            double x = lane[i] * lane[i];
            peak = std::max(peak, x);
            block = std::max(block, x);
            if (x > 1.e-8) {
                power += x;
                ++active;
            }
            if (i % 256 == 255 || i + 1 == lane.size()) {
                if (block > 1.e-8)
                    blocks.push_back(block);
                block = 0;
            }
        }
    }
    if (!active)
        return 0.;
    if (hits && !blocks.empty()) {
        size_t n = blocks.size() * 9 / 10;
        std::nth_element(blocks.begin(), blocks.begin() + n, blocks.end());
        peak = blocks[n];
    }
    return std::clamp((double)chain.getProperty("inputDb", -18.) - powerDb(hits ? peak : power / active), -36.,
                      30.);
}
XiaoGuoQiChuanJieResult processXiaoGuoQiChuanJie(Audio &a, double rate, const var &chain, const Cancel &cancel) {
    XiaoGuoQiChuanJieResult r;
    if (a.empty() || a[0].empty() || !chain["enabled"] || !chain["plugins"].size())
        return r;
    const auto inputFrames = a.front().size();
    try {
        int nc = (int)a.size();
        if (nc > 2)
            throw std::runtime_error("FX supports mono and stereo");
        if(hasBaoHeQi(chain)) return processBuiltinRack(a,rate,chain,cancel);
        auto setup = chain.clone();
        put(setup, "referenceTrim", xiaoGuoQiChuanJieInputTrim(a, chain));
        XiaoGuoQiChuanJieHost host(setup, rate, nc);
        r.latency = host.latency;
        size_t n = inputFrames + (size_t)std::llround(rate * xiaoGuoQiChuanJieTailSeconds(chain));
        for (auto &channel : a) {
            channel.reserve(n);
            channel.resize(n);
        }
        double inPower = 0, outPower = 0;
        std::array<float, wire::frames * 2> samples{};
        for (size_t pos = 0; pos < n + r.latency; pos += wire::frames) {
            if (cancel && cancel())
                throw std::runtime_error("Cancelled");
            for (int c = 0; c < nc; ++c)
                for (int i = 0; i < wire::frames; ++i) {
                    auto x = pos + i < inputFrames ? a[c][pos + i] : 0.;
                    samples[c * wire::frames + i] = (float)x;
                    inPower += x * x;
                }
            host.block(samples.data());
            for (int c = 0; c < nc; ++c)
                for (int i = 0; i < wire::frames; ++i)
                    if (pos + i >= (size_t)r.latency && pos + i - r.latency < n) {
                        double y = samples[c * wire::frames + i];
                        if (!std::isfinite(y))
                            throw std::runtime_error("Non-finite plugin output");
                        a[c][pos + i - r.latency] = y;
                        outPower += y * y;
                    }
        }
        auto status = host.health();
        auto silent = status["silent"].toString();
        r.notice = status["restore"].toString();
        if (silent.isNotEmpty())
            r.notice = silent;
        else if (inPower > 1e-10 && outPower < inPower * 1.e-14)
            r.notice = "No sound from " + chain["name"].toString() + ". Check licence, bypass and output level.";
    } catch (const std::exception &e) {
        if (cancel && cancel())
            throw;
        for (auto &ch : a) {
            ch.resize(inputFrames);
            std::fill(ch.begin(), ch.end(), 0.);
        }
        r.notice = chain["name"].toString() + " silenced: " + String::fromUTF8(e.what());
    }
    return r;
}
BaoHeTianMiDianReading baoHeTianMiDian(const var &chain, const Audio &track, double rate, const Cancel &cancel) {
    BaoHeTianMiDianReading r;
    if (!chain["plugins"].size() || track.empty() || track.front().empty()) {
        r.kind = "Choose a chain and track";
        return r;
    }
    auto probe = chain.clone();
    put(probe, "enabled", true);
    put(probe, "mix", 100.);
    put(probe, "gainIn", 0.);
    put(probe, "tail", 0.);
    double peak = 0;
    for (auto &c : track)
        for (double x : c)
            peak = std::max(peak, std::abs(x));
    peak = std::clamp(peak * std::pow(10., xiaoGuoQiChuanJieInputTrim(track, chain) / 20.), .001, 2.);
    put(probe, "inputMode", "Track level");
    // Whole cycles separate harmonics from slow gain changes and modulation sidebands.
    int n = std::max(256, (int)(rate * .08)), cycles = std::max(4, (int)std::round(691 * n / rate));
    auto readTone = [&](const std::vector<double> &x, int offset, int count, int harmonic) {
        double cs = 0, sn = 0;
        for (int i = 0; i < count; ++i) {
            double angle = 2 * std::numbers::pi * cycles * harmonic * i / n;
            cs += x[offset + i] * std::cos(angle);
            sn += x[offset + i] * std::sin(angle);
        }
        return 2 * (cs * cs + sn * sn) / (count * count);
    };
    for (double d = -48; d <= 24; d += 3)
        r.drive.push_back(d);
    const int segment = 4 * n;
    Audio stimulus(1, std::vector<double>(segment * r.drive.size()));
    for (size_t k = 0; k < r.drive.size(); ++k)
        for (int i = 0; i < 3 * n; ++i) {
            double level = peak * std::pow(10., r.drive[k] / 20.);
            stimulus[0][k * segment + i] =
                level * (i < n ? .25 : 1.) * std::sin(2 * std::numbers::pi * cycles * i / n);
        }
    auto run = [&](const var &cfg, Audio &audio) {
        auto status = processXiaoGuoQiChuanJie(audio, rate, cfg, cancel);
        if (status.notice.isNotEmpty()) {
            r.kind = status.notice;
            return false;
        }
        return true;
    };
    int lastColour = -1, firstMemory = INT_MAX;
    StringArray colouring, changes;
    for (int j = 0; j < probe["plugins"].size(); ++j) {
        if (probe["plugins"][j]["bypass"])
            continue;
        auto one = probe.clone();
        for (int i = 0; i < one["plugins"].size(); ++i) {
            auto slot = one["plugins"][i];
            put(slot, "bypass", i != j);
        }
        auto name = one["plugins"][j]["name"].toString();
        Audio sample(1,
                     std::vector<double>(stimulus[0].begin() + segment * 18, stimulus[0].begin() + segment * 19));
        if (!run(one, sample))
            return r;
        auto &x = sample[0];
        double fundamental = readTone(x, 2 * n, n, 1), harmonics = 0, power = 0, tail = 0;
        for (int h = 2; h <= 7; ++h)
            harmonics += readTone(x, 2 * n, n, h);
        for (int i = 0; i < n; ++i) {
            power += x[2 * n + i] * x[2 * n + i] / n;
            tail += x[3 * n + i] * x[3 * n + i] / n;
        }
        bool coloured = harmonics > fundamental * .00001;
        bool memory = tail > power * .015 || std::max(0., power - fundamental - harmonics) > power * .12;
        if (coloured) {
            lastColour = j;
            colouring.add(name);
        }
        if (memory) {
            firstMemory = std::min(firstMemory, j);
            changes.add(name);
        }
    }
    auto suffix = probe.clone();
    if (lastColour >= 0)
        for (int i = lastColour + 1; i < suffix["plugins"].size(); ++i) {
            auto e = suffix["plugins"][i];
            put(e, "bypass", true);
        }
    if (!run(suffix, stimulus))
        return r;
    bool coloured = false, pressed = false;
    double firstSlope = 0;
    std::optional<double> lossProposal;
    auto &x = stimulus[0];
    for (size_t k = 0; k < r.drive.size(); ++k) {
        int from = (int)k * segment + 2 * n;
        double fundamental = readTone(x, from, n, 1), harm = 0, power = 0;
        for (int h = 2; h <= 7; ++h)
            harm += readTone(x, from, n, h);
        for (int i = 0; i < n; ++i)
            power += x[from + i] * x[from + i] / n;
        double thd = 100 * std::sqrt(harm / std::max(1.e-20, fundamental)), slope = powerDb(power) - r.drive[k];
        if (!k)
            firstSlope = slope;
        double loss = std::max(0., firstSlope - slope);
        r.distortion.push_back(thd);
        r.crestLoss.push_back(loss);
        if (!coloured && thd >= (double)chain.getProperty("baoHeTianMiDianThd", 1.5)) {
            coloured = true;
            r.proposal = r.drive[k];
        }
        if (!lossProposal && loss >= (double)chain.getProperty("baoHeTianMiDianLoss", 1.2))
            lossProposal = r.drive[k];
        pressed |= loss > 1.;
    }
    r.available = coloured && firstMemory >= lastColour;
    if (chain["baoHeTianMiDianMode"].toString() == "Peak reduction") {
        r.available &= lossProposal.has_value();
        r.proposal = lossProposal.value_or(0.);
    }
    r.kind = coloured  ? (pressed ? "Harmonic colour and peak reduction" : "Harmonic colour")
             : pressed ? "Dynamics: set by ear"
                       : "Linear response";
    if (firstMemory < lastColour)
        r.kind = "Time-varying effect precedes the saturator";
    if (!colouring.isEmpty())
        r.kind += "  ·  "_js + colouring.joinIntoString(", ");
    if (!changes.isEmpty())
        r.kind += "  ·  Memory: "_js + changes.joinIntoString(", ");
    const int bands = 25, span = std::max(1024, (int)(rate * .12));
    Audio sweep(1, std::vector<double>(bands * span));
    std::vector<int> bins;
    for (int k = 0; k < bands; ++k) {
        int bin = std::max(1, (int)std::round(std::min(20000., rate * .42) *
                                              std::pow(1000., (k + 1. - bands) / (bands - 1)) * span / rate));
        bins.push_back(bin);
        for (int i = 0; i < span; ++i)
            sweep[0][k * span + i] = .08 * std::sin(2 * std::numbers::pi * bin * i / span);
    }
    if (run(probe, sweep))
        for (int k = 0; k < bands; ++k) {
            double sum = 0, in = 0;
            for (int i = span / 2; i < span; ++i) {
                double y = sweep[0][k * span + i];
                sum += y * y;
                in += std::pow(.08 * std::sin(2 * std::numbers::pi * bins[k] * i / span), 2);
            }
            r.response.push_back(powerDb(sum / std::max(in, 1.e-20)));
        }
    if (cancel && cancel())
        return r;
    // A coherent high tone puts its folded third harmonic in an otherwise empty bin.
    constexpr int period = 97, highBin = 19, foldedBin = period - 3 * highBin;
    Audio high(1, std::vector<double>(period * 48));
    double probePeak = std::clamp(peak * std::pow(10., (double)chain["gainIn"] / 20.), .01, 1.);
    for (size_t i = 0; i < high[0].size(); ++i)
        high[0][i] = probePeak * std::sin(i * (2 * std::numbers::pi * highBin / period));
    if (!run(probe, high))
        return r;
    auto binPower = [&](int bin) {
        double cs = 0, sn = 0;
        for (int i = period * 24; i < period * 48; ++i) {
            double phase = 2 * std::numbers::pi * bin * i / period;
            cs += high[0][i] * std::cos(phase);
            sn += high[0][i] * std::sin(phase);
        }
        return cs * cs + sn * sn;
    };
    r.aliasDb = powerDb(binPower(foldedBin) / std::max(1.e-16, binPower(highBin)));
    auto actual = chain.clone();
    put(actual, "tail", 0.);
    put(actual, "enabled", true);
    auto wet = track;
    if (!run(actual, wet))
        return r;
    auto in = measure(track, rate), out = measure(wet, rate);
    bool hasLoudness = in.integrated > -100. && out.integrated > -100.;
    r.loudnessChange = hasLoudness ? out.integrated - in.integrated : out.rms - in.rms;
    r.hitChange = (out.peak - out.rms) - (in.peak - in.rms);
    // First-difference energy, normalised by total energy, measures a shift in spectral brightness.
    auto brightness = [](const Audio &a) {
        double differences = 0, power = 0;
        for (auto &lane : a)
            for (size_t i = 1; i < lane.size(); ++i) {
                double d = lane[i] - lane[i - 1];
                differences += d * d;
                power += lane[i] * lane[i];
            }
        return powerDb(differences / std::max(power, 1.e-20));
    };
    r.toneChange = brightness(wet) - brightness(track);
    int at = std::clamp((int)std::lround(((double)chain["gainIn"] + 48.) / 3), 0, (int)r.distortion.size() - 1);
    r.figures = "Hits " + String(r.hitChange, 1) + " dB   " + (hasLoudness ? "Loudness " : "RMS ") +
                String(r.loudnessChange, 1) + (hasLoudness ? " LU   " : " dB   ") + "THD " +
                String(r.distortion[at], 1) + "%   Tone " + String(r.toneChange, 1) + " dB";
    StringArray warnings;
    if (!changes.isEmpty())
        warnings.add("Memory: " + changes.joinIntoString(", "));
    if (r.aliasDb > -48.)
        warnings.add("Aliasing " + String(r.aliasDb, 1) + " dBc");
    if (r.distortion[at] < .5 && r.loudnessChange > 5.)
        warnings.add("Clean gain +" + String(r.loudnessChange, 1) + " dB");
    if (out.peak > in.peak + 1.5)
        warnings.add("Peaks +" + String(out.peak - in.peak, 1) + " dB");
    r.warnings = warnings.joinIntoString("   ");
    return r;
}
} // namespace qianzou
