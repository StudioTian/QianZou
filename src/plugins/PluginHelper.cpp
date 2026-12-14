#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <juce_audio_processors/juce_audio_processors.h>
#include "gui/ConsoleApp.h"
#include "core/XiaoGuoQiChuanJieWire.h"
#include "core/XiaoGuoQiChuanJieFilters.h"
#if !QIANZOU_SCAN
#include <juce_audio_devices/juce_audio_devices.h>
#include "core/HunYinQi.h"
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <thread>

namespace {
using namespace juce;
using namespace qianzou::wire;
var obj() { return new DynamicObject; }
void set(var &v, const Identifier &k, var x) { v.getDynamicObject()->setProperty(k, x); }
struct PluginWindow : DocumentWindow {
    PluginWindow(AudioProcessorEditor *e)
        : DocumentWindow(e->getAudioProcessor()->getName(), Colours::darkgrey, closeButton) {
        setUsingNativeTitleBar(true);
        setContentOwned(e, true);
        centreWithSize(getWidth(), getHeight());
        setAlwaysOnTop(true);
        setVisible(true);
    }
    void closeButtonPressed() override { setVisible(false); }
};
using qianzou::filters::Bell;
using qianzou::filters::Fir;
struct Delay {
    AudioBuffer<float> buf;
    int pos = 0;
    void reset(int n) {
        buf.setSize(2, n);
        buf.clear();
        pos = 0;
    }
    void process(AudioBuffer<float> &io) {
        if (!buf.getNumSamples())
            return;
        for (int i = 0; i < io.getNumSamples(); ++i) {
            for (int c = 0; c < io.getNumChannels(); ++c)
                std::swap(io.getWritePointer(c)[i], buf.getWritePointer(c)[pos]);
            pos = (pos + 1) % buf.getNumSamples();
        }
    }
};
struct Slot {
    std::unique_ptr<AudioPluginInstance> plugin;
    std::unique_ptr<PluginWindow> window;
    double inputEnergy = 0, outputEnergy = 0;
    Fir up, down;
    int os = 1, channels = 2, latency = 0;
    bool bypass = false;
    AudioBuffer<float> work;
    Delay fraction;
    Bell pre[2], post[2];
};
struct Host {
    VST3PluginFormat format;
    std::vector<std::unique_ptr<Slot>> slots;
    String restoreNotice;
    var chain;
    int channels = 2, latency = 0;
    double sr = 48000, wet = 1, gain = 1, wetPower = 0, dryPower = 0;
    bool live = false;
    std::array<float, 2048> inputRing{}, outputRing{};
    size_t head = 0;
#if !QIANZOU_SCAN
    std::unique_ptr<qianzou::HunYinQiMeter> inMeter, outMeter;
#endif
    AudioBuffer<float> dry;
    Delay compensation;
    Bell pre[2], post[2];
    PluginDescription description(const var &entry) {
        PluginDescription d;
        auto x = parseXML(entry["description"].toString());
        if (!x || !d.loadFromXml(*x) || !d.fileOrIdentifier.endsWithIgnoreCase(".vst3") || d.isInstrument)
            throw std::runtime_error("Invalid VST3 effect description");
        return d;
    }
    static String paramId(AudioProcessorParameter *p) {
        if (auto *x = dynamic_cast<HostedAudioProcessorParameter *>(p))
            return x->getParameterID();
        return String(p->getParameterIndex());
    }
    var describe(AudioPluginInstance &plugin, const PluginDescription &desc) {
        auto v = obj();
        set(v, "description", desc.createXml()->toString());
        set(v, "name", desc.name);
        set(v, "maker", desc.manufacturerName);
        set(v, "category", desc.category);
        set(v, "latency", plugin.getLatencySamples());
        set(v, "os", 1);
        Array<var> ps;
        for (auto *p : plugin.getParameters()) {
            auto q = obj();
            set(q, "id", paramId(p));
            set(q, "name", p->getName(96));
            set(q, "value", p->getValue());
            ps.add(q);
        }
        set(v, "parameters", ps);
        return v;
    }
    var scanFile(String file) {
        if (!file.endsWithIgnoreCase(".vst3"))
            throw std::runtime_error("Only VST3 bundles are supported");
        OwnedArray<PluginDescription> found;
        format.findAllTypesForFile(found, file);
        Array<var> entries;
        for (auto *d : found)
            if (!d->isInstrument) {
                String err;
                auto plugin = format.createInstanceFromDescription(*d, 48000, frames, err);
                if (!plugin)
                    throw std::runtime_error(err.toStdString());
                plugin->prepareToPlay(48000, frames);
                auto entry = describe(*plugin, *d);
                plugin->releaseResources();
                entries.add(entry);
            }
        return entries;
    }
    var loadChain(const var &request) {
        slots.clear();
        live = request["live"];
        chain = request["chain"];
        sr = request["rate"];
        channels = request["channels"];
        if (sr < 4000 || sr > 768000 || channels < 1 || channels > 2 || chain["plugins"].size() > 64)
            throw std::runtime_error("Unsupported plugin channel layout or sample rate");
        for (int i = 0; i < chain["plugins"].size(); ++i) {
            auto entry = chain["plugins"][i];
            auto s = std::make_unique<Slot>();
            int requested = entry.getProperty("os", 1);
            s->os = requested >= 4 ? 4 : requested >= 2 ? 2 : 1;
            while (s->os > 1 && s->os * sr > 192000)
                s->os /= 2;
            String error;
            s->plugin =
                format.createInstanceFromDescription(description(entry), sr * s->os, frames * s->os, error);
            if (!s->plugin)
                throw std::runtime_error(error.toStdString());
            auto &p = *s->plugin;
            p.disableNonMainBuses();
            auto layout = p.getBusesLayout();
            if (layout.inputBuses.isEmpty() || layout.outputBuses.isEmpty())
                throw std::runtime_error("Effect requires audio input and output");
            bool ok = false;
            for (int count : {channels, 2, 1}) {
                layout.inputBuses.set(0, AudioChannelSet::canonicalChannelSet(count));
                layout.outputBuses.set(0, AudioChannelSet::canonicalChannelSet(count));
                if (p.setBusesLayout(layout)) {
                    s->channels = count;
                    ok = true;
                    break;
                }
            }
            if (!ok)
                throw std::runtime_error("No mono or stereo layout supported");
            MemoryBlock preset;
            auto saved = entry["vstPreset"].toString();
            if (saved.isNotEmpty() &&
                (!preset.fromBase64Encoding(saved) || !p.getVST3Client() || !p.getVST3Client()->setPreset(preset)))
                restoreNotice = "Plugin rejected its preset: " + entry["name"].toString();
            MemoryBlock state;
            if (saved.isEmpty() && entry["state"].toString().isNotEmpty()) {
                if (!state.fromBase64Encoding(entry["state"].toString()))
                    throw std::runtime_error("Invalid plugin state");
                p.setStateInformation(state.getData(), (int)state.getSize());
            }
            p.setNonRealtime(!(bool)request["live"]);
            p.setRateAndBufferSizeDetails(sr * s->os, frames * s->os);
            p.prepareToPlay(sr * s->os, frames * s->os);
            if (s->os > 1) {
                s->up.init(s->os);
                s->down.init(s->os);
            }
            int lag = p.getLatencySamples();
            if (lag < 0 || lag > 4 * sr * s->os)
                throw std::runtime_error("Unsupported plugin latency");
            s->fraction.reset((s->os - lag % s->os) % s->os);
            s->latency = (lag + s->os - 1) / s->os + (s->os > 1 ? 64 : 0);
            s->work.setSize(s->channels, frames * s->os);
            slots.push_back(std::move(s));
        }
        dry.setSize(channels, frames);
        latency = -1;
        dryPower = wetPower = 0;
#if !QIANZOU_SCAN
        if (live) {
            inMeter = std::make_unique<qianzou::HunYinQiMeter>(sr);
            outMeter = std::make_unique<qianzou::HunYinQiMeter>(sr);
        }
#endif
        return configure(chain);
    }
    var configure(var cfg) {
        if (cfg["plugins"].size() != (int)slots.size())
            throw std::runtime_error("Chain layout changed");
        chain = cfg;
        double in = cfg.getProperty("gainIn", 0.), blend = cfg.getProperty("mix", 100.);
        for (size_t i = 0; i < slots.size(); ++i) {
            auto &s = *slots[i];
            auto e = cfg["plugins"][(int)i];
            s.bypass = e["bypass"];
            auto values = e["values"];
            for (auto *p : s.plugin->getParameters())
                if (values.hasProperty(paramId(p)))
                    p->setValueNotifyingHost((float)values.getProperty(paramId(p), 0.));
        }
        for (int m = 0; m < cfg["macros"].size(); ++m) {
            auto macro = cfg["macros"][m];
            for (int j = 0; j < macro["maps"].size(); ++j) {
                auto map = macro["maps"][j];
                double x = std::lerp(
                    (double)map.getProperty("min", 0.), (double)map.getProperty("max", 1.),
                    std::clamp((double)cfg.getProperty("macro" + String(m + 1), macro["value"]), 0., 1.));
                int index = map["slot"];
                auto id = map["param"].toString();
                if (id == "$gain")
                    in = x;
                else if (id == "$mix")
                    blend = x;
                else if (isPositiveAndBelow(index, (int)slots.size())) {
                    auto &s = *slots[index];
                    if (id == "$bypass")
                        s.bypass = x >= .5;
                    else
                        for (auto *p : s.plugin->getParameters())
                            if (paramId(p) == id)
                                p->setValueNotifyingHost((float)std::clamp(x, 0., 1.));
                }
            }
        }
        gain = std::pow(10., std::clamp(in + (double)cfg["referenceTrim"], -72., 48.) / 20.);
        wet = std::clamp(blend / 100., 0., 1.);
        auto bands = [&](int index, Bell *before, Bell *after) {
            for (int k = 0; k < 2; ++k) {
                auto b = k < cfg["bands"].size() ? cfg["bands"][k] : var{};
                auto overrideKey = "bandDb" + String(k + 1);
                if (b.isObject() && cfg.hasProperty(overrideKey)) {
                    b = b.clone();
                    set(b, "db", cfg[Identifier(overrideKey)]);
                }
                if ((int)b.getProperty("slot", -1) != index)
                    b = var{};
                before[k].tune(b, sr, false);
                after[k].tune(b, sr, true);
            }
        };
        bands(-1, pre, post);
        int samples = 0;
        for (int i = 0; i < (int)slots.size(); ++i) {
            auto &s = *slots[i];
            bands(i, s.pre, s.post);
            int lag = s.plugin->getLatencySamples();
            if (lag < 0 || lag > 4 * sr * s.os)
                throw std::runtime_error("Unsupported latency");
            int updated = (lag + s.os - 1) / s.os + (s.os > 1 ? 64 : 0);
            if (updated != s.latency) {
                s.latency = updated;
                s.fraction.reset((s.os - lag % s.os) % s.os);
            }
            if (!s.bypass)
                samples += s.latency;
        }
        if (samples != latency) {
            latency = samples;
            compensation.reset(latency);
        }
        auto r = obj();
        set(r, "latency", latency);
        return r;
    }
    var status() const {
        auto v = obj();
        StringArray silent;
        for (int i = 0; i < (int)slots.size(); ++i) {
            auto &s = *slots[i];
            if (!s.bypass && s.inputEnergy > 1.e-7 && s.outputEnergy < s.inputEnergy * 1.e-14)
                silent.add("No sound from " + chain["plugins"][i]["name"].toString() +
                           ". Check licence and output level.");
        }
        set(v, "silent", silent.joinIntoString("  "));
        set(v, "restore", restoreNotice);
        set(v, "rmsIn", 10 * std::log10(std::max(1.e-16, dryPower / channels)));
        set(v, "rmsOut", 10 * std::log10(std::max(1.e-16, wetPower / channels)));
        set(v, "latency", latency);
        if (live) {
#if !QIANZOU_SCAN
            auto in = inMeter->reading(), out = outMeter->reading();
            set(v, "rmsIn", in.rms);
            set(v, "rmsOut", out.rms);
            set(v, "tpIn", in.truePeak);
            set(v, "tpOut", out.truePeak);
            set(v, "lufsIn", in.shortTerm);
            set(v, "lufsOut", out.shortTerm);
#endif
            for (bool wet : {false, true}) {
                const auto& ring=wet?outputRing:inputRing;
                auto sample=[&](int i){return ring[(head+i)%ring.size()];};
                set(v,wet?"outputSpectrum":"inputSpectrum",
                    qianzou::filters::meterSpectrum(sample,sr,chain.getProperty("resolution",3)));
            }
        }
        return v;
    }
    var capture() {
        auto result = chain.clone();
        set(result, "inputGain", gain);
        auto *plugins = result["plugins"].getArray();
        for (int i = 0; i < (int)slots.size(); ++i) {
            auto e = plugins->getReference(i);
            set(e, "effectiveBypass", slots[i]->bypass);
            MemoryBlock m;
            slots[i]->plugin->getStateInformation(m);
            set(e, "state", m.toBase64Encoding());
            if (auto *vst = slots[i]->plugin->getVST3Client())
                set(e, "vstPreset", vst->getPreset().toBase64Encoding());
            auto vs = obj();
            for (auto *p : slots[i]->plugin->getParameters())
                set(vs, paramId(p), p->getValue());
            set(e, "values", vs);
        }
        return result;
    }
    void process(AudioBuffer<float> &b) {
        for (int c = 0; c < channels; ++c)
            dry.copyFrom(c, 0, b, c, 0, frames);
        compensation.process(dry);
        b.applyGain((float)gain);
        for (auto &e : pre)
            e.apply(b);
        for (auto &ptr : slots) {
            auto &s = *ptr;
            if (s.bypass)
                continue;
            for (auto &e : s.pre)
                e.apply(b);
            for (int c = 0; c < s.channels; ++c)
                for (int i = 0; i < frames; ++i) {
                    auto x = b.getSample(std::min(c, channels - 1), i);
                    if (s.os > 1)
                        s.up.store(c, x * s.os);
                    for (int k = 0; k < s.os; ++k)
                        s.work.setSample(c, i * s.os + k, s.os == 1 ? x : s.up.phase(c, k, s.os));
                }
            for (int c = 0; c < s.work.getNumChannels(); ++c)
                s.inputEnergy += std::pow(s.work.getRMSLevel(c, 0, s.work.getNumSamples()), 2);
            MidiBuffer midi;
            s.plugin->processBlock(s.work, midi);
            for (int c = 0; c < s.work.getNumChannels(); ++c)
                s.outputEnergy += std::pow(s.work.getRMSLevel(c, 0, s.work.getNumSamples()), 2);
            s.fraction.process(s.work);
            for (int i = 0; i < frames; ++i) {
                float y[2]{};
                for (int c = 0; c < s.channels; ++c)
                    for (int k = 0; k < s.os; ++k) {
                        float x = s.work.getSample(c, i * s.os + k);
                        if (s.os > 1)
                            s.down.store(c, x);
                        if (!k)
                            y[c] = s.os == 1 ? x : s.down.phase(c, 0, 1);
                    }
                for (int c = 0; c < channels; ++c)
                    b.setSample(c, i,
                                channels == 1 && s.channels == 2 ? (y[0] + y[1]) * .5f
                                                                 : y[std::min(c, s.channels - 1)]);
            }
            for (int k = 1; k >= 0; --k)
                s.post[k].apply(b, &s.pre[k]);
        }
        for (int k = 1; k >= 0; --k)
            post[k].apply(b, &pre[k]);
        for (int i = 0; i < frames; ++i) {
            double d = 0, w = 0;
            for (int c = 0; c < channels; ++c) {
                d += std::pow(dry.getSample(c, i), 2);
                w += std::pow(b.getSample(c, i), 2);
            }
            double k = 1. / (.15 * sr);
            dryPower += k * (d - dryPower);
            wetPower += k * (w - wetPower);
            double match = (wet > 0 && wet < 1 && wetPower > 1e-10)
                               ? std::clamp(std::sqrt(dryPower / wetPower), .125, 8.)
                               : 1.;
            for (int c = 0; c < channels; ++c)
                b.setSample(c, i, (float)std::lerp((double)dry.getSample(c, i), match * b.getSample(c, i), wet));
            if (live) {
                inputRing[head] = dry.getSample(0, i);
                outputRing[head] = b.getSample(0, i);
#if !QIANZOU_SCAN
                inMeter->push(dry.getSample(0, i), dry.getSample(channels - 1, i));
                outMeter->push(b.getSample(0, i), b.getSample(channels - 1, i));
#endif
                head = (head + 1) % inputRing.size();
            }
        }
    }
};
#if !QIANZOU_SCAN
class Listen final : public AudioIODeviceCallback {
  public:
    explicit Listen(Host &h) : host(h) {}
    ~Listen() override { stop(); }
    void stop() {
        if (device) {
            device->removeAudioCallback(this);
            device.reset();
        }
    }
    void start(const MemoryBlock &m) {
        stop();
        auto n = m.getSize() / (sizeof(float) * host.channels);
        if (!n || n * sizeof(float) * host.channels != m.getSize())
            throw std::runtime_error("Invalid listening section");
        loop.setSize(host.channels, (int)n);
        block.setSize(host.channels, frames);
        for (int c = 0; c < host.channels; ++c)
            loop.copyFrom(c, 0, static_cast<const float *>(m.getData()) + c * n, (int)n);
        pos = 0;
        available = 0;
        device = std::make_unique<AudioDeviceManager>();
        auto e = device->initialise(0, 2, nullptr, true);
        if (e.isEmpty()) {
            auto setup = device->getAudioDeviceSetup();
            setup.sampleRate = host.sr;
            e = device->setAudioDeviceSetup(setup, true);
        }
        if (e.isNotEmpty()) {
            stop();
            throw std::runtime_error(e.toStdString());
        }
        device->addAudioCallback(this);
    }
    void audioDeviceAboutToStart(AudioIODevice *) override {}
    void audioDeviceStopped() override {}
    void audioDeviceIOCallbackWithContext(const float *const *, int, float *const *outputs, int count, int n,
                                          const AudioIODeviceCallbackContext &) override {
        const ScopedLock guard(lock);
        for (int i = 0; i < n; ++i) {
            if (!available) {
                for (int k = 0; k < frames; ++k) {
                    for (int c = 0; c < host.channels; ++c)
                        block.setSample(c, k, loop.getSample(c, pos));
                    pos = (pos + 1) % loop.getNumSamples();
                }
                host.process(block);
                bool before = host.chain["listenBefore"], match = host.chain["listenMatch"];
                float gain = (float)std::pow(10., (double)host.chain.getProperty("monitorDb", 0.) / 20.);
                auto in = host.inMeter->reading(), out = host.outMeter->reading();
                double matched = match && out.shortTerm > -100.
                                     ? std::clamp(std::pow(10., (in.shortTerm - out.shortTerm) / 20.), .125, 8.)
                                     : 1.;
                for (int k = 0; k < frames; ++k) {
                    double target = before ? 0. : 1.;
                    wetMonitor += std::clamp(target - wetMonitor, -1. / (.01 * host.sr), 1. / (.01 * host.sr));
                    for (int c = 0; c < host.channels; ++c)
                        block.setSample(c, k,
                                        (float)(gain * std::lerp((double)host.dry.getSample(c, k),
                                                                 matched * block.getSample(c, k), wetMonitor)));
                }
                available = frames;
            }
            for (int c = 0; c < count; ++c)
                if (outputs[c])
                    outputs[c][i] = block.getSample(std::min(c, host.channels - 1), frames - available);
            --available;
        }
    }
    CriticalSection lock;

