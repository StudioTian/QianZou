#include "XiaoGuoQiChuanJie.h"
#include <cstddef>
#include <utility>
#include <vector>
#include "HunYinQi.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <set>
namespace qianzou {
var kuanDuDefaults(bool on) {
    auto w = object();
    put(w, "enabled", on);
    put(w, "offered", true);
    put(w, "mode", "Diffuse");
    put(w, "amount", 50.);
    put(w, "low", 180.);
    put(w, "high", 16000.);
    put(w, "delay", 14.);
    put(w, "rate", .45);
    put(w, "depth", 3.);
    put(w, "voices", 2);
    put(w, "variation", 1);
    return w;
}
String addCopy(var &state, const Review &r, const Track &t, bool fx, bool stereo) {
    if (!state.getDynamicObject())
        state = object();
    String parent = t.sourceName();
    int n = fx ? 1 : 2;
    auto records = state["copies"].clone();
    if (!records.isArray())
        records = juce::Array<var>{};
    for (int i = 0; i < records.size(); ++i)
        if (records[i]["parent"].toString() == parent && (bool)records[i]["fx"] == fx)
            n = std::max(n, 1 + (int)records[i]["number"]);
    auto id = "copy-" + juce::Uuid().toString();
    auto e = object();
    put(e, "id", id);
    put(e, "parent", parent);
    put(e, "fx", fx);
    put(e, "stereo", stereo);
    put(e, "number", n);
    put(e, "base",
        t.output.isEmpty()    ? autoName(parent, t.classification)
        : t.copyTag.isEmpty() ? t.output
                              : t.output.upToLastOccurrenceOf("_" + t.copyTag, false, false));
    if (!fx)
        put(e, "plan", t.plan.clone());
    records.append(e);
    put(state, "copies", records);
    auto entry = object();
    put(entry, "hunYinQi", true);
    if (fx) {
        put(entry, "xiaoGuoQiChuanJie", t.fxCopy ? value(t.plan["xiaoGuoQiChuanJie"]).clone() : xiaoGuoQiChuanJieDefaults());
        put(entry, "kuanDu",
            t.fxCopy ? value(t.plan["kuanDu"]).clone()
                     : kuanDuDefaults(stereo && ((int)t.data["channels"] == 1 || enabled(t.plan["mono"]))));
    }
    put(state, id, entry);
    auto mix = state.getProperty("hunYinQi", r.mix).clone();
    if (!mix.isObject())
        mix = object();
    auto channels = mix["channels"].isObject() ? mix["channels"].clone() : object();
    auto from = channels.getProperty(t.name, {});
    auto channel = from.isObject() ? from.clone() : object();
    if (!channel.hasProperty("db")) {
        auto all = r;
        for (auto &track : all.tracks)
            if (track.name == t.name)
                track.hunYinQi = true;
        HunYinQiDesk d(all, mix);
        std::map<String, double> levels;
        for (auto &tr : r.tracks)
            levels[tr.name] = tr.data["rms"];
        d.startFaders(levels);
        for (auto &c : d.channels)
            if (c.id == t.name) {
                put(channel, "db", c.db);
                put(channel, "pan", c.pan);
            }
    }
    if (!channel.hasProperty("db"))
        put(channel, "db", -35.);
    put(channel, "mute", true);
    put(channel, "onDesk", false);
    put(channel, "moved", true);
    put(channel, "link", "");
    put(channels, id, channel);
    put(mix, "channels", channels);
    put(state, "hunYinQi", mix);
    return id;
}
void insertCopies(Review &r, const var &state) {
    auto records = state["copies"];
    if (!records.size())
        return;
    std::vector<Track> ordered;
    std::set<String> names;
    for (auto &t : r.tracks)
        if (t.output.isNotEmpty())
            names.insert(t.output.toLowerCase());
    for (auto &primary : r.tracks) {
        ordered.push_back(primary);
        for (int i = 0; i < records.size(); ++i) {
            auto rec = records[i];
            if (rec["parent"].toString() != primary.name)
                continue;
            auto &c = ordered.emplace_back(primary);
            c.parent = primary.name;
            c.name = rec["id"].toString();
            c.fxCopy = rec["fx"];
            c.copyTag = (c.fxCopy ? String("fx") : String("v")) + rec["number"].toString();
            auto entry = state.getProperty(c.name, {});
            c.stereoCopy = entry.getProperty("stereo", rec["stereo"]);
            c.outputNumber = 0;
            c.partner.clear();
            c.joinedTo.clear();
            c.sourceGroup = c.name;
            c.hunYinQi = entry.getProperty("hunYinQi", true);
            c.enabled = entry.getProperty("enabled", true);
            c.hidden = entry["hidden"];
            c.removed = entry["removed"];
            c.warnings.clear();
            c.plan = c.fxCopy ? primary.plan.clone() : rec["plan"].clone();
            if (!c.plan.getDynamicObject())
                c.plan = object();
            put(c.plan, "parentGroup", primary.sourceGroup);
            String dependencies;
            for (auto &other : r.tracks)
                if (other.parent.isEmpty() && other.sourceGroup == primary.sourceGroup &&
                    other.name != primary.name)
                    dependencies += other.data["pcmHash"].toString() + String((int)other.enabled) +
                                    String((int)other.removed) + juce::JSON::toString(other.plan, true);
            put(c.plan, "groupHash",
                juce::SHA256(dependencies.toRawUTF8(), dependencies.getNumBytesAsUTF8()).toHexString());
            for (auto key : {"duiQi", "quLouYin", "timelineStart", "joinTrack", "joinPlan", "joinGain", "joinHash", "scGuide", "scGroupHits"}) {
                if (primary.plan.hasProperty(key))
                    put(c.plan, key, String(key)=="quLouYin" ? primary.plan[key].clone() : primary.plan[key]);
                else
                    c.plan.getDynamicObject()->removeProperty(key);
            }
            StringArray operations{"quLouYin"};
            for (auto stage : processingPath) operations.add(stage.key);
            for (const auto &k : operations) {
                if (k == "format" || k == "dc" || k == "duiQi" || (c.fxCopy && k != "kuanDu" && k != "xiaoGuoQiChuanJie"))
                    continue;
                if (!entry.hasProperty(k) && k != "kuanDu")
                    continue;
                auto op = c.plan.getProperty(k, {}).clone();
                if (!op.getDynamicObject())
                    op = object();
                auto v = k == "kuanDu" ? kuanDuDefaults(c.fxCopy && c.stereoCopy && (int)c.data["channels"] == 1)
                                      : value(op).clone();
                if (!v.getDynamicObject())
                    v = object();
                put(op, "proposed", v.clone());
                auto override = entry.getProperty(k, {});
                if (k == "xiaoGuoQiChuanJie" && override.hasProperty("preset")) {
                    v = xiaoGuoQiChuanJieDefaults();
                    overlayProperties(v, state["xiaoGuoQiChuanJieLibrary"].getProperty(override["preset"].toString(), {}));
                }
                overlayProperties(v, override);
                if (k == "kuanDu" && (!c.stereoCopy || !c.fxCopy))
                    put(v, "enabled", false);
                put(op, "user", entry.getProperty(k, {}));
                put(op, "value", v);
                put(c.plan, k, op);
            }
            if(auto bleed=value(c.plan["quLouYin"]);bleed.isObject()){
                if(!c.fxCopy){
                    auto previous=rec["plan"]["quLouYin"]["user"];
                    for(auto field:{"enabled","amount"})
                        if(previous.hasProperty(field) && !entry["quLouYin"].hasProperty(field))put(bleed,field,previous[field]);
                }
                put(bleed,"enabled",(bool)bleed["sessionOn"] && (bool)bleed["offered"] && (bool)bleed["enabled"]);
            }
            if (!c.fxCopy) {
                for (auto k : {"dc", "invertTrack"}) {
                    auto op = copyObject(primary.plan[k]);
                    auto basis = value(rec["plan"][k]);
                    if (!basis.isObject()) basis = op["proposed"];
                    auto v = copyObject(basis);
                    overlayProperties(v, entry[k]);
                    put(op, "proposed", basis);
                    put(op, "value", v);
                    put(op, "user", entry[k]);
                    put(c.plan, k, op);
                }
            }
            put(c.plan, "copyChannels", c.stereoCopy ? 2 : 1);
            String base = primary.output.isNotEmpty() ? primary.output : rec["base"].toString();
            if (base.isEmpty())
                base = autoName(primary.name, primary.classification);
            c.handName = entry["handName"].toString().trim();
            String preferred = c.handName;
            if (preferred.isEmpty())
                preferred = base + "_" + c.copyTag;
            preferred = safeName(preferred);
            c.output = preferred;
            if (c.enabled && !c.removed)
                for (int n = 2; !names.insert(c.output.toLowerCase()).second; ++n)
                    c.output = preferred + " (" + String(n) + ")";
        }
    }
    r.tracks = std::move(ordered);
}
void applyKuanDu(Audio &a, double sr, const var &w) {
    if (a.empty() || a.front().empty())
        return;
    auto mid = a[0];
    if (a.size() > 1)
        for (size_t i = 0; i < mid.size(); ++i)
            mid[i] = (mid[i] + a[1][i]) * .5;
    auto filtered = Audio{mid};
    filter(filtered, sr, std::clamp((double)w.getProperty("low", 180.), 20., sr * .43), 12, true, false);
    double high = w.getProperty("high", 16000.);
    if (high > 0 && high < sr * .45)
        filter(filtered, sr, high, 12, false, false);
    const auto &x = filtered[0];
    auto mode = w["mode"].toString();
    double delay = std::clamp((double)w.getProperty("delay", 14.), 2., 45.) * .001 * sr;
    int variation = std::clamp((int)w.getProperty("variation", 1), 1, 8),
        voices = std::clamp((int)w.getProperty("voices", 2), 1, 3);
    auto lag = [&](double pos) {
        if (pos < 0)
            return 0.;
        auto i = (size_t)pos;
        return std::lerp(x[i], x[std::min(i + 1, x.size() - 1)], pos - i);
    };
    const double freq = std::clamp((double)w.getProperty("rate", .45), .1, 2.);
    const double modulation = std::min(.8 * delay, sr * std::expm1(std::log(2.) *
        std::clamp((double)w.getProperty("depth", 3.), 1., 8.) / 1200.) / (2 * std::numbers::pi * freq));
    double energy = 0, side = 0;
    std::vector<double> y(x.size());
    for (size_t i = 0; i < x.size(); ++i) {
        if (mode == "Haas")
            y[i] = lag(i - delay);
        else if (mode == "Chorus") {
            for (int v = 0; v < voices; ++v) {
                y[i] += lag(i - delay - modulation *
                                std::sin(2 * std::numbers::pi * (freq * i / sr + (double)v / voices)));
            }
            y[i] /= voices;
        } else {
            y[i] = .72 * lag(i - delay) + .54 * lag(i - delay * (.35 + .025 * variation)) -
                   .44 * lag(i - delay * (1.35 + .043 * variation));
        }
        energy += mid[i] * mid[i];
        side += y[i] * y[i];
    }
    double target = 2.4 * std::clamp((double)w.getProperty("amount", 50.) / 100., 0., 1.);
    double scale = side > 1e-18 ? std::min(8., std::sqrt(energy * (std::pow(10., target / 10.) - 1) / side)) : 0;
    a.resize(2);
    for (int c = 0; c < 2; ++c) {
        a[c].resize(x.size());
        for (size_t i = 0; i < x.size(); ++i)
            a[c][i] = (c ? -1. : 1.) * scale * y[i];
    }
}
double monoLoss(const Audio &a, const Audio *original) {
    if (a.size() != 2)
        return 0;
    double mono = 0, stereo = 0;
    for (size_t i = 0; i < a[0].size(); ++i) {
        double l = a[0][i], r = a[1][i];
        if (original && !original->empty() && i < original->front().size()) {
            l += original->front()[i];
            r += original->back()[i];
        }
        mono += (l + r) * (l + r);
        stereo += 2 * (l * l + r * r);
    }
    return stereo > 0 ? powerDb(mono / stereo) : 0.;
}
StereoImage stereoImage(const Audio &a, const Audio *original, double rate) {
    StereoImage s;
    if (a.size() < 2 || a[0].empty())
        return s;
    double lr = 0, ll = 0, rr = 0;
    size_t n = a[0].size();
    std::vector<std::pair<double, double>> samples;
    samples.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        double l = a[0][i], r = a[1][i];
        if (original && !original->empty() && i < (*original)[0].size()) {
            l += original->front()[i];
            r += original->back()[i];
        }
        lr += l * r;
        ll += l * l;
        rr += r * r;
        samples.emplace_back(l, r);
        if (i % std::max<size_t>(1, n / 360) == 0) {
            s.x.push_back(.5 * (l - r));
            s.y.push_back(.5 * (l + r));
        }
    }
    s.correlation = lr / std::sqrt(std::max(1e-40, ll * rr));
    s.monoLoss = powerDb(std::max(0., (ll + rr + 2 * lr) / std::max(1.e-40, 2 * (ll + rr))));
    for (int band = 0; band < 20; ++band) {
        double freq = 45 * std::pow(2., band * .45);
        double k = 2 * std::sin(std::numbers::pi * std::min(freq, .20 * rate) / rate);
        double lp[2]{}, bp[2]{}, cross = 0, p[2]{};
        for (auto [l, r] : samples) {
            for (int c = 0; c < 2; ++c) {
                lp[c] += k * bp[c];
                bp[c] += k * ((c ? r : l) - lp[c] - .7 * bp[c]);
                p[c] += bp[c] * bp[c];
            }
            cross += bp[0] * bp[1];
        }
        s.bands.push_back(std::clamp(cross / std::sqrt(std::max(1e-40, p[0] * p[1])), -1., 1.));
    }
    return s;
}
} // namespace qianzou
