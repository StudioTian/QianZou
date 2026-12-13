#include "XiaoGuoQiChuanJie.h"
#include "XiaoGuoQiChuanJieFilters.h"
#include "HunYinQiDsp.h"
#include <numbers>
#include <span>
#include <numeric>
#if JUCE_MAC
#include <Accelerate/Accelerate.h>
#endif

namespace qianzou {
var baoHeQiSlot() {
    auto settings = object();
    put(settings, "drive", 6.);
    put(settings, "tone", 0.);
    put(settings, "mix", 100.);
    put(settings, "output", 0.);
    put(settings, "character", "Soft");
    auto slot = object();
    put(slot, "builtin", "baoHeQi");
    put(slot, "name", "Saturation");
    put(slot, "os", 2);
    put(slot, "A", settings);
    put(slot, "B", settings.clone());
    put(slot, "bank", "A");
    return slot;
}
bool hasBaoHeQi(const var &chain) {
    if (auto slots = chain["plugins"].getArray())
        for (auto &s : *slots)
            if (s["builtin"].toString() == "baoHeQi")
                return true;
    return false;
}
namespace {
double setting(const var &v, const char *key, double fallback, double low, double high) {
    double x = v.getProperty(key, fallback);
    return std::isfinite(x) ? std::clamp(x, low, high) : fallback;
}
double gain(double db) { return std::pow(10., db / 20.); }
void convolve(const double *input, const std::vector<double> &kernel, int stride, double *dest, size_t count) {
#if JUCE_MAC
    vDSP_desampD(input, stride, kernel.data(), dest, count, kernel.size());
#else
    std::fill_n(dest, count, 0.);
    if (stride == 1) {
        for (size_t j = 0; j < kernel.size(); ++j)
            juce::FloatVectorOperations::addWithMultiply(dest, input + j, kernel[j], int(count));
    } else {
        for (size_t i = 0; i < count; ++i)
            dest[i] = std::inner_product(kernel.begin(), kernel.end(), input + i * stride, 0.);
    }
#endif
}
void colour(std::span<std::vector<double>> audio, double rate, const var &v, int os) {
    double mix = setting(v, "mix", 100, 0, 100) * .01;
    if (mix == 0.)
        return;
    double drive = gain(setting(v, "drive", 6, 0, 30)), level = gain(setting(v, "output", 0, -24, 12));
    double tilt = gain(setting(v, "tone", 0, -12, 12)),
           pole = -std::expm1(-2. * std::numbers::pi * 1200 / (rate * os));
    bool firm = v["character"].toString() == "Firm";
    auto shape = [=](double u, double &low) {
        low += pole * (u - low);
        u = (low + (u - low) * tilt) * drive;
        double bounded = std::clamp(u, -1., 1.);
        return firm ? bounded * (1. - bounded * bounded / 3.) : std::tanh(u);
    };
    filters::Fir fir;
    if (os > 1) {
        fir.init(os);
        for (auto &phase : fir.phases)
            std::reverse(phase.begin(), phase.end());
        std::reverse(fir.h.begin(), fir.h.end());
    }
    constexpr size_t block = 1024;
    for (auto &channel : audio) {
        auto last = std::find_if(channel.rbegin(), channel.rend(), [](double v) { return v != 0.; }).base();
        if (last == channel.begin()) continue;
        // Let the tone pole decay below double precision's subnormal range before skipping a digital-silence tail.
        auto end = std::min(channel.size(), size_t(last - channel.begin()) + 256 +
                                                size_t(std::ceil(800 * rate / (2 * std::numbers::pi * 1200))));
        double low = 0.;
        if (os == 1) {
            for (size_t i = 0; i < end; ++i)
                channel[i] = std::lerp(channel[i], level * shape(channel[i], low), mix);
            continue;
        }
        size_t upHistory = fir.phases[0].size() - 1, downHistory = fir.h.size() - 1;
        std::vector<double> source(upHistory + block), high(downHistory + block * os);
        std::array<std::array<double, block>, 4> phases;
        std::array<double, block> output;
        constexpr size_t latency = 64;
        for (size_t pos = 0; pos < end + latency; pos += block) {
            auto n = std::min(block, end + latency - pos);
            for (size_t i = 0; i < n; ++i)
                source[upHistory + i] = pos + i < end ? float(channel[pos + i] * os) : 0.;
            for (int k = 0; k < os; ++k)
                convolve(source.data() + upHistory + 1 - fir.phases[k].size(), fir.phases[k], 1, phases[k].data(),
                         n);
            for (size_t i = 0; i < n; ++i)
                for (int k = 0; k < os; ++k)
                    high[downHistory + i * os + k] = float(shape(float(phases[k][i]), low));
            convolve(high.data(), fir.h, os, output.data(), n);
            for (size_t i = pos < latency ? latency - pos : 0; i < n; ++i) {
                auto &dry = channel[pos + i - latency];
                dry = std::lerp(dry, level * float(output[i]), mix);
            }
            std::memmove(source.data(),source.data()+n,upHistory*sizeof(double));
            std::memmove(high.data(),high.data()+n*os,downHistory*sizeof(double));
        }
    }
}
struct BandHistory {
    std::vector<std::pair<double, double>> powers;
};
using QiangDiaoHistory = std::vector<BandHistory>;
void qiangDiao(Audio &a, double rate, const var &chain, int slot, bool inverse, QiangDiaoHistory &history) {
    history.resize(chain["bands"].size());
    for (int b = 0; b < chain["bands"].size(); ++b) {
        int index = inverse ? chain["bands"].size() - 1 - b : b;
        auto band = chain["bands"][index].clone();
        if ((int)band.getProperty("slot", -1) != slot)
            continue;
        put(band, "db", chain.getProperty("bandDb" + String(index + 1), band["db"]));
        if ((double)band["db"] == 0.)
            continue;
        filters::Bell filter;
        filter.tune(band, rate, inverse);
        juce::AudioBuffer<float> chunk((int)a.size(), wire::frames);
        for (size_t pos = 0; pos < a.front().size(); pos += wire::frames) {
            int n = (int)std::min<size_t>(wire::frames, a.front().size() - pos);
            for (int c = 0; c < chunk.getNumChannels(); ++c)
                std::transform(a[c].data() + pos, a[c].data() + pos + n, chunk.getWritePointer(c),
                               [](double x) { return static_cast<float>(x); });
            chunk.setSize((int)a.size(), n, true, false, true);
            auto &powers = history[index].powers;
            if (filter.match && inverse && pos / wire::frames < powers.size()) {
                filters::Bell input;
                std::tie(input.bandPower, input.fullPower) = powers[pos / wire::frames];
                filter.apply(chunk, &input);
            } else {
                filter.apply(chunk);
                if (filter.match && !inverse)
                    powers.emplace_back(filter.bandPower, filter.fullPower);
            }
            for (int c = 0; c < chunk.getNumChannels(); ++c)
                std::copy_n(chunk.getReadPointer(c), n, a[c].data() + pos);
        }
    }
}
var applyMacros(const var &source) {
    auto chain = source.clone();
    for (int j = 0; j < chain["macros"].size(); ++j) {
        auto macro = chain["macros"][j];
        auto amount = setting(chain, ("macro" + String(j + 1)).toRawUTF8(), macro["value"], 0., 1.);
        if (auto maps = macro["maps"].getArray())
            for (auto &map : *maps) {
                double x =
                    std::lerp((double)map.getProperty("min", 0.), (double)map.getProperty("max", 1.), amount);
                auto id = map["param"].toString();
                int index = map["slot"];
                if (id == "$gain")
                    put(chain, "gainIn", x);
                else if (id == "$mix")
                    put(chain, "mix", x);
                else if (juce::isPositiveAndBelow(index, chain["plugins"].size())) {
                    auto slot = chain["plugins"][index];
                    if (id == "$bypass")
                        put(slot, "bypass", x >= .5);
                    else if (!id.isEmpty()) {
                        auto values = slot["values"];
                        if (!values.isObject())
                            values = object();
                        put(values, id, std::clamp(x, 0., 1.));
                        put(slot, "values", values);
                    }
                }
            }
    }
    return chain;
}
} // namespace
void applyBaoHeQi(Audio &a, double rate, const var &slot, const Cancel &cancel) {
    int os = slot["os"];
    if (os != 2 && os != 4)
        os = 1;
    bool compare = slot["bank"].toString() == "B";
    auto &bank = slot[compare ? "B" : "A"];
    if (a.empty() || setting(bank, "mix", 100, 0, 100) == 0.) return;
    Audio first;
    if (compare) first = a;
    // Each bank and channel has independent FIR and tone history.
    MixerDspJobs::forLanes(a.size() + first.size(), [&](size_t i) {
        if (cancel && cancel()) throw std::runtime_error("Cancelled");
        if (i < a.size()) colour({&a[i], 1}, rate, bank, os);
        else colour({&first[i - a.size()], 1}, rate, slot["A"], os);
    });
    if (!compare) return;
    auto lf = measure(first, rate, false);
    first.clear();
    auto ls = measure(a, rate, false);
    bool integrated = lf.integrated > -100 && ls.integrated > -100;
    double trim = integrated ? lf.integrated - ls.integrated : lf.rms - ls.rms;
    double correction = gain(std::clamp(trim, -36., 36.));
    for (auto &c : a)
        for (auto &x : c)
            x *= correction;
}
XiaoGuoQiChuanJieResult processBuiltinRack(Audio &audio, double rate, const var &settings, const Cancel &cancel) {
    auto chain = applyMacros(settings);
    double mix = setting(chain, "mix", 100, 0, 100) * .01;
    Audio dry;
    if (mix < 1.) dry = audio;
    size_t tail = (size_t)std::llround(xiaoGuoQiChuanJieTailSeconds(chain) * rate);
    double inputGain = gain(std::clamp(xiaoGuoQiChuanJieInputTrim(audio, chain) + (double)chain["gainIn"], -72., 48.));
    for (auto &lane : audio) {
        for (auto &x : lane)
            x *= inputGain;
        lane.reserve(lane.size() + tail);
        lane.resize(lane.size() + tail);
    }
    XiaoGuoQiChuanJieResult result;
    QiangDiaoHistory rackBands;
    qiangDiao(audio, rate, chain, -1, false, rackBands);
    for (int i = 0; i < chain["plugins"].size(); ++i) {
        if (cancel && cancel())
            throw std::runtime_error("Cancelled");
        auto slot = chain["plugins"][i];
        if ((bool)slot["bypass"])
            continue;
        QiangDiaoHistory slotBands;
        qiangDiao(audio, rate, chain, i, false, slotBands);
        if (slot["builtin"].toString() == "baoHeQi")
            applyBaoHeQi(audio, rate, slot, cancel);
        else {
            auto single = xiaoGuoQiChuanJieDefaults();
            put(single, "name", slot["name"]);
            put(single, "enabled", true);
            put(single, "inputMode", "Track level");
            put(single, "plugins", juce::Array<var>{slot});
            auto status = processXiaoGuoQiChuanJie(audio, rate, single, cancel);
            result.latency += status.latency;
            if (status.notice.isNotEmpty()) {
                result.notice = status.notice;
                if (status.notice.contains("silenced:"))
                    return result;
            }
        }
        qiangDiao(audio, rate, chain, i, true, slotBands);
    }
    qiangDiao(audio, rate, chain, -1, true, rackBands);
    if (mix < 1.) {
        double dryPower = 0., wetPower = 0., step = 1. / (.15 * rate);
        for (size_t i = 0; i < audio.front().size(); ++i) {
            double d = 0., w = 0.;
            for (size_t c = 0; c < audio.size(); ++c) {
                if (i < dry[c].size())
                    d += dry[c][i] * dry[c][i];
                w += audio[c][i] * audio[c][i];
            }
            dryPower += step * (d - dryPower);
            wetPower += step * (w - wetPower);
            double trim = mix > 0 && wetPower > 1.e-10 ? std::clamp(std::sqrt(dryPower / wetPower), .125, 8.) : 1.;
            for (size_t c = 0; c < audio.size(); ++c)
                audio[c][i] = std::lerp(i < dry[c].size() ? dry[c][i] : 0., trim * audio[c][i], mix);
        }
    }
    return result;
}
} // namespace qianzou