  private:
    Host &host;
    std::unique_ptr<AudioDeviceManager> device;
    AudioBuffer<float> loop, block;
    int pos = 0, available = 0;
    double wetMonitor = 1.;
};
#endif
int run(String pipeName) {
    qianzou::initialiseConsoleApp();
    ScopedJuceInitialiser_GUI init;
    NamedPipe pipe;
    if (!pipe.openExisting(pipeName))
        return 2;
    Host host;
#if !QIANZOU_SCAN
    Listen player(host);
#endif
    auto serve = [&] {
        try {
            send(pipe, ready, nullptr, 0, 3000);
            for (;;) {
                auto m = qianzou::wire::read(pipe, -1);
                if (m.command == quit)
                    break;
                try {
                    if (m.command == audio) {
                        int n = host.channels * frames;
                        if (m.bytes.getSize() != sizeof(float) * n)
                            throw std::runtime_error("Invalid block");
                        auto *p = (float *)m.bytes.getData();
                        float *chans[]{p, host.channels == 2 ? p + frames : p};
                        AudioBuffer<float> b(chans, host.channels, frames);
                        host.process(b);
                        send(pipe, reply, p, n * sizeof(float), 3000);
                        continue;
                    }
                    auto v = m.command == audition ? var{} : decode(m);
                    String error;
                    var result;
                    MessageManager::callSync([&] {
                        try {
#if QIANZOU_SCAN
                            if (m.command != scan)
                                throw std::runtime_error("Expected a scan request");
                            result = host.scanFile(v.toString());
#else
                            if (m.command == audition) {
                                player.start(m.bytes);
                                return;
                            }
                            if (m.command == stop) {
                                player.stop();
                                return;
                            }
                            const ScopedLock guard(player.lock);
                            switch (m.command) {
                            case load:
                                result = host.loadChain(v);
                                break;
                            case settings:
                                result = host.configure(v);
                                break;
                            case state:
                                result = host.capture();
                                break;
                            case health:
                                result = host.status();
                                break;
                            case editor: {
                                auto &s = *host.slots.at((size_t)(int)v);
                                if (!s.window) {
                                    auto *e = s.plugin->createEditorIfNeeded();
                                    if (!e)
                                        e = new GenericAudioProcessorEditor(*s.plugin);
                                    s.window = std::make_unique<PluginWindow>(e);
                                }
                                s.window->setVisible(true);
                                s.window->toFront(true);
                                break;
                            }
                            default:
                                throw std::runtime_error("Invalid plugin command");
                            }
#endif
                        } catch (const std::exception &e) {
                            error = String::fromUTF8(e.what());
                        }
                    });
                    json(pipe, error.isEmpty() ? reply : failure, error.isEmpty() ? result : var(error), 3000);
                } catch (const std::exception &e) {
                    json(pipe, failure, String::fromUTF8(e.what()), 2000);
                }
            }
        } catch (...) {
        }
        MessageManager::callAsync([] { MessageManager::getInstance()->stopDispatchLoop(); });
    };
    std::thread worker;
    if (!MessageManager::callAsync([&] { worker = std::thread(serve); }))
        return 3;
    MessageManager::getInstance()->runDispatchLoop();
    if (!worker.joinable()) return 3;
    worker.join();
    return 0;
}
} // namespace
#if defined(_WIN32)
int wmain(int argc, wchar_t **argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#else
int main(int argc, char **argv) {
#endif
    return argc == 2 ? run(juce::String(argv[1])) : 2;
}
