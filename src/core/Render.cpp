#include "Locale.h"
#include <cstddef>
#include <cstring>
#include <exception>
#include <limits>
#include "XiaoGuoQiChuanJie.h"
#include "Project.h"
#include "DengHuaQi.h"
#include "TiaoPingQi.h"
#include "RenderMedia.h"
#include "HunYinQi.h"
#include "RenderJobs.h"
#include "SessionLibrary.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace qianzou {
var clipListData(const std::vector<Clip> &clips) {
    juce::Array<var> rows;
    for (auto &c : clips) {
        juce::Array<var> a{c.start, c.end, c.fadeIn, c.fadeOut};
        rows.add(a);
    }
    return rows;
}
namespace {
void check(bool ok, String msg) {
    if (!ok)
        throw std::runtime_error(msg.toStdString());
}
String digest(const String &s) { return juce::SHA256(s.toRawUTF8(), s.getNumBytesAsUTF8()).toHexString(); }
String attr(const String &s) {
    return s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace("\"", "&quot;");
}
String rppName(String s) { return "\"" + s.replaceCharacters("\"\r\n", "'  ") + "\""; }
struct Item {
    const Track *t;
    Prepared p;
    double gain = 0;
    Levels levels;
    XiaoFengQiReading clip;
    XiaoGuoQiChuanJieResult fx;
    Ride ride; Audio dry;
    double finalTrim = 0;
    var devices;
};
bool portableChain(const var &chain) {
    if (!chain["enabled"] || !chain["plugins"].size() || hasBaoHeQi(chain)) return false;
    double mix = chain.getProperty("mix", 100.);
    for (int i = 0; i < chain["macros"].size(); ++i) {
        auto macro = chain["macros"][i];
        for (int j = 0; j < macro["maps"].size(); ++j) {
            auto map = macro["maps"][j];
            if (map["param"].toString() == "$mix")
                mix = std::lerp(double(map.getProperty("min", 0.)), double(map.getProperty("max", 1.)),
                                std::clamp(double(chain.getProperty("macro" + String(i + 1), macro["value"])), 0., 1.));
        }
    }
    for (int i = 0; i < chain["bands"].size(); ++i)
        if (double(chain.getProperty("bandDb" + String(i + 1), chain["bands"][i]["db"])) != 0.) return false;
    return mix >= 100.;
}
} // namespace
String gainLink(const Track &t) {
    auto g = value(t.plan["gain"]);
    if (!enabled(t.plan["gain"]) || g["measure"].toString() == "Off")
        return {};
    String source;
    if ((bool)g["sameMics"])
        source = t.sourceGroup;
    else if (t.partner.isNotEmpty())
        for (auto &w : t.warnings)
            if (w.name == "L/R pair" && w.detail.contains("Likely stereo pair"))
                source = std::min(t.name, t.partner);
    return source.isEmpty() ? String{} : source + "|" + g["measure"].toString() + "|" + g["target"].toString();
}
namespace {
String finalGainLink(const Track &t) {
    auto chain = value(t.plan["xiaoGuoQiChuanJie"]);
    if (!(bool)chain["enabled"] || !chain["plugins"].size()) return gainLink(t);
    auto gain = value(t.plan["gain"]);
    if (!enabled(t.plan["gain"]) || gain["measure"].toString() == "Off") return {};
    return t.sourceGroup + "|" + gain["measure"].toString() + "|" + gain["target"].toString() + "|" +
           juce::JSON::toString(chain, true);
}
std::vector<const Track *> copyPeers(const Review &review, const Track &copy) {
    auto parentGroup = copy.plan["parentGroup"].toString();
    std::vector<const Track *> peers;
    for (auto &t : review.tracks) {
        if (t.parent.isNotEmpty() || t.sourceGroup != parentGroup) continue;
        if (t.name == copy.parent) peers.push_back(&copy);
        else if (t.enabled && !t.removed && t.joinedTo.isEmpty()) peers.push_back(&t);
    }
    return peers;
}
std::vector<Clip> mergeClips(std::vector<Clip> clips) {
    std::sort(clips.begin(), clips.end(), [](auto &a, auto &b) { return a.start < b.start; });
    std::vector<Clip> merged;
    for (auto &c : clips) {
        if (merged.empty() || c.start > merged.back().end)
            merged.push_back(c);
        else if (c.end > merged.back().end) {
            merged.back().end = c.end;
            merged.back().fadeOut = c.fadeOut;
        }
    }
    return merged;
}
std::vector<Item> processGroup(const Session &session, const Review &review,
                               const std::vector<const Track *> &group, const Settings &settings, double rate,
                               bool bake, const Cancel &cancel = {}, bool stopAfterDengHuaQi = false,
                               bool envelope = false, bool stopAtTiaoPingQi = false,bool xiaoGuoQiChuanJieInputOnly=false,
                               const String &listenTrack = {}, const std::function<void(const Audio &)> &samplesReady = {}) {
    // Recalculate a version in the same microphone group, substituting it for v1 exactly once.
    if(group.size()==1 && group.front()->parent.isNotEmpty()){
        auto *copy = group.front();
        auto peers = copyPeers(review, *copy);
        if(peers.size()>1){
            auto substitute = *copy;
            substitute.sourceGroup = copy->plan["parentGroup"].toString();
            std::replace(peers.begin(), peers.end(), copy, static_cast<const Track *>(&substitute));
            auto results=processGroup(session,review,peers,settings,rate,bake,cancel,stopAfterDengHuaQi,envelope,stopAtTiaoPingQi,xiaoGuoQiChuanJieInputOnly,listenTrack,samplesReady);
            for(auto& row:results)if(row.t==&substitute){row.t=copy;std::vector<Item> single;single.push_back(std::move(row));return single;}
        }
    }
    std::vector<Item> items;
    std::vector<Clip> clips;
    for (auto *t : group) {
        check(!cancel || !cancel(), "Cancelled");
        items.push_back({t, prepareAudio(session, *t, rate, settings, false, cancel)});
        auto &p = items.back().p;
        clips.insert(clips.end(), p.clips.begin(), p.clips.end());
    }
    auto merged = mergeClips(std::move(clips));
    for (auto &item : items) {
        check(!cancel || !cancel(), "Cancelled");
        bool quChuJingYin = enabled(item.t->plan["quChuJingYin"]);
        item.p.clips = quChuJingYin ? merged : std::vector<Clip>{};
        auto &a = item.p.audio;
        if (quChuJingYin && (bake || enabled(item.t->plan["xiaoGuoQiChuanJie"])))
            applyClips(a, rate, merged);
        if (stopAfterDengHuaQi)
            continue;
        auto tiaoPingQi = item.t->plan["tiaoPingQi"];
        if (enabled(tiaoPingQi) || stopAtTiaoPingQi) {
            Audio audible;
            if (quChuJingYin && !bake && !enabled(item.t->plan["xiaoGuoQiChuanJie"])) {
                audible = a;
                applyClips(audible, rate, merged);
            }
            const auto &input = audible.empty() ? a : audible;
            Ride shared;
            auto guide = item.t->plan["levelGuide"].toString();
            if (guide.isNotEmpty())
                for (auto &other : review.tracks)
                    if (other.name == guide) {
                        auto g = prepareAudio(session, other, rate, settings, false, cancel);
                        if (enabled(other.plan["quChuJingYin"]))
                            applyClips(g.audio, rate, g.clips);
                        shared = levelRide(vocalLevels(g.audio, rate), .02, value(other.plan["tiaoPingQi"]));
                        break;
                    }
            item.ride = levelRide(vocalLevels(input, rate), .02, value(tiaoPingQi),
                                  shared.phrases.empty() ? nullptr : &shared);
            if (enabled(tiaoPingQi)) {
                if (stopAtTiaoPingQi || (envelope && !enabled(item.t->plan["xiaoGuoQiChuanJie"]) && item.t->parent.isEmpty() && !enabled(item.t->plan["xiaoFengQi"]) && !item.ride.points.empty()))
                    item.dry = a;
                applyRide(a, rate, item.ride.points);
            } else if (stopAtTiaoPingQi)
                item.dry = a;
        }
        if (stopAtTiaoPingQi)
            continue;
        auto duiQi = item.t->plan["duiQi"];
        if (enabled(duiQi) && (bool)value(duiQi)["vocal"]) {
            auto anchors = value(duiQi)["map"];
            duiQiSyllables(a, rate, anchors);
            if (!item.dry.empty())
                duiQiSyllables(item.dry, rate, anchors);
            for (auto &point : item.ride.points)
                point.at = mappedTime(point.at, anchors);
            for (auto &clip : item.p.clips) {
                clip.start = mappedTime(clip.start, anchors);
                clip.end = mappedTime(clip.end, anchors);
            }
        }
        if (quChuJingYin && !bake && !enabled(item.t->plan["xiaoGuoQiChuanJie"])) {
            auto audible = a;
            applyClips(audible, rate, item.p.clips);
            item.gain = requestedGain(audible, rate, item.t->plan["gain"], settings.maxBoost);
        } else
            item.gain = requestedGain(a, rate, item.t->plan["gain"], settings.maxBoost);
    }
    if (stopAfterDengHuaQi || stopAtTiaoPingQi)
        return items;
    std::map<String, std::vector<Item *>> linked;
    for (auto &item : items) {
        auto key = gainLink(*item.t);
        if (key.isNotEmpty())
            linked[key].push_back(&item);
    }
    for (auto &[key, mics] : linked)
        for (auto *mic : mics)
            mic->gain = mics.front()->gain;
    for (auto &item : items) {
        check(!cancel || !cancel(), "Cancelled");
        item.levels = processOutput(item.p.audio, rate, item.gain, value(item.t->plan["gain"])["ceiling"],
                                    item.t->plan["xiaoFengQi"], &item.clip, item.t, &item.fx, cancel,
                                    xiaoGuoQiChuanJieInputOnly || bool(item.t->plan["liveChain"]));
        if (item.t->plan["liveChain"]) {
            auto cfg = value(item.t->plan["xiaoGuoQiChuanJie"]).clone();
            put(cfg, "referenceTrim", xiaoGuoQiChuanJieInputTrim(item.p.audio, cfg));
            XiaoGuoQiChuanJieHost host(cfg, rate, (int)item.p.audio.size());
            auto saved = host.state();
            auto restore = host.health()["restore"].toString();
            check(restore.isEmpty(), restore);
            double inputGain = saved.getProperty("inputGain", 1.);
            for (auto &lane : item.p.audio)
                for (auto &x : lane) x *= inputGain;
            item.levels = measure(item.p.audio, rate);
            juce::Array<var> devices;
            for (int i = 0; i < cfg["plugins"].size(); ++i) {
                auto slot = saved["plugins"][i];
                auto device = object();
                auto name = slot["name"].toString();
                put(device, "name", name);
                put(device, "bypass", slot["effectiveBypass"]);
                put(device, "preset", slot["vstPreset"]);
                put(device, "path", "Presets/" + safeName(item.t->output) + "/" + String(i+1) + " " + safeName(name) + ".vstpreset");
                devices.add(device);
            }
            item.devices = devices;
        }
        double tail = xiaoGuoQiChuanJieTailSeconds(value(item.t->plan["xiaoGuoQiChuanJie"]));
        if (!xiaoGuoQiChuanJieInputOnly && enabled(item.t->plan["xiaoGuoQiChuanJie"]) && !item.p.clips.empty()) {
            std::vector<Clip> sounding;
            for (auto clip : item.p.clips) {
                clip.end = std::min(clip.end + tail, item.p.audio.front().size() / rate);
                clip.fadeIn = clip.fadeOut = 0; // The gate fades were printed before the effect.
                if (sounding.empty() || clip.start > sounding.back().end)
                    sounding.push_back(clip);
                else
                    sounding.back().end = std::max(sounding.back().end, clip.end);
            }
            item.p.clips = std::move(sounding);
        }
    }
    for (auto &[key, mics] : linked) {
        // Linked mics keep their relative level, including peak makeup from the clipper.
        if ((bool)value(mics.front()->t->plan["gain"])["sameMics"]) {
            double sharedMakeup = std::numeric_limits<double>::max();
            for (auto *mic : mics)
                if (enabled(mic->t->plan["xiaoFengQi"]))
                    sharedMakeup = std::min(sharedMakeup, mic->clip.makeup);
            for (auto *mic : mics)
                if (enabled(mic->t->plan["xiaoFengQi"]) && mic->clip.makeup > sharedMakeup) {
                    double factor = std::pow(10., (sharedMakeup - mic->clip.makeup) / 20.);
                    for (auto &channel : mic->p.audio)
                        for (auto &x : channel)
                            x *= factor;
                    mic->clip.makeup = sharedMakeup;
                    mic->levels = measure(mic->p.audio, rate);
                }
        }
    }
    if (xiaoGuoQiChuanJieInputOnly) return items;
    std::map<String, double> commonTrim;
    for (auto &item : items) {
        item.finalTrim = finalLevelTrim(item.levels, item.t->plan["liveChain"] ? nullptr : item.t, value(item.t->plan["gain"])["ceiling"]);
        auto key = finalGainLink(*item.t);
        if (key.isEmpty()) continue;
        auto [it, added] = commonTrim.emplace(key, item.finalTrim);
        if (!added) it->second = std::min(it->second, item.finalTrim);
    }
    for (auto &item : items) {
        auto linkedTrim = commonTrim.find(finalGainLink(*item.t));
        check(!cancel || !cancel(), "Cancelled");
        auto trim = linkedTrim == commonTrim.end() ? item.finalTrim : linkedTrim->second;
        item.gain += trim;
        if (samplesReady && item.t->name == listenTrack)
            item.levels = applyFinalLevel(item.p.audio, rate, trim, item.levels, samplesReady);
        else
            item.levels = applyFinalLevel(item.p.audio, rate, trim, item.levels);
    }
    for (auto &item : items)
        if (!item.dry.empty()) {
            double dryGain = item.gain;
            finishAudio(item.dry, rate, dryGain, 200.);
        }
    return items;
}
std::vector<const Track *> groupOf(const Review &r, const Track &t) {
    std::vector<const Track *> group;
    for (auto &other : r.tracks)
        if (other.sourceGroup == t.sourceGroup && other.joinedTo.isEmpty() &&
            ((!other.removed && other.enabled) || other.name == t.name))
            group.push_back(&other);
    return group;
}
struct StagedStem {
    File file;
    String hash;
    var row;
};
struct RenderGroup {
    std::vector<const Track *> tracks;
    std::map<String, StagedStem> stems;
};
struct RenderUnit {
    std::vector<RenderGroup *> groups;
    uint64_t bytes = 0;
    size_t outputs = 0;
};
std::vector<RenderUnit> renderUnits(std::map<String, RenderGroup> &groups, const Review &review,
                                    int rate, size_t length, bool envelope, bool bake) {
    std::map<String, const Track *> byName;
    for (const auto &t : review.tracks) byName[t.name] = &t;
    auto framesAtEitherRate = [&](const Track &t) {
        auto frames = double(t.data["samples"]);
        return uint64_t(std::ceil(frames * std::max(1., rate / std::max(1., double(t.data["rate"])))));
    };
    auto audioBytes = [&](const Track &t) {
        auto channels = std::max({1, int(t.data["channels"]), int(t.plan["copyChannels"])});
        if (t.plan.hasProperty("joinTrack") || enabled(t.plan["kuanDu"])) channels = std::max(2, channels);
        auto frames = std::max<uint64_t>(length, framesAtEitherRate(t));
        auto right = byName.find(t.plan["joinTrack"].toString());
        if (right != byName.end()) frames = std::max(frames, framesAtEitherRate(*right->second));
        return frames * channels * sizeof(double);
    };
    std::vector<size_t> parents(groups.size());
    std::iota(parents.begin(), parents.end(), 0);
    auto root = [&](size_t i) {
        while (parents[i] != i) i = parents[i];
        return i;
    };
    std::map<String, size_t> owners;
    std::vector<uint64_t> estimates;
    for (auto &[name, group] : groups) {
        const auto index = estimates.size();
        auto share = [&](const String &input) {
            if (input.isEmpty()) return;
            auto [owner, added] = owners.emplace(input, index);
            if (!added) parents[root(index)] = root(owner->second);
        };
        auto members = group.tracks;
        if (members.size() == 1 && members.front()->parent.isNotEmpty()) {
            auto peers = copyPeers(review, *members.front());
            if (peers.size() > 1) members = std::move(peers);
        }
        uint64_t retained = 0, scratch = 0;
        for (auto *t : members) {
            share(t->name);
            share(t->sourceName());
            share(t->partner);
            share(t->plan["joinTrack"]);
            auto bytes = audioBytes(*t);
            retained += bytes;
            const bool fx = enabled(t->plan["xiaoGuoQiChuanJie"]);
            const bool leveler = enabled(t->plan["tiaoPingQi"]);
            const bool dry = envelope && leveler && t->parent.isEmpty() && !fx && !enabled(t->plan["xiaoFengQi"]);
            if (dry) retained += bytes;
            // One group retains its stems while one member uses filter, guide or effect scratch.
            auto temp = bytes;
            auto guide = t->plan["levelGuide"].toString();
            share(guide);
            if (leveler && byName.count(guide)) {
                bool audible = !bake && !fx && enabled(t->plan["quChuJingYin"]);
                // Guide preparation finishes before the envelope copy is made.
                temp = std::max(temp, 2 * audioBytes(*byName.at(guide)) + (audible && !dry ? bytes : 0));
            }
            auto corrections = [&](const var &plan) {
                if (enabled(plan["zaoYinMen"]) && value(plan["zaoYinMen"])["sc"]) {
                    auto key = plan["scGuide"]["name"].toString();
                    share(key);
                    if (byName.count(key)) temp = std::max(temp, bytes + 2 * audioBytes(*byName.at(key)));
                }
                auto align = value(plan["duiQi"]);
                if (align["enabled"]) {
                    share(align["guide"]);
                    share(align["reference"]);
                }
                auto bleed = value(plan["quLouYin"]);
                if (!bleed["enabled"]) return;
                for (int i = 0; i < bleed["references"].size(); ++i) {
                    auto ref = bleed["references"][i]["name"].toString();
                    share(ref);
                    if (byName.count(ref)) temp = std::max(temp, bytes + 2 * audioBytes(*byName.at(ref)));
                }
            };
            corrections(t->plan);
            if (t->plan.hasProperty("joinPlan")) corrections(t->plan["joinPlan"]);
            if (enabled(t->plan["kuanDu"]) || fx)
                temp = std::max(temp, 3 * bytes);
            scratch = std::max(scratch, temp);
        }
        estimates.push_back(retained + scratch + (16u << 20));
    }
    std::vector<RenderUnit> units;
    std::map<size_t, size_t> unitIndex;
    size_t index = 0;
    for (auto &[name, group] : groups) {
        if (!group.stems.empty()) {
            auto [it, added] = unitIndex.emplace(root(index), units.size());
            if (added) units.emplace_back();
            auto &unit = units[it->second];
            unit.groups.push_back(&group);
            unit.bytes = std::max(unit.bytes, estimates[index]);
            unit.outputs += group.stems.size();
        }
        ++index;
    }
    return units;
}
void chunk(juce::OutputStream &o, const char *id, const juce::MemoryOutputStream &data) {
    o.write(id, 4);
    o.writeInt((int)data.getDataSize());
    o.write(data.getData(), data.getDataSize());
    if (data.getDataSize() % 2)
        o.writeByte(0);
}
void textChunk(juce::OutputStream &o, const char *id, const String &s) {
    juce::MemoryOutputStream data;
    data.write(s.toRawUTF8(), s.getNumBytesAsUTF8() + 1);
    chunk(o, id, data);
}
void fixed(juce::OutputStream &o, String s, size_t len) {
    auto n = std::min(len, s.getNumBytesAsUTF8());
    o.write(s.toRawUTF8(), n);
    o.writeRepeatedByte(0, len - n);
}
void writeWave(const File &file, const Audio &a, int rate, int bits, size_t length, const var &info,
               const Levels &m, const Cancel &cancel) {
    check(!a.empty() && a.size() <= 64, "Unsupported output layout");
    juce::MemoryOutputStream headers, fmt, bext, list, ixml;
    int channels = (int)a.size(), bytes = bits / 8;
    uint64_t dataBytes = uint64_t(length) * channels * bytes;
    fmt.writeShort(bits == 32 ? 3 : 1);
    fmt.writeShort((short)channels);
    fmt.writeInt(rate);
    fmt.writeInt(rate * channels * bytes);
    fmt.writeShort((short)(channels * bytes));
    fmt.writeShort((short)bits);
    chunk(headers, "fmt ", fmt);
    if (bits == 32) {
        juce::MemoryOutputStream fact;
        fact.writeInt((int)std::min<uint64_t>(length, UINT32_MAX));
        chunk(headers, "fact", fact);
    }
    auto description = info["output"].toString();
    if ((double)info["leadIn"] > 0)
        description += "; lead-in " + String((double)info["leadIn"], 6) + " s";
    fixed(bext, description, 256);
    fixed(bext, "QianZou", 32);
    fixed(bext, {}, 32 + 10 + 8);
    bext.writeInt64((juce::int64)info["timeReference"]);
    bext.writeShort(2);
    bext.writeRepeatedByte(0, 64);
    for (auto db : {m.integrated, m.range, m.peak, m.momentary, m.shortMax})
        bext.writeShort((short)std::clamp(std::round(db * 100), -32768., 32766.));
    bext.writeRepeatedByte(0, 180);
    chunk(headers, "bext", bext);
    juce::XmlElement xml("BWFXML");
    xml.createNewChildElement("IXML_VERSION")->addTextElement("3.0");
    xml.createNewChildElement("PROJECT")->addTextElement(info["session"].toString());
    auto *app = xml.createNewChildElement("QIANZOU");
    for (auto key : {"original", "type", "family", "colour", "operations"})
        app->createNewChildElement(String(key).toUpperCase())
            ->addTextElement(String(key) == "operations" ? juce::JSON::toString(info[key], true)
                                                         : info[key].toString());
    auto xmlText = xml.toString();
    ixml.write(xmlText.toRawUTF8(), xmlText.getNumBytesAsUTF8());
    chunk(headers, "iXML", ixml);
    list.write("INFO", 4);
    textChunk(list, "INAM", info["output"]);
    textChunk(list, "IPRD", info["session"]);
    textChunk(list, "ISFT", "QianZou");
    textChunk(list, "ICMT", "Original: " + info["original"].toString());
    chunk(headers, "LIST", list);
    auto o = file.createOutputStream(1 << 18);
    check(o != nullptr, "Cannot write " + file.getFullPathName());
    writeWaveHeader(*o, headers, dataBytes, length);
    // Fixed seed makes independent exports reproducible; preserve exact silence in stripped or padded spans.
    uint32_t rng = 0x16e5d213;
    auto uniform = [&] {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return rng / 4294967296.;
    };
    std::vector<uint8_t> block(8192 * channels * bytes);
    double full = std::ldexp(1., bits - 1);
    bool dither = bits < 32 && std::any_of(
                                   a.begin(), a.end(),
                                   [&](const auto &ch) {
                                       return std::any_of(ch.begin(), ch.end(), [&](double x) {
                                           return x * full != std::round(x * full);
                                       });
                                   });
    for (size_t pos = 0; pos < length; pos += 8192) {
        check(!cancel || !cancel(), "Cancelled");
        size_t n = std::min<size_t>(8192, length - pos), k = 0;
        for (size_t i = 0; i < n; ++i)
            for (auto &s : a) {
                double x = pos + i < s.size() ? s[pos + i] : 0;
                uint32_t v;
                if (bits == 32)
                    v = std::bit_cast<uint32_t>((float)x);
                else {
                    double noise = 0;
                    if (dither && x != 0) {
                        double u = uniform();
                        noise = u - uniform();
                    }
                    v = (uint32_t)(int32_t)std::clamp(std::round(x * full + noise), -full, full - 1);
                }
                for (int b = 0; b < bytes; ++b)
                    block[k++] = (uint8_t)(v >> (b * 8));
            }
        check(o->write(block.data(), k), "Insufficient space for " + file.getFileName());
    }
    if (dataBytes & 1)
        o->writeByte(0);
    o->flush();
    check(o->getStatus().wasOk(), o->getStatus().getErrorMessage());
}
String mixSheet(const var &rows, const var &desk) {
    String html = "<section id='qianzou-mix'><h2>Rough mix</h2><table><tr><th>Track</th><th>Fader "
                  "(dB)</th><th>Pan</th><th>Muted</th></tr>";
    for (int i = 0; i < rows.size(); ++i) {
        auto row = rows[i];
        if (row["reference"])
            continue;
        auto ch = desk["channels"].getProperty(row["original"].toString(), {});
        double db = ch.getProperty("db", (bool)desk["started"] ? -35. : 0.);
        html += "<tr><td>" + attr(row["output"]) + "</td><td>" + String(db, 1) + "</td><td>" +
                String((double)ch["pan"], 2) + "</td><td>" + ((bool)ch["mute"] ? "Yes" : "No") + "</td></tr>";
    }
    return html + "</table></section><!-- end qianzou-mix -->";
}
String trackId(String original) {
    auto hex = digest(original).substring(0, 32).toUpperCase();
    return "{" + hex.substring(0, 8) + "-" + hex.substring(8, 12) + "-" + hex.substring(12, 16) + "-" +
           hex.substring(16, 20) + "-" + hex.substring(20) + "}";
}
String project(const juce::Array<var> &rows, double pan, double length, const var &mix, const var &music,
               double pad, const Project &song) {
    String s = "<REAPER_PROJECT 0.1 \"QianZou\" 0\n  PANLAW " + String(std::pow(10., pan / 20), 8) + "\n";
    s += "  MASTER_VOLUME " + String(faderGain(mix.getProperty("master", 0.)), 9) + " 0 -1 -1 1\n";
    auto grid = renderGrid(music);
    if (grid.bpm > 0) {
        s += "  TEMPO " + String(grid.bpm, 6) + " " + String(grid.numerator) + " " + String(grid.denominator) +
             "\n";
        if (!grid.changes.empty()) {
            s += "  <TEMPOENVEX\n    ACT 1 -1\n    PT 0 " + String(grid.bpm, 6) + " 1 " +
                 String((grid.denominator << 16) | grid.numerator) + "\n";
            for (auto [bar, bpm] : grid.changes)
                s += "    PT " + String(grid.atBar(bar - 1.) + pad, 9) + " " + String(bpm, 6) + " 1\n";
            s += "  >\n";
        }
    }
    if (song.key.isNotEmpty())
        s += "  <NOTES\n    |Key: " + song.key.replaceCharacters("\r\n", "  ") + "\n  >\n";
    for (size_t i = 0; i < song.markers.size(); ++i) {
        auto &m = song.markers[i];
        s += "  MARKER " + String((int)i + 1) + " " + String(m.at, 9) + " " + rppName(m.name) + " 0 0 1 B\n";
    }
    String family;
    for (int i = 0; i < rows.size(); ++i) {
        auto &r = rows.getReference(i);
        auto f = r["family"].toString();
        auto rgb = r["colour"].toString().getHexValue32();
        int colour = 0x1000000 | ((rgb >> 16) & 255) | (rgb & 0xff00) | ((rgb & 255) << 16);
        if (f != family) {
            family = f;
            s += "  <TRACK\n    NAME " + rppName(f) + "\n    ISBUS 1 1\n    PEAKCOL " + String(colour) +
                 (f == "Originals" ? "\n    MUTESOLO 1 0" : "") + "\n  >\n";
        }
        bool last = i + 1 == rows.size() || rows[i + 1]["family"].toString() != f;
        s += "  <TRACK " + trackId(r["original"].toString()) + "\n    TRACKID " +
             trackId(r["original"].toString()) + "\n    NAME " + rppName(r["output"]) + "\n    ISBUS " +
             String(last ? "2 -1" : "0 0") + "\n    PEAKCOL " + String(colour) + "\n    MUTESOLO " +
             String((bool)r["reference"] || (bool)r["mute"] ||
                            (bool)mix["channels"].getProperty(r["original"].toString(), {})["mute"]
                        ? "1 0"
                        : "0 0") +
             "\n";
        auto quChuJingYin = mix["channels"].getProperty(r["original"].toString(), {});
        s += "    VOLPAN " +
             String(faderGain(quChuJingYin.getProperty("db", mix["started"] && !r["auxiliary"] ? -35. : 0.)), 9) + " " +
             String((double)quChuJingYin.getProperty("pan", 0.), 6) + " -1 -1 1\n";
        if ((bool)r["midi"]) {
            s += "    <ITEM\n      POSITION 0\n      LENGTH " + String(length, 9) +
                 "\n      <SOURCE MIDI\n        HASDATA 1 9600 QN\n";
            auto ticks = [&](double at) { return std::llround(song.beats(at) * 9600.); };
            int64_t lastTick = 0;
            for (int j = 0; j < r["events"].size(); ++j) {
                auto e = r["events"][j];
                double at = e[0];
                auto tick = ticks(at), off = ticks(at + .025);
                s += "        E " + String(tick - lastTick) + " 99 " + String::toHexString((int)r["note"]) + " " +
                     String::toHexString((int)e[1]) + "\n";
                s += "        E " + String(off - tick) + " 89 " + String::toHexString((int)r["note"]) + " 00\n";
                lastTick = off;
            }
            s += "      >\n    >\n  >\n";
            continue;
        }
        auto points = readEnvelope(r["levelEnvelope"]);
        auto piece = [&](double start, double end, double fi, double fo) {
            auto sourceType = r["path"].toString().endsWithIgnoreCase(".flac") ? "FLAC" : "WAVE";
            s += "    <ITEM\n      POSITION " + String(start, 9) + "\n      LENGTH " + String(end - start, 9) +
                 "\n      FADEIN 1 " + String(fi, 9) + " 0\n      FADEOUT 1 " + String(fo, 9) +
                 " 0\n      SOFFS " + String(start - song.tracks[i].mediaStart, 9) + "\n      <SOURCE " + sourceType + "\n        FILE " +
                 rppName(r["path"]) + "\n      >\n";
            if (!points.empty()) {
                s += "      <VOLENV\n        ACT 1 -1\n        VIS 1 1 1\n        VOLTYPE 0\n";
                auto point = [&](double at, double gain) {
                    s += "        PT " + String(at - start, 12) + " " + String(gain, 12) + " 0\n";
                };
                point(start, envelopeGain(points, start));
                for (auto &p : points)
                    if (p.at > start && p.at < end)
                        point(p.at, p.gain);
                point(end, envelopeGain(points, end));
                s += "      >\n";
            }
            s += "    >\n";
        };
        for (auto &c : song.tracks[i].clips)
            piece(c.start, c.end, c.fadeIn, c.fadeOut);
        s += "  >\n";
    }
    return s + ">\n";
}
File inside(const File &root, const String &rel) {
    auto f = root.getChildFile(rel);
    check(!File::isAbsolutePath(rel) && f.isAChildOf(root), "Invalid output path: " + rel);
    for (auto part = f;; part = part.getParentDirectory()) {
        check(!part.isSymbolicLink(), "Output path crosses a link: " + part.getFullPathName());
        if (part == root)
            break;
    }
    return f;
}
File projectTarget(const File &root, const String &logical, const var &oldRecord, bool protectEdits) {
    check(File::createLegalFileName(logical) == logical, "Invalid project filename");
    auto canonical = inside(root, logical), target = canonical;
    auto oldName = oldRecord["path"].toString();
    auto stem = canonical.getFileNameWithoutExtension(), ext = canonical.getFileExtension();
    auto clean = [&](File f) {
        return f.existsAsFile() && f.getFileName() == oldName &&
               juce::SHA256(f).toHexString() == oldRecord["hash"].toString();
    };
    if (canonical.exists() && !clean(canonical) &&
        (protectEdits || !(bool)oldRecord.getProperty("ownsCanonical", oldName == logical))) {
        target = inside(root, stem + " (new render)" + ext);
        if (oldName.startsWith(stem + " (new render)") && oldName.endsWithIgnoreCase(ext) &&
            File::createLegalFileName(oldName) == oldName) {
            auto prior = inside(root, oldName);
            if (clean(prior))
                target = prior;
        }
        if (target.exists() && !clean(target))
            target = target.getNonexistentSibling();
    }
    return target;
}
String rememberProject(var &history, String logical, String name, const File &temp) {
    auto prior = history.getProperty(logical, {}), record = object();
    auto hash = juce::SHA256(temp).toHexString();
    put(record, "ownsCanonical",
        name == logical || (bool)prior.getProperty("ownsCanonical", prior["path"].toString() == logical));
    put(record, "path", name);
    put(record, "hash", hash);
    put(history, logical, record);
    return hash;
}
String projectList(const StringArray &files) {
    String html = "<section id='project-files'><h2>Project files</h2><ul>";
    for (auto &name : files)
        html +=
            "<li><a href=\"../" + attr(juce::URL::addEscapeChars(name, false)) + "\">" + attr(name) + "</a></li>";
    return html + "</ul></section>";
}
struct Publish {
    File scratch;
    std::vector<std::pair<File, File>> installed;
    std::vector<std::pair<File, File>> renamed;
    bool complete = false;
    ~Publish() {
        if (!complete) {
            for (auto it = installed.rbegin(); it != installed.rend(); ++it) {
                if (it->first.existsAsFile())
                    it->first.deleteFile();
                if (it->second.existsAsFile())
                    it->second.moveFileTo(it->first);
            }
            for (auto it = renamed.rbegin(); it != renamed.rend(); ++it)
                it->second.moveFileTo(it->first);
        }
    }
    void renameMedia(const File &from, const File &to) {
        check(!to.exists() && from.moveFileTo(to), "Cannot rename " + from.getFileName());
        renamed.emplace_back(from, to);
    }
    void move(const File &from, const File &to) {
        check(to.getParentDirectory().createDirectory().wasOk(), "Cannot create output folder");
        auto backup = scratch.getChildFile("backup-" + String((int)installed.size()));
        if (to.exists())
            check(to.existsAsFile() && to.moveFileTo(backup), "Cannot replace " + to.getFullPathName());
        installed.emplace_back(to, backup);
        check(from.moveFileTo(to), "Cannot publish " + to.getFullPathName());
    }
};
} // namespace
void writeWaveHeader(juce::OutputStream &out, const juce::MemoryOutputStream &chunks, uint64_t bytes,
                     uint64_t frames) {
    uint64_t size = 4ull + chunks.getDataSize() + 8 + bytes + (bytes & 1);
    bool large = size >= UINT32_MAX;
    out.write(large ? "RF64" : "RIFF", 4);
    out.writeInt(large ? -1 : (int)size);
    out.write("WAVE", 4);
    if (large) {
        out.write("ds64", 4);
        out.writeInt(28);
        out.writeInt64(size + 36);
        out.writeInt64(bytes);
        out.writeInt64(frames);
        out.writeInt(0);
    }
    out.write(chunks.getData(), chunks.getDataSize());
    out.write("data", 4);
    out.writeInt(large ? -1 : (int)bytes);
}
RenderResult renderSession(const Session &session, const Review &input, const Settings &settings,
                           const RenderOptions &requested, std::function<void(double)> progress,
                           const Cancel &cancel) {
    auto s = session;
    if (s.decisionId.isEmpty()) sessionEntry(settings, s).bind(s);
    auto colourFor=[&](const String& f){
        auto it=settings.familyColours.find(f);
        return it==settings.familyColours.end()?familyColour(f):it->second;
    };
    auto o = requested;
    std::optional<Review> liveReview;
    if (o.liveChains && o.dawProject && !o.aaf && !o.liveSet) {
        liveReview = input;
        for (auto &t : liveReview->tracks)
            if (portableChain(value(t.plan["xiaoGuoQiChuanJie"]))) {
                t.plan = copyObject(t.plan);
                put(t.plan, "liveChain", true);
            }
    }
    const auto &review = liveReview ? *liveReview : input;
    if (o.aaf && !o.logic)
        o.bits = 24;
    bool editable = o.reaper || o.dawProject || o.liveSet || o.aaf;
    bool envelope = o.levelEnvelope && !o.liveSet && !o.aaf && (o.reaper || (o.dawProject && o.cubase));
    check(o.destination != File{} && (o.bits == 16 || o.bits == 24 || o.bits == 32),
          "Invalid destination or bit depth");
    check(o.rate == 0 || o.rate == 44100 || o.rate == 48000 || o.rate == 88200 || o.rate == 96000,
          "Unsupported output rate");
    String title = renderTitle(s);
    RenderResult result{o.destination.getChildFile(title)};
    auto root = result.folder;
    check(root != s.trackRoot && !root.isAChildOf(s.trackRoot) && !s.trackRoot.isAChildOf(root),
          "Choose a destination outside the source session");
    check(root.createDirectory().wasOk(), "Cannot create " + root.getFullPathName());
    juce::InterProcessLock lock("QianZou-render-" + fileId(root));
    check(lock.enter(0), "Another render is using this destination");
    for (auto name : {"Audio", "Reference", "Report"})
        check(inside(root, name).createDirectory().wasOk(), "Cannot create " + String(name));
    auto report = inside(root, "Report/report.json");
    auto previous = juce::JSON::parse(report);
    String sessionId = fileId(s.source);
    auto alternative = s.alternative.isEmpty() ? String("Original") : s.alternative;
    check(!report.exists() || (previous["sessionId"].toString() == sessionId &&
                               previous.getProperty("alternative", "Original").toString() == alternative),
          "Destination belongs to another session");
    if (!report.exists())
        for (auto name : {"Report/report.html", "Report/plan.yaml", "Report/mix.json"})
            check(!inside(root, name).exists(), "Unmanaged report already exists: " + String(name));
    std::map<String, var> old, current;
    std::map<String, RenderGroup> groups;
    if (auto *arr = previous["outputs"].getArray())
        for (auto &row : *arr)
            old[row["path"].toString().toLowerCase()] = row;
    std::map<String,String> oldAssets;
    if(auto* assets=previous["assets"].getArray())for(auto& a:*assets)oldAssets[a["path"].toString().toLowerCase()]=a["hash"].toString();
    std::set<String> claimed;
    size_t sessionFrames = 0;
    int rate = o.rate;
    size_t count = 0;
    for (auto &t : review.tracks)
        if (t.enabled && !t.removed && t.joinedTo.isEmpty()) {
            groups[t.sourceGroup].tracks.push_back(&t);
            if (!rate)
                rate = (int)t.data["rate"];
            ++count;
        }
    check(count && rate >= 4000, "No included audio tracks");
    std::map<String, int64_t> sourceEnds;
    for (const auto &t : review.tracks)
        if ((t.enabled && !t.removed) || t.joinedTo.isNotEmpty())
            sourceEnds[t.name] = std::llround(double(t.plan["timelineStart"]) * rate) +
                                 std::llround(double(t.data["samples"]) * rate / double(t.data["rate"]));
    for (const auto &t : review.tracks)
        if (t.enabled && !t.removed && t.joinedTo.isEmpty()) {
            auto end = sourceEnds.at(t.name);
            auto right = sourceEnds.find(t.plan["joinTrack"].toString());
            if (right != sourceEnds.end()) end = std::max(end, right->second);
            auto tail = std::llround(rate * xiaoGuoQiChuanJieTailSeconds(value(t.plan["xiaoGuoQiChuanJie"])));
            sessionFrames = std::max(sessionFrames, size_t(end + tail));
        }
    const auto padding=leadFrames(review.music,rate,o.snapToGrid);
    juce::int64 projectStamp = 0;
    for (const auto &t : review.tracks)
        if (t.plan.hasProperty("timelineStart") && t.data.hasProperty("timeReference")) {
            auto origin = (long double)(juce::int64)t.data["timeReference"] / double(t.data["rate"]) -
                          double(t.plan["timelineStart"]);
            projectStamp = std::max<juce::int64>(0, std::llround(origin * rate) - (juce::int64)padding);
            break;
        }
    const auto length = sessionFrames + padding;
    juce::TemporaryFile tmp(root.getChildFile("staging"));
    auto scratch = tmp.getFile();
    check(scratch.createDirectory().wasOk(), "Cannot create staging folder");
    std::vector<std::pair<File, File>> publish, retire;
    std::map<File,String> projectGuard;
    int fileSerial=0;
    auto queue = [&](String rel) {
        auto temp = scratch.getChildFile("file" + String(fileSerial++) + inside(root,rel).getFileExtension());
        publish.emplace_back(temp, inside(root, rel));
        return temp;
    };
    HunYinQiDesk desk(review, review.mix);
    auto reference = referenceFile(s, review, desk);
    auto timing = referenceTiming(s, review, settings, reference, cancel);
    auto rowPath = [&](const Track &t) {
        if (t.parent.isEmpty() && reference != File{} && s.trackRoot.getChildFile(t.sourceName()) == reference)
            return String("Reference/") + safeName(t.output) + " - aligned.wav";
        return String(s.references.contains(t.name) ? "Reference/" : "Audio/") + safeName(t.output) + ".wav";
    };
    bool bake = !editable || o.quChuJingYinMode != "Clips";
    for (auto &[name, group] : groups) {
        const auto &tracks = group.tracks;
        check(!cancel || !cancel(), "Cancelled");
        String formatKey =
            "QianZou-M6-2|" + String((int)(envelope))+"|" + String(rate) + "|" + String(o.bits) + "|" + String((juce::int64)length) + "|" + String((juce::int64)padding);
        std::map<String, String> own, linked;
        if (projectStamp) formatKey += "|bwf" + String(projectStamp);
        formatKey += "|dc=" + settings.dcMode + "|hpf=" + String(settings.hpfOrder);
        String strips;
        for (auto *t : tracks) {
            auto key = t->name + "|" + t->data["pcmHash"].toString() + "|" + juce::JSON::toString(t->plan, true);
            if (enabled(t->plan["hum"]) || t->plan.hasProperty("joinTrack"))
                key += "|" + settings.humMethod;
            if (enabled(t->plan["gain"]))
                key += "|" + String(settings.maxBoost);
            if(s.trackRoot.getChildFile(t->sourceName())==reference)key+="|ref"+String(timing.offset,9);
            if(enabled(t->plan["xiaoGuoQiChuanJie"]))key+=xiaoGuoQiChuanJieSignature(value(t->plan["xiaoGuoQiChuanJie"]));
            own[t->name] = digest(key);
            if (enabled(t->plan["quChuJingYin"])) {
                auto stages = t->plan.clone();
                stages.getDynamicObject()->removeProperty("gain");
                strips += "|" + digest(t->name + "|" + t->data["pcmHash"].toString() +
                                       juce::JSON::toString(stages, true) + settings.humMethod);
            }
            if (auto link = gainLink(*t); link.isNotEmpty())
                linked[link] += "|" + own[t->name];
            if (auto link = finalGainLink(*t); link.isNotEmpty() && link != gainLink(*t))
                linked[link] += "|" + own[t->name];
            auto file = s.trackRoot.getChildFile(t->sourceName());
            check(file.getSize() == (juce::int64)t->data["size"] &&
                      file.getLastModificationTime().toMilliseconds() == (juce::int64)t->data["mtime"],
                  "Source changed. Analyze " + t->name + " again.");
            for (auto &right : review.tracks)
                if (right.joinedTo == t->name) {
                    auto rhs = s.trackRoot.getChildFile(right.name);
                    check(rhs.getSize() == (juce::int64)right.data["size"] &&
                              rhs.getLastModificationTime().toMilliseconds() == (juce::int64)right.data["mtime"],
                          "Analyze changed source " + right.name + " again.");
                }
        }
        for (auto *t : tracks) {
            auto path = rowPath(*t), key = path.toLowerCase();
            check(claimed.insert(key).second, "Output name collision: " + path);
            auto f = inside(root, path);
            check(!f.exists() || old.count(key) || (oldAssets.count(key) && juce::SHA256(f).toHexString()==oldAssets.at(key)), "Unmanaged file already exists: " + path);
            auto dependencies = formatKey + "|" + own[t->name] + "|" + colourFor(types()[t->classification.type].family);
            if (auto link = gainLink(*t); link.isNotEmpty())
                dependencies += linked[link] + strips;
            if (auto link = finalGainLink(*t); link.isNotEmpty() && link != gainLink(*t))
                dependencies += linked[link] + strips;
            if (enabled(t->plan["quChuJingYin"]))
                dependencies += strips + String((int)bake);
            auto hash = digest(dependencies + "|" + path + "|" + types()[t->classification.type].name + "|" +
                               t->classification.version);
            if (o.onlyChanged && f.existsAsFile() && old[key]["waveform"].isArray() &&
                old[key]["xiaoGuoQiChuanJieNotice"].toString().isEmpty() && old[key]["operations"].isObject() && old[key]["hash"].toString() == hash &&
                (juce::int64)old[key]["bytes"] == f.getSize() &&
                (juce::int64)old[key]["mtime"] == f.getLastModificationTime().toMilliseconds()) {
                current[t->name] = old[key];
                ++result.skipped;
            } else
                group.stems.emplace(t->name, StagedStem{queue(path), hash});
        }
    }
    auto units = renderUnits(groups, review, rate, length, envelope, bake);
    std::vector<uint64_t> bytes;
    for (auto &unit : units) bytes.push_back(unit.bytes);
    auto renderUnit = [&](size_t index, const Cancel &stop) {
        for (auto *group : units[index].groups) {
            for (auto &item : processGroup(s, review, group->tracks, settings, rate, bake, stop, false, envelope)) {
                const auto &t = *item.t;
                check(!stop(), "Cancelled");
                auto stem = group->stems.find(t.name);
                if (stem == group->stems.end())
                    continue;
                if (t.parent.isEmpty() && s.trackRoot.getChildFile(t.sourceName()) == reference) {
                    item.p.audio.clear();
                    item.dry.clear();
                    item.p.audio = alignedReference(reference, rate, length - padding, timing.offset);
                    item.gain = 0;
                    item.p.clips.clear();
                    item.levels = measure(item.p.audio, rate);
                }
                bool takeEnvelope = !item.dry.empty() && (o.bits == 32 || measure(item.dry, rate).peak <= 0);
                if (takeEnvelope)
                    item.p.audio = std::move(item.dry);
                for (auto &ch : item.p.audio) ch.reserve(length);
                if (padding) {
                    for (auto &ch : item.p.audio)
                        ch.insert(ch.begin(), padding, 0.);
                    for (auto &c : item.p.clips) {
                        c.start += padding / (double)rate;
                        c.end += padding / (double)rate;
                    }
                }
                if (item.p.audio.front().size() < length) {
                    for (auto &ch : item.p.audio)
                        ch.resize(length);
                    if (!takeEnvelope)
                        item.levels = measure(item.p.audio, rate);
                }
                auto row = object();
                auto path = rowPath(t);
                auto &kind = types()[t.classification.type];
                put(row, "levelEnvelope",
                    takeEnvelope ? envelopeData(item.ride.points, padding / (double)rate) : var{});
                put(row, "tiaoPingQiResult", item.ride.summary());
                put(row, "tiaoPingQiMode",
                    !enabled(t.plan["tiaoPingQi"])  ? "Bypassed"
                    : item.ride.points.empty()   ? "No correction"
                    : takeEnvelope               ? "Take volume envelope"
                    : enabled(t.plan["xiaoFengQi"]) ? "Printed before Clipper"
                                                 : "Printed");
                put(row, "leadIn", padding / (double)rate);
                if (projectStamp) put(row, "timeReference", projectStamp);
                put(row, "hash", stem->second.hash);
                if (item.devices.isArray()) put(row, "devices", item.devices);
                put(row, "original", t.name);
                put(row,"sourceFile",t.sourceName());put(row,"copyTag",t.copyTag);put(row,"parent",t.parent);
                put(row,"xiaoGuoQiChuanJieNotice",item.fx.notice);put(row,"xiaoGuoQiChuanJieLatencySamples",item.fx.latency);
                if(enabled(t.plan["kuanDu"])){put(row,"copyMonoResidualDb",item.fx.residual);put(row,"combinedMonoChangeDb",item.fx.monoLoss);}
                put(row, "output", t.output);
                put(row, "path", path);
                put(row, "session", title);
                put(row, "type", t.classification.label());
                put(row,"typeName",kind.name);put(row,"version",t.classification.version);
                put(row, "family", kind.family);
                put(row, "colour", colourFor(kind.family));
                put(row, "channels", (int)item.p.audio.size());
                put(row, "gain", item.gain);
                put(row, "xiaoFengQiReductionDb", item.clip.reduction);
                put(row, "clipMakeupDb", item.clip.makeup);
                put(row, "dengHuaQiTrimDb", value(t.plan["dengHuaQi"])["trim"]);
                auto spectral = object();
                for (auto k : {"resonances", "sibilants", "plosives"})
                    put(spectral, k, t.data[k]);
                put(row, "spectralEvents", spectral);
                put(row,"rms",item.levels.rms);
                put(row, "LUFS", item.levels.integrated);
                put(row, "truePeak", item.levels.peak);
                put(row, "operations", t.plan);
                put(row, "reference", t.parent.isEmpty() && (s.references.contains(t.name)||s.trackRoot.getChildFile(t.sourceName())==reference));
                put(row, "stripped", enabled(t.plan["quChuJingYin"]));
                put(row, "clips", clipListData(item.p.clips));
                juce::Array<var> wave;
                for (size_t k = 0; k < 96; ++k) {
                    double peak = 0;
                    for (auto &ch : item.p.audio)
                        for (size_t i = k * length / 96; i < std::min(ch.size(), (k + 1) * length / 96); ++i)
                            peak = std::max(peak, std::abs(ch[i]));
                    wave.add(peak);
                }
                put(row, "waveform", wave);
                auto &dest = stem->second.file;
                writeWave(dest, item.p.audio, rate, o.bits, length, row, takeEnvelope?measure(item.p.audio,rate):item.levels, stop);
                put(row, "bytes", dest.getSize());
                put(row, "mtime", dest.getLastModificationTime().toMilliseconds());
                stem->second.row = std::move(row);
                item.p.audio.clear();
                item.dry.clear();
            }
        }
    };
    size_t done = result.skipped;
    auto finished = [&](size_t index) {
        done += units[index].outputs;
        if (progress)
            progress(.95 * done / count);
    };
    if (done && progress) progress(.95 * done / count);
    auto threads = o.forceSerial ? 1 : std::max(1u, std::thread::hardware_concurrency());
    if (!bytes.empty()) {
        auto budget = dspGroupBudget(1280ull << 20, *std::max_element(bytes.begin(), bytes.end()));
        runRenderJobs(bytes, threads, budget, cancel, renderUnit, finished);
    }
    check(!cancel || !cancel(), "Cancelled");
    for (auto &[name, group] : groups) {
        for (auto *t : group.tracks) {
            auto stem = group.stems.find(t->name);
            if (stem == group.stems.end()) continue;
            auto notice = stem->second.row["xiaoGuoQiChuanJieNotice"].toString();
            if (notice.isNotEmpty()) result.xiaoGuoQiChuanJieNotices.add(t->output + "   " + notice);
            current[t->name] = std::move(stem->second.row);
            ++result.written;
        }
    }
    auto meta = object();
    juce::Array<var> rows;
    for (auto &t : review.tracks)
        if (current.count(t.name)) {
            auto row=current[t.name];
            put(row,"classificationReason",t.classification.reason);
            StringArray warnings;for(auto& w:t.warnings)warnings.add(w.name+" · "_js+w.detail);
            put(row,"warnings",var(warnings));rows.add(row);
        }
    auto projectRows = rows;
    juce::Array<var> assets;
    auto addAsset = [&](String rel, auto create) {
        check(!cancel || !cancel(), "Cancelled");
        check(claimed.insert(rel.toLowerCase()).second, "Generated media name collision: " + rel);
        auto f = inside(root, rel);
        auto key = rel.toLowerCase();
        String expected = oldAssets.count(key) ? oldAssets.at(key) : String{};
        if (expected.isEmpty() && old.count(key) && f.existsAsFile() &&
            f.getSize() == (juce::int64)old[key]["bytes"] &&
            f.getLastModificationTime().toMilliseconds() == (juce::int64)old[key]["mtime"])
            expected = juce::SHA256(f).toHexString();
        check(!f.exists() || (!expected.isEmpty() && juce::SHA256(f).toHexString() == expected),
              "Generated media was edited or already exists: " + rel);
        auto temp = queue(rel);
        create(temp);
        auto record = object();
        put(record, "path", rel);
        put(record, "hash", juce::SHA256(temp).toHexString());
        assets.add(record);
        if (o.onlyChanged && f.existsAsFile() && expected == record["hash"].toString())
            publish.pop_back();
    };
    auto assetRow = [&](String name, String family, String path, bool mute) {
        auto row = object();
        put(row, "original", name);
        put(row, "output", name);
        put(row, "family", family);
        put(row, "path", path);
        put(row, "colour", colourFor(family));
        put(row, "auxiliary", true);
        put(row, "mute", mute);
        put(row, "leadIn", padding / (double)rate);
        if (projectStamp) put(row, "timeReference", projectStamp);
        put(row, "session", title);
        return row;
    };
    String referencePath;
    for (auto &row : rows)
        if (auto *devices = row["devices"].getArray())
            for (auto &device : *devices)
                addAsset(device["path"], [&](File temp) {
                    juce::MemoryBlock bytes;
                    check(bytes.fromBase64Encoding(device["preset"].toString()) && bytes.getSize() >= 48 &&
                          std::memcmp(bytes.getData(), "VST3", 4) == 0, "Cannot export VST3 preset");
                    check(temp.replaceWithData(bytes.getData(), bytes.getSize()), "Cannot write VST3 preset");
                });
    if (o.originals) {
        for (const auto &t : review.tracks) {
            if (t.parent.isNotEmpty() || t.removed || (!t.enabled && t.joinedTo.isEmpty())) continue;
            auto source = s.trackRoot.getChildFile(t.name);
            auto sameRate = double(t.data["rate"]) == rate;
            auto rel = "Originals/" + t.name.replaceCharacter('\\', '/');
            if (!sameRate && !rel.endsWithIgnoreCase(".wav")) rel += ".wav";
            auto row = assetRow(source.getFileName(), "Originals", rel, false);
            put(row, "original", "Originals/" + t.name);
            if (t.data.hasProperty("timeReference"))
                put(row, "timeReference", (juce::int64)std::llround((long double)(juce::int64)t.data["timeReference"] *
                                                                   rate / double(t.data["rate"])));
            put(row, "channels", t.data["channels"]);
            put(row, "mediaStart", (padding + std::llround(double(t.plan["timelineStart"]) * rate)) / double(rate));
            put(row, "mediaDuration", std::llround(double(t.data["samples"]) * rate / double(t.data["rate"])) / double(rate));
            addAsset(rel, [&](File temp) {
                if (sameRate) check(source.copyFileTo(temp), "Cannot copy original " + t.name);
                else {
                    double sr;
                    auto inputAudio = readAudio(source, sr);
                    auto audio = resample(inputAudio, sr, rate, cancel);
                    writeWave(temp, audio, rate, 32, audio.front().size(), row, measure(audio, rate), cancel);
                }
            });
            projectRows.add(row);
        }
    }
    for (auto &row : rows)
        if (s.trackRoot.getChildFile(row["original"].toString()) == reference)
            referencePath = row["path"].toString();
    if (reference.existsAsFile()) {
        auto rel = "Reference/Original/" + safeName(reference.getFileNameWithoutExtension()) + "." +
                   reference.getFileExtension().substring(1);
        addAsset(rel, [&](File temp) { check(reference.copyFileTo(temp), "Cannot preserve reference original"); });
        if (referencePath.isEmpty()) {
            referencePath = "Reference/" + safeName(reference.getFileNameWithoutExtension()) + " - aligned.wav";
            auto row = assetRow("Aligned reference", "Reference", referencePath, true);
            put(row, "reference", true);
            addAsset(referencePath, [&](File temp) {
                auto a = alignedReference(reference, rate, length - padding, timing.offset);
                put(row, "channels", (int)a.size());
                for (auto &ch : a)
                    ch.insert(ch.begin(), padding, 0.);
                writeWave(temp, a, rate, o.bits, length, row, measure(a, rate), cancel);
            });
            projectRows.add(row);
        }
    }
    if (o.click && clickAvailable(review.music)) {
        String rel = "Reference/Click.wav";
        auto row = assetRow("Click", "Reference", rel, true);
        auto ticks = beatFrames(review.music, rate, length, padding, o.snapToGrid);
        addAsset(rel, [&](File tmp) {
            auto a = tickAudio(length, rate, ticks, false);
            writeWave(tmp, a, rate, o.bits, length, row, measure(a, rate), cancel);
        });
        projectRows.add(row);
    }
    juce::Array<var> midiRows;
    if (o.drumMidi || o.spikes) {
        std::set<String> sources;
        int tom = 0;
        std::vector<const Track *> drums;
        for (auto &t : review.tracks)
            if (t.parent.isEmpty() && current.count(t.name) &&
                StringArray{"Kick", "Snare", "Tom"}.contains(types()[t.classification.type].name)) {
                if (sources.insert(t.sourceGroup).second)
                    drums.push_back(&t);
                else if (t.classification.version == "In" || t.classification.version == "Top")
                    for (auto &primary : drums)
                        if (primary->sourceGroup == t.sourceGroup)
                            primary = &t;
            }
        std::stable_sort(drums.begin(), drums.end(), [](auto *a, auto *b) {
            if (a->classification.type != b->classification.type)
                return a->classification.type < b->classification.type;
            return (double)value(a->plan["hpf"])["hz"] > (double)value(b->plan["hpf"])["hz"];
        });
        std::map<String, int> counts;
        for (auto *t : drums) {
            check(!cancel || !cancel(), "Cancelled");
            String kind = types()[t->classification.type].name;
            int note = drumNote(kind, tom);
            if (kind == "Tom")
                ++tom;
            int index = ++counts[kind];
            String name = kind + ((index > 1 || kind == "Tom") ? " " + String(index) : String{});
            auto a = prepareAudio(s, *t, rate, settings, true, cancel);
            auto hits = drumHits(a.audio, rate, kind);
            std::vector<int64_t> times;
            for (auto h : hits)
                times.push_back(padding + h.frame);
            if (o.drumMidi)
                for (bool weak : {false, true}) {
                    std::vector<DrumHit> selected;
                    for (auto h : hits)
                        if (h.doubtful == weak)
                            selected.push_back(h);
                    if (weak && selected.empty())
                        continue;
                    String label = name + " MIDI" + (weak ? " - doubtful" : "");
                    String rel = "Drum MIDI/" + label + ".mid";
                    auto row = assetRow(label, "Drum MIDI", rel, weak);
                    put(row, "midi", true);
                    put(row, "note", note);
                    juce::Array<var> events;
                    for (auto h : selected)
                        events.add(juce::Array<var>{(h.frame + padding) / (double)rate, h.velocity});
                    put(row, "events", events);
                    addAsset(rel, [&](File temp) {
                        writeDrumMidi(temp, selected, note, rate, padding, renderGrid(review.music));
                    });
                    midiRows.add(row);
                }
            if (o.spikes) {
                auto label = name + " spikes", rel = "Audio/" + label + ".wav";
                auto row = assetRow(label, "Spikes", rel, true);
                addAsset(rel, [&](File temp) {
                    auto spikes = tickAudio(length, rate, times, true);
                    writeWave(temp, spikes, rate, o.bits, length, row, measure(spikes, rate), cancel);
                });
                projectRows.add(row);
            }
        }
    }
    int pos = 0;
    while (pos < projectRows.size() && projectRows[pos]["family"].toString() == "Drums and percussion")
        ++pos;
    for (auto row : midiRows)
        projectRows.insert(pos++, row);
    put(meta, "outputs", rows);
    put(meta, "rate", rate);
    put(meta, "lengthSamples", (juce::int64)length);
    put(meta, "markers", sessionMarkers(review.music, review.mix));
    put(meta, "gridLeadInSeconds", padding / (double)rate);
    auto deskState = review.mix.isObject() ? review.mix.clone() : object();
    // Copies can have channel entries before the miniMix has ever been opened.
    put(deskState, "opened", review.mix.getProperty("opened", review.mix.hasProperty("started")));
    if (!(bool)deskState["opened"])
        if (auto *entries = deskState["channels"].getDynamicObject())
            for (auto &p : entries->getProperties())
                if (auto *channel = p.value.getDynamicObject()) channel->removeProperty("db");
    put(meta, "desk", deskState);
    auto mixValues = cuHunState(cuHunDesk(cuHunTracks(meta, review), meta, review.cuHun));
    put(deskState, "channels", mixValues["channels"]);
    put(deskState, "master", mixValues["master"]);
    auto song =
        makeProject(root, projectRows, review.music, deskState, rate, o.bits, length / (double)rate,
                    padding / (double)rate, o.quChuJingYinMode, o.splitParts.value_or((bool)review.music["fixed"]));
    auto dawSong = song;
    for (size_t j = 0; j < song.tracks.size(); ++j) {
        auto &t = song.tracks[j];
        bool mono = o.aaf && !o.logic && !t.midi && t.channels > 1 && t.family != "Originals";
        bool printed = o.dawProject && !o.cubase && !t.envelope.empty();
        if (!mono && !printed)
            continue;
        auto src = inside(root, t.path);
        for (auto &move : publish)
            if (move.second == src) {
                src = move.first;
                break;
            }
        double sr = 0;
        auto audio = readAudio(src, sr);
        check(sr == rate && (int)audio.size() == t.channels, "Generated stem format changed");
        const auto &row = projectRows.getReference((int)j);
        if (mono)
            for (int ch = 0; ch < t.channels; ++ch) {
                String rel = "Audio/AAF/" + safeName(t.name) +
                             (ch == 0   ? ".L"
                              : ch == 1 ? ".R"
                                        : "." + String(ch + 1)) +
                             ".wav";
                t.monoPaths.add(rel);
                addAsset(rel, [&](File tmp) {
                    Audio lane{audio[ch]};
                    writeWave(tmp, lane, rate, o.bits, length, row, measure(lane, rate), cancel);
                });
            }
        if (printed) {
            auto rel = "Audio/DAWproject/" + safeName(t.name) + ".wav";
            dawSong.tracks[j].path = rel;
            addAsset(rel, [&](File tmp) {
                applyRide(audio, rate, t.envelope);
                writeWave(tmp, audio, rate, o.bits, length, row, measure(audio, rate), cancel);
            });
        }
    }
    for (auto &[key, row] : old)
        if (!claimed.count(key)) {
            auto path = row["path"].toString();
            auto leaf = path.fromLastOccurrenceOf("/", false, false);
            check((path == "Audio/" + leaf || path == "Reference/" + leaf) && safeName(leaf) == leaf &&
                      leaf.endsWithIgnoreCase(".wav"),
                  "Invalid prior output manifest");
            auto f = inside(root, path);
            if (f.existsAsFile()) {
                auto dest = inside(root, "Audio/Old/" + leaf).getNonexistentSibling();
                retire.emplace_back(f, dest);
            }
        }
    for (int i = 0; i < previous["assets"].size(); ++i) {
        auto record = previous["assets"][i];
        auto rel = record["path"].toString();
        if (claimed.count(rel.toLowerCase()))
            continue;
        check(rel.startsWith("Drum MIDI/") || rel.startsWith("Reference/") || rel.startsWith("Audio/") ||
              rel.startsWith("Originals/") || rel.startsWith("Presets/"),
              "Invalid generated media manifest");
        auto f = inside(root, rel);
        if (f.existsAsFile() && juce::SHA256(f).toHexString() == record["hash"].toString()) {
            auto archived = rel.startsWith("Presets/") || rel.startsWith("Originals/") ? rel : f.getFileName();
            retire.emplace_back(f, inside(root, "Audio/Old/" + archived).getNonexistentSibling());
        }
    }
    put(meta, "deskTrackIds", true);
    put(meta, "panLaw", o.panLaw);
    put(meta, "desk", deskState);
    put(meta, "assets", assets);
    put(meta, "drums", midiRows);
    put(meta, "referencePath", referencePath);
    put(meta, "referenceOffset", timing.offset);
    put(meta, "referenceAlignment", timing.description());
    put(meta, "lengthSamples", (juce::int64)length);
    put(meta, "quChuJingYinMode", o.quChuJingYinMode);
    put(meta, "quChuJingYinBaked", !editable || o.quChuJingYinMode != "Clips");
    StringArray path;
    for (auto stage : processingPath)
        path.add(stage.key);
    put(meta, "tempo", review.music["bpm"]);
    put(meta, "key", review.music["key"]);
    put(meta, "signalPath", var(path));
    put(meta, "sessionId", sessionId);
    put(meta, "alternative", alternative);
    put(meta, "session", title);
    put(meta, "outputs", rows);
    put(meta, "rate", rate);
    put(meta, "bits", o.bits);
    auto write = [&](const String &rel, const String &text) {
        check(queue(rel).replaceWithText(text, false, false, "\n"), "Cannot write " + rel);
    };
    auto history = previous["projectFiles"].isObject() ? previous["projectFiles"].clone() : object();
    if (previous.hasProperty("project")) {
        auto entry = history.getProperty(title + ".rpp", {});
        if (!entry.isObject())
            entry = object();
        put(entry, "path", previous["project"]);
        put(entry, "hash", previous["projectHash"]);
        put(history, title + ".rpp", entry);
    }
    StringArray writtenProjects;
    auto stage = [&](String logical, auto writer) {
        check(!cancel || !cancel(), "Cancelled");
        auto oldRecord = history.getProperty(logical, {});
        auto target = projectTarget(root, logical, oldRecord, o.protectEdits);
        projectGuard[target] = target.existsAsFile() ? juce::SHA256(target).toHexString() : String{};
        auto name = target.getFileName();
        auto tmp = queue(name);
        writer(tmp);
        check(tmp.getSize() > 0, "Empty project file: " + name);
        auto hash = rememberProject(history, logical, name, tmp);
        writtenProjects.add(name);
        if (logical.endsWithIgnoreCase(".rpp")) {
            put(meta, "project", name);
            put(meta, "projectHash", hash);
        }
    };
    if (o.reaper)
        stage(title + ".rpp", [&](File tmp) {
            check(tmp.replaceWithText(project(projectRows, o.panLaw, song.duration, deskState, review.music,
                                              padding / (double)rate, song),
                                      false, false, "\n"),
                  "Cannot write Reaper project");
        });
    const bool writeArchive =
        o.dawProject && o.cubase &&
        std::any_of(song.tracks.begin(), song.tracks.end(), [](const auto &t) { return !t.envelope.empty(); });
    if (o.dawProject) {
        stage(title + ".dawproject", [&](File tmp) { writeDawProject(tmp, dawSong); });
        if (writeArchive)
            stage(title + " - tiaoPingQi.xml", [&](File tmp) { writeTrackArchive(tmp, song); });
    }
    if (o.liveSet)
        stage(title + ".als", [&](File tmp) { writeLiveSet(tmp, song); });
    if (o.aaf) {
        stage(title + ".aaf", [&](File tmp) { writeAaf(tmp, song); });
        stage(title + ".mid", [&](File tmp) { writeProjectMidi(tmp, song); });
    }
    juce::Array<var> timeline;
    for (int i = 0; i < projectRows.size(); ++i) {
        auto record = object();
        const auto &row = projectRows.getReference(i);
        for (auto key : {"original", "output", "family", "colour", "path", "channels", "midi", "events", "note",
                         "reference", "auxiliary", "mute", "stripped", "clips", "levelEnvelope","hash","parent","copyTag",
                         "devices", "mediaStart", "mediaDuration"})
            if (row.hasProperty(key))
                put(record, key, row[key]);
        put(record, "dawPath", dawSong.tracks[i].path);
        put(record, "monoPaths", var(song.tracks[i].monoPaths));
        timeline.add(record);
    }
    put(meta, "projectTimeline", timeline);
    put(meta, "projectMusic", review.music);
    put(meta, "splitParts", o.splitParts.value_or((bool)review.music["fixed"]));
    put(meta, "projectFiles", history);
    put(meta, "writtenProjects", var(writtenProjects));
    put(meta, "aafBeta", o.aaf);
    String html =
        "<!doctype html><meta charset=utf-8><title>" + attr(title) + "</title><h1>" + attr(title) + "</h1>";
    html += projectList(writtenProjects);
    if (writeArchive)
        html += "<p>In Cubase choose File &gt; Import &gt; DAWproject. For editable Leveler curves, import the "
                "supplied Leveler XML using File &gt; Import &gt; Track Archive, then replace the corresponding "
                "flat vocal events. Keep only one copy audible.</p>";
    else if (o.dawProject && o.cubase)
        html += "<p>In Cubase choose File &gt; Import &gt; DAWproject. The shared WAVs contain the rendered "
                "audio.</p>";
    if (o.liveSet)
        html += "<p>In Live choose File &gt; Open Live Set. Keep Audio and Reference beside the set. The Leveler "
                "is printed.</p>";
    if (o.aaf)
        html += "<p>AAF beta: external PCM SourceMobs, edit slots and descriptive markers. Constant gain and pan "
                "are stored as AAF operations. The embedded class dictionary is incomplete and DAW-native "
                "automation mapping is unverified. DAW import is unverified. Import the AAF as session data and "
                "the companion MIDI for tempo, metre, markers and drums. The Leveler is printed.</p>";
    if (o.aaf && !o.logic)
        html += "<p>Pro Tools delivery uses 24-bit PCM and separate mono WAVs for stereo channels.</p>";
    for(auto row:midiRows)html+="<p>"+attr(row["output"])+": "+String(row["events"].size())+" notes, mapped from pre-gate attacks and peak strength.</p>";
    if(reference.existsAsFile())html+="<p>"+attr(timing.description())+"</p>";
    if (padding) html+="<p>Grid lead-in "+String(padding/(double)rate,6)+" s</p>";
    for (auto &r : rows) {
        if(r["copyTag"].toString().isNotEmpty())html+="<p>"+attr(r["copyTag"])+" of "+attr(r["sourceFile"])+".</p>";
        if(r.hasProperty("copyMonoResidualDb"))html+="<p>WIDTH: copy residual in mono "+String((double)r["copyMonoResidualDb"],1)+" dB; original plus copy "+String((double)r["combinedMonoChangeDb"],1)+" dB.</p>";
        if(r["xiaoGuoQiChuanJieNotice"].toString().isNotEmpty())html+="<p>"+attr(r["xiaoGuoQiChuanJieNotice"])+"</p>";
        html += "<section><h2>" + attr(r["output"]) + "</h2><p>" + attr(r["type"]) + " | " +
                r["channels"].toString() + " ch | Gain " + String((double)r["gain"], 2) + " dB | " +
                String((double)r["LUFS"], 2) + " LUFS | " + String((double)r["truePeak"], 2) +
                " dBTP</p><svg width=\"384\" height=\"32\" viewBox=\"0 0 96 32\"><path stroke=\"#317e74\" d=\"";
        int x = 0;
        for (auto &v : *r["waveform"].getArray()) {
            double y = 15 * std::min(1., (double)v);
            html += "M" + String(x) + " " + String(16 - y, 1) + "v" + String(2 * y, 1) + " ";
            ++x;
        }
        html += "\"/></svg><p>Clipper reduction " + String((double)r["xiaoFengQiReductionDb"],1) + " dB; peak makeup " + String((double)r["clipMakeupDb"],1) + " dB. EQ balance trim " + String((double)r["dengHuaQiTrimDb"],1) + " dB. Measured "+String(r["spectralEvents"]["resonances"].size())+" resonances, "+String(r["spectralEvents"]["sibilants"].size())+" sibilant events and "+String(r["spectralEvents"]["plosives"].size())+" plosives.</p><ul>";
        for (auto &op : r["operations"].getDynamicObject()->getProperties())
            if (op.value.hasProperty("reason"))
                html += "<li>" + attr(displayText(stageName(op.name.toString()))) + " (" + (enabled(op.value) ? "on" : "off") + ") " +
                        attr(op.value["reason"]) + "</li>";
        html+="</ul><p>"+attr(r["classificationReason"])+"</p><ul>";
        if(auto* warnings=r["warnings"].getArray())
            for(auto& w:*warnings)html+="<li>"+attr(w)+"</li>";
        html += "</ul><p>Leveler: "+attr(r["tiaoPingQiMode"])+". "+attr(r["tiaoPingQiResult"])+"</p></section>";
    }
    StringArray verbatim{attr(title)};for(auto& row:rows){verbatim.add(attr(row["output"]));verbatim.add(attr(row["sourceFile"]));}
    for(auto& name:writtenProjects)verbatim.add(attr(name));
    if (o.htmlReport)
        write("Report/report.html", displayHtml(html+mixSheet(rows,deskState),verbatim));
    else if (auto priorHtml = inside(root, "Report/report.html"); priorHtml.existsAsFile() &&
             (bool)previous.getProperty("htmlReport", true))
        retire.emplace_back(priorHtml, scratch.getChildFile("previous.html"));
    put(meta, "htmlReport", o.htmlReport);
    put(mixValues, "sessionId", sessionId);
    write("Report/mix.json", juce::JSON::toString(mixValues));
    write("Report/plan.yaml", juce::JSON::toString(meta));
    write("Report/report.json", juce::JSON::toString(meta));
    for (auto &t : review.tracks)
        if ((t.enabled && !t.removed) || t.joinedTo.isNotEmpty()) {
            auto f = s.trackRoot.getChildFile(t.sourceName());
            check(f.getSize() == (juce::int64)t.data["size"] &&
                      f.getLastModificationTime().toMilliseconds() == (juce::int64)t.data["mtime"],
                  "Source changed during render: " + t.name);
        }
    check(!cancel || !cancel(), "Cancelled");
    Publish transaction{scratch};
    for (auto &[from, to] : publish) {
        if (projectGuard.contains(to)) {
            auto onDisk = to.existsAsFile() ? juce::SHA256(to).toHexString() : String{};
            check(onDisk == projectGuard.at(to),
                  "A project changed while rendering. Render again to keep both versions.");
        }
        transaction.move(from, to);
    }
    // The old audio is also staged for rollback until all moves succeed.
    std::vector<std::pair<File, File>> moved;
    try {
        for (auto &[from, to] : retire) {
            check(to.getParentDirectory().createDirectory().wasOk() && from.moveFileTo(to),
                  "Cannot archive " + from.getFileName());
            moved.emplace_back(to, from);
        }
        auto location = object();
        put(location, "folder", result.folder.getFullPathName());
        check(saveJson(stateFile(settings, s).withFileExtension(".render.json"), location),
              "Could not save session state");
    } catch (...) {
        for (auto &[to, from] : moved)
            to.moveFileTo(from);
        throw;
    }
    transaction.complete = true;
    if (progress)
        progress(1);
    return result;
}
bool cuHunProjectsEdited(const File &folder, const var &manifest) {
    if (auto *files = manifest["projectFiles"].getDynamicObject())
        for (auto &p : files->getProperties()) {
            auto name = p.value["path"].toString();
            if (auto *written = manifest["writtenProjects"].getArray(); written && !written->contains(name)) continue;
            if (File::createLegalFileName(name) != name) return true;
            auto file = folder.getChildFile(name);
            if (!file.existsAsFile() || juce::SHA256(file).toHexString() != p.value["hash"].toString()) return true;
        }
    if (!manifest["projectFiles"].isObject() && manifest["project"].toString().isNotEmpty()) {
        auto name = manifest["project"].toString();
        return File::createLegalFileName(name) != name ||
               juce::SHA256(folder.getChildFile(name)).toHexString() != manifest["projectHash"].toString();
    }
    return false;
}
bool saveCuHun(const File &folder, const var &mix, bool sendLevels, String &error,
               const std::function<bool()> &saveSession, const var &expectedManifest) {
    try {
        juce::InterProcessLock lock("QianZou-render-" + fileId(folder));
        check(lock.enter(0), "Render folder is busy");
        auto manifest = inside(folder, "Report/report.json");
        auto meta = juce::JSON::parse(manifest);
        check(meta["outputs"].isArray(), "Missing render report");
        if (expectedManifest.isObject())
            check(juce::JSON::toString(expectedManifest) == juce::JSON::toString(meta),
                  "The render changed. Reopen the Rough mix.");
        if (mix.hasProperty("sessionId"))
            check(mix["sessionId"] == meta["sessionId"], "Mix belongs to another session");
        String filename = meta["project"].toString();
        juce::TemporaryFile scratch(folder.getChildFile("mix-update"));
        auto staging = scratch.getFile();
        check(staging.createDirectory().wasOk(), "Cannot stage project update");
        std::vector<std::pair<File, File>> updates;
        std::map<File, String> guards;
        auto history = meta["projectFiles"].isObject() ? meta["projectFiles"].clone() : object();
        auto desk = copyObject(meta["desk"]);
        if (sendLevels) {
            put(desk, "channels", mix["channels"]);
            put(desk, "master", mix["master"]);
        }
        auto parts = mix["parts"];
        auto oldParts = meta["markers"];
        bool markersChanged = parts.isArray() && parts.size() != oldParts.size();
        for (int i = 0; i < parts.size() && !markersChanged; ++i)
            markersChanged = std::abs(double(parts[i]["at"]) - double(oldParts[i]["at"])) > 1.e-9 ||
                             parts[i]["name"] != oldParts[i]["name"] || parts[i]["id"] != oldParts[i]["id"];
        if (markersChanged) {
            put(meta, "markers", parts);
            put(desk, "markers", parts);
            put(desk, "markersEdited", true);
            desk.getDynamicObject()->removeProperty("markerBasis");
        }
        std::vector<std::pair<File, File>> media;
        std::map<String, String> headings;
        for (auto &row : *meta["outputs"].getArray()) {
            if (row["reference"]) continue;
            auto id = row["original"].toString(), oldName = row["output"].toString();
            auto name = mix["channels"].getProperty(id, {})["output"].toString();
            if (name.isEmpty() || name == oldName) continue;
            check(safeName(name) == name && !name.containsAnyOf("\r\n\t"), "Invalid WAV name");
            auto oldPath = row["path"].toString(), newPath = "Audio/" + name + ".wav";
            check(oldPath == "Audio/" + safeName(oldName) + ".wav", "Unexpected rendered WAV path");
            auto from = inside(folder, oldPath), to = inside(folder, newPath);
            check(from.existsAsFile(), "WAV name is already in use or the source is missing");
            media.emplace_back(from, to);
            put(row, "output", name);
            put(row, "path", newPath);
            auto channels = copyObject(desk["channels"]);
            auto channel = copyObject(channels.getProperty(id, {}));
            put(channel, "output", name);
            put(channels, id, channel);
            put(desk, "channels", channels);
            headings.emplace(oldName, name);
            if (auto *timeline = meta["projectTimeline"].getArray())
                for (auto &item : *timeline)
                    if (item["original"].toString() == id && item["path"].toString() == oldPath) {
                        put(item, "output", name);
                        put(item, "path", newPath);
                        if (item["dawPath"].toString() == oldPath) put(item, "dawPath", newPath);
                    }
        }
        bool structural = markersChanged || !media.empty();
        check(!structural || meta["projectTimeline"].isArray() ||
              (meta["writtenProjects"].size() == 0 && filename.isEmpty()),
              "Render the session again to update track names or markers in this project");
        auto mixStage = staging.getChildFile("mix.json");
        auto savedMix = copyObject(mix);
        put(savedMix, "sessionId", meta["sessionId"]);
        check(saveJson(mixStage, savedMix), "Cannot stage Rough mix");
        Publish tx{staging};
        auto finish = [&] {
            tx.move(mixStage, inside(folder, "Report/mix.json"));
            check(!saveSession || saveSession(), "Cannot save session changes");
            tx.complete = true;
        };
        if (!sendLevels && !structural) {
            finish();
            return true;
        }
        if (filename.isNotEmpty() && !structural) {
            check(filename.endsWithIgnoreCase(".rpp") && File::createLegalFileName(filename) == filename,
                  "No rendered Reaper project");
            auto f = inside(folder, filename);
            check(f.existsAsFile(), "Rendered project is missing");
            juce::MemoryBlock bytes;
            check(f.loadFileAsData(bytes), "Cannot read Reaper project");
            String original = String::createStringFromData(bytes.getData(), (int)bytes.getSize()),
                   fingerprint = juce::SHA256(bytes).toHexString();
            std::map<String, String> legacyIds;
            auto rows = meta["outputs"];
            if (!(bool)meta["deskTrackIds"])
                for (int i = 0; i < rows.size(); ++i) {
                    auto row = rows[i];
                    legacyIds[row["path"].toString().replaceCharacter('\\', '/').toLowerCase()] =
                        trackId(row["original"].toString());
                }
            auto channels = mix["channels"];
            std::map<String, var> ids;
            if (auto *obj = channels.getDynamicObject())
                for (auto &p : obj->getProperties())
                    ids[trackId(p.name.toString())] = p.value;
            auto lines = StringArray::fromLines(original);
            int depth = 0, start = -1;
            String guid;
            std::set<String> updated;
            auto field = [&](String line, String key, const StringArray &replacements) {
                int pos = line.indexOf(key) + key.length();
                for (auto token : replacements) {
                    while (pos < line.length() && juce::CharacterFunctions::isWhitespace(line[pos]))
                        ++pos;
                    int end = pos;
                    while (end < line.length() && !juce::CharacterFunctions::isWhitespace(line[end]))
                        ++end;
                    check(end > pos, "Invalid Reaper mix field");
                    line = line.replaceSection(pos, end - pos, token);
                    pos += token.length();
                }
                return line;
            };
            for (int i = 0; i < lines.size(); ++i) {
                auto l = lines[i].trim();
                if (depth == 1 && l.startsWith("<TRACK") && (l.length() == 6 || l[6] == ' ')) {
                    start = i;
                    guid = l.fromFirstOccurrenceOf(" ", false, false).trim();
                }
                if (depth == 2 && start >= 0 && l.startsWith("TRACKID "))
                    guid = l.fromFirstOccurrenceOf(" ", false, false).trim();
                if (start >= 0 && l.startsWith("FILE ") && !legacyIds.empty()) {
                    auto media = l.substring(5).unquoted().replaceCharacter('\\', '/').toLowerCase();
                    if (legacyIds.count(media))
                        guid = legacyIds[media];
                }
                if (depth == 2 && start >= 0 && l == ">") {
                    if (ids.count(guid)) {
                        auto ch = ids[guid];
                        bool vol = false, mute = false;
                        int nested = 0;
                        for (int j = start + 1; j < i; ++j) {
                            auto rec = lines[j].trim();
                            if (!nested && rec.startsWith("VOLPAN ")) {
                                lines.set(j,
                                          field(lines[j], "VOLPAN",
                                                {String(faderGain(ch["db"]), 9), String((double)ch["pan"], 6)}));
                                vol = true;
                            }
                            if (!nested && rec.startsWith("MUTESOLO ")) {
                                lines.set(j, field(lines[j], "MUTESOLO", {(bool)ch["mute"] ? "1" : "0"}));
                                mute = true;
                            }
                            if (rec.startsWith("<"))
                                ++nested;
                            else if (rec == ">")
                                --nested;
                        }
                        check(vol && mute && updated.insert(guid).second, "Track mix fields missing or ambiguous");
                    }
                    start = -1;
                }
                if (depth == 1 && l.startsWith("MASTER_VOLUME "))
                    lines.set(i, field(lines[i], "MASTER_VOLUME", {String(faderGain(mix["master"]), 9)}));
                if (l.startsWith("<"))
                    ++depth;
                else if (l == ">")
                    --depth;
            }
            check(depth == 0 && updated.size() == ids.size(),
                  "The rendered tracks could not be identified in this project");
            auto projectFile = staging.getChildFile("project");
            check(projectFile.replaceWithText(lines.joinIntoString(original.contains("\r\n") ? "\r\n" : "\n"),
                                              false, false, nullptr),
                  "Cannot stage Reaper mix");
            if (meta["projectHash"].toString() == fingerprint)
                put(meta, "projectHash",
                    rememberProject(history, folder.getFileName() + ".rpp", filename, projectFile));
            guards[f] = fingerprint;
            updates.emplace_back(projectFile, f);
        }
        auto list = meta["writtenProjects"];
        StringArray names;
        if (auto *rows = meta["projectTimeline"].getArray()) {
            int rate = meta["rate"];
            check(rate > 0, "Missing render sample rate");
            auto song = makeProject(folder, *rows, meta["projectMusic"], desk, rate, (int)meta["bits"],
                                    (juce::int64)meta["lengthSamples"] / (double)rate, meta["gridLeadInSeconds"],
                                    meta["quChuJingYinMode"].toString(), meta["splitParts"]);
            auto dawSong = song;
            for (int i = 0; i < rows->size(); ++i) {
                auto &row = rows->getReference(i);
                dawSong.tracks[i].path = row["dawPath"].toString();
                auto stems = row["monoPaths"];
                for (int j = 0; j < stems.size(); ++j)
                    song.tracks[i].monoPaths.add(stems[j].toString());
            }
            for (int i = 0; i < list.size(); ++i) {
                auto name = list[i].toString();
                auto ext = name.fromLastOccurrenceOf(".", true, false);
                if (ext != ".aaf" && ext != ".als" && ext != ".dawproject" &&
                    !(structural && (ext == ".rpp" || ext == ".xml" || ext == ".mid"))) {
                    names.add(name);
                    continue;
                }
                auto logical = folder.getFileName() + (ext == ".xml" ? " - tiaoPingQi.xml" : ext);
                auto dest = projectTarget(folder, logical, history.getProperty(logical, {}), true);
                guards[dest] = dest.existsAsFile() ? juce::SHA256(dest).toHexString() : String{};
                auto tmp = staging.getChildFile("mix" + ext);
                if (ext == ".rpp") {
                    check(tmp.replaceWithText(project(*rows, meta["panLaw"], song.duration, desk,
                              meta["projectMusic"], meta["gridLeadInSeconds"], song), false, false, "\n"),
                          "Cannot stage Reaper project");
                    put(meta, "project", dest.getFileName());
                } else if (ext == ".xml")
                    writeTrackArchive(tmp, song);
                else if (ext == ".mid")
                    writeProjectMidi(tmp, song);
                else if (ext == ".aaf")
                    writeAaf(tmp, song);
                else if (ext == ".als")
                    writeLiveSet(tmp, song);
                else
                    writeDawProject(tmp, dawSong);
                updates.emplace_back(tmp, dest);
                names.add(dest.getFileName());
                auto hash = rememberProject(history, logical, dest.getFileName(), tmp);
                if (ext == ".rpp") put(meta, "projectHash", hash);
            }
            put(meta, "writtenProjects", var(names));
        }
        check(!updates.empty() || (structural && list.size() == 0 && filename.isEmpty()), "No rendered DAW project to update");
        put(meta, "projectFiles", history);
        put(meta, "desk", desk);
        auto info = staging.getChildFile("report");
        check(saveJson(info, meta), "Cannot stage manifest");
        auto plan=staging.getChildFile("plan");
        check(info.copyFileTo(plan), "Cannot stage updated render plan");
        auto htmlFile = inside(folder, "Report/report.html"), htmlStage = scratch.getFile().getChildFile("html");
        auto html = htmlFile.loadFileAsString();
        for (int at = 0; !headings.empty();) {
            int start = html.indexOf(at, "<section><h2>");
            if (start < 0) break;
            start += 13;
            int end = html.indexOf(start, "</h2>");
            if (end < 0) break;
            at = end;
            for (auto &[oldName, name] : headings)
                if (html.substring(start, end) == attr(oldName)) {
                    auto escaped = attr(name);
                    html = html.replaceSection(start, end-start, escaped);
                    at = start + escaped.length();
                    break;
                }
        }
        auto listStart = html.indexOf("<section id='project-files'>");
        auto listEnd = listStart >= 0 ? html.indexOf(listStart, "</section>") : -1;
        if (!names.isEmpty() && listEnd >= 0)
            html = html.replaceSection(listStart, listEnd + 10 - listStart, displayHtml(projectList(names),names));
        StringArray trackNames;for(auto& r:*meta["outputs"].getArray())trackNames.add(attr(r["output"]));
        auto sheet = displayHtml(mixSheet(meta["outputs"], desk),trackNames);
        auto begin = html.indexOf("<section id='qianzou-mix'>");
        String endTag = "<!-- end qianzou-mix -->";
        auto end = begin >= 0 ? html.indexOf(begin, endTag) : -1;
        if (begin >= 0 && end >= 0)
            html = html.replaceSection(begin, end + endTag.length() - begin, sheet);
        else
            html += sheet;
        bool writeHtml = meta.getProperty("htmlReport", htmlFile.existsAsFile());
        if (writeHtml) check(htmlStage.replaceWithText(html, false, false, nullptr), "Cannot stage mix sheet");
        // Stage every old name first, including case-only renames and swaps.
        for (size_t i = 0; i < media.size(); ++i)
            tx.renameMedia(media[i].first, staging.getChildFile("stem-" + String((juce::int64)i)));
        for (size_t i = 0; i < media.size(); ++i)
            tx.renameMedia(staging.getChildFile("stem-" + String((juce::int64)i)), media[i].second);
        for (auto &[tmp, dest] : updates) {
            check((dest.existsAsFile() ? juce::SHA256(dest).toHexString() : String{}) == guards.at(dest),
                  "Project changed while sending the mix");
            tx.move(tmp, dest);
        }
        tx.move(plan,inside(folder,"Report/plan.yaml"));
        tx.move(info, manifest);
        if (writeHtml) tx.move(htmlStage, htmlFile);
        finish();
        return true;
    } catch (const std::exception &e) {
        error = String::fromUTF8(e.what());
        return false;
    }
}
bool sendCuHun(const File &folder, const var &mix, String &error) {
    return saveCuHun(folder, mix, true, error);
}
std::vector<StemAudio> renderMixGroup(const Session &s, const Review &r, const Track &t, const Settings &prefs,
                                      int rate, const Cancel &cancel) {
    std::vector<StemAudio> result;
    for (auto &item : processGroup(s, r, groupOf(r, t), prefs, rate, true, cancel))
        result.push_back({item.t->name, std::move(item.p.audio), std::move(item.p.clips),item.fx.notice,item.fx.monoLoss});
    return result;
}
static void cropAudition(Audition &out, double seconds, double start, bool wholeTrack = false) {
    size_t n = std::min(out.before[0].size(), out.after[0].size()),
           span = std::min(n, (size_t)std::round(seconds * out.rate));
    size_t best = 0;
    double sum = 0, max = -1;
    for (size_t i = 0; start < 0 && i < n; ++i) {
        for (auto &s : out.before) {
            sum += s[i] * s[i];
            if (i >= span)
                sum -= s[i - span] * s[i - span];
        }
        if (i + 1 >= span && sum > max) {
            best = i + 1 - span;
            max = sum;
        }
    }
    if (start >= 0)
        best = (size_t)std::clamp(std::round(start * out.rate), 0., (double)(n - span));
    // Average the energy of overlapping short-term BS.1770 windows on the audition itself.
    auto loud = [&](const Audio &a) {
        size_t width = std::min(span, (size_t)(3 * out.rate)), hop = (size_t)out.rate;
        double energy = 0;
        int used = 0;
        for (size_t i = 0; width && i + width <= span; i += hop) {
            Audio w;
            for (auto &c : a)
                w.emplace_back(c.begin() + best + i, c.begin() + best + i + width);
            auto m = measure(w, out.rate);
            double db = width >= 3 * out.rate ? m.shortMax : m.integrated;
            if (db > silenceDb) {
                energy += std::pow(10., db / 10);
                ++used;
            }
        }
        return used ? powerDb(energy / used) : silenceDb;
    };
    auto a = loud(out.before), b = loud(out.after);
    if (a > silenceDb && b > silenceDb)
        out.yinLiangPiPeiGain = std::pow(10., std::clamp(a - b, -36., 36.) / 20);
    if (!wholeTrack) {
        out.start = best / out.rate;
        for (auto *audio : {&out.before, &out.after})
            for (auto &s : *audio)
                s = std::vector<double>(s.begin() + best, s.begin() + best + span);
    }
}
Audition preview(const Session &session, const Review &review, const Track &selected, const Settings &settings,
                 double seconds, int outputRate, double from, bool wholeTrack, const Cancel &cancel,
                 const AuditionStream *stream) {
    const Track *target = &selected;
    if (selected.joinedTo.isNotEmpty())
        for (auto &t : review.tracks)
            if (t.name == selected.joinedTo)
                target = &t;
    Audition out;
    out.rate = outputRate;
    if (!out.rate)
        for (const auto &t : review.tracks)
            if (t.enabled && !t.removed && t.joinedTo.isEmpty()) {
                out.rate = t.data["rate"];
                break;
            }
    if (!out.rate)
        out.rate = target->data["rate"];
    check(out.rate >= 4000 && out.rate <= 768000 && seconds > 0, "Invalid audition rate or duration");
    auto placement = std::llround(double(selected.plan["timelineStart"]) * out.rate);
    auto original = session.trackRoot.getChildFile(selected.sourceName());
    std::function<void(const Audio &)> ready;
    if (stream) ready = [&](const Audio &audio) {
        auto length = int64_t(audio.front().size()) - placement;
        if (length <= 0 || (cancel && cancel())) return;
        auto first = std::clamp<int64_t>(std::llround(stream->position() * out.rate), 0, length - 1);
        auto n = std::min<int64_t>(length - first, std::max(1LL, std::llround(seconds * out.rate)));
        Audition region;
        region.rate = out.rate;
        region.start = first / out.rate;
        region.before = readAudioWindow(original, int(out.rate), first, size_t(n));
        for (const auto &lane : audio)
            region.after.emplace_back(lane.begin() + placement + first, lane.begin() + placement + first + n);
        cropAudition(region, seconds, 0., true);
        out.yinLiangPiPeiGain = region.yinLiangPiPeiGain;
        region.before.clear();
        stream->publish(std::move(region));
    };
    auto items = processGroup(session, review, groupOf(review, *target), settings, out.rate, true, cancel,
                              false, false, false, false, target->name, ready);
    for (auto &item : items)
        if (item.t->name == target->name) {
            out.notice=item.fx.notice;
            out.after = std::move(item.p.audio);
            break;
        }
    check(!out.after.empty(), "Preview unavailable");
    if (placement > 0)
        for (auto &lane : out.after) lane.erase(lane.begin(), lane.begin() + std::min(lane.size(), size_t(placement)));
    if (stream) return out;
    double originalRate = 0;
    out.before = readAudio(original, originalRate);
    if (originalRate != out.rate) out.before = resample(out.before, originalRate, out.rate, cancel);
    if (xiaoGuoQiChuanJieTailSeconds(value(target->plan["xiaoGuoQiChuanJie"])) > 0)
        for (auto &lane : out.before)
            lane.resize(std::max(lane.size(), out.after.front().size()));
    cropAudition(out, seconds, from, wholeTrack);
    return out;
}
std::map<String, int> stripClipCounts(const Session &s, const Review &r, const Settings &prefs, int rate,
                                      const Cancel &cancel) {
    std::map<String, std::vector<Clip>> clips;
    std::map<String, int> counts;
    if (!rate) rate = mixSampleRate(r);
    for (const auto &t : r.tracks) {
        auto op = t.plan["quChuJingYin"];
        if (t.removed || t.fxCopy || t.joinedTo.isNotEmpty() || !(enabled(op) || (bool)value(op)["offered"])) continue;
        if (cancel && cancel()) return {};
        try {
            auto prepared = prepareAudio(s, t, rate, prefs, false, cancel);
            clips[t.name] = enabled(op) ? std::move(prepared.clips)
                                        : quChuJingYinClips(prepared.audio, rate, value(op));
        } catch (const std::exception &) {
            if (cancel && cancel()) return {};
            counts[t.name] = -2;
        }
    }
    for (const auto &t : r.tracks) {
        if (!clips.count(t.name)) continue;
        auto combined = clips.at(t.name);
        auto peers = t.parent.isEmpty() ? groupOf(r, t) : copyPeers(r, t);
        for (auto *peer : peers)
            if (peer->name != t.name && enabled(peer->plan["quChuJingYin"]) && clips.count(peer->name)) {
                const auto &other = clips.at(peer->name);
                combined.insert(combined.end(), other.begin(), other.end());
            }
        counts[t.name] = (int)mergeClips(std::move(combined)).size();
    }
    return counts;
}
Audio xiaoGuoQiChuanJieListeningSection(const Session& s,const Review& review,const Track& selected,const Settings& prefs,int rate,double seconds,double from){
    const Track* t=&selected;if(selected.joinedTo.isNotEmpty())for(auto& row:review.tracks)if(row.name==selected.joinedTo)t=&row;
    auto items=processGroup(s,review,groupOf(review,*t),prefs,rate,true,{},false,false,false,true);
    for(auto& row:items)if(row.t->name==t->name){auto& a=row.p.audio;if(a.empty())break;
        size_t n=a.front().size(),len=std::min(n,(size_t)std::llround(std::clamp(seconds,3.,40.)*rate));double energy=0,best=-1;size_t start=0;
        for(size_t i=0;i<n;++i){for(auto& ch:a){energy+=ch[i]*ch[i];if(i>=len)energy-=ch[i-len]*ch[i-len];}
            if(i+1>=len&&energy>best){best=energy;start=i+1-len;}}
        if(from>=0)start=(size_t)std::clamp(std::round(from*rate),0.,(double)(n-len));
        for(auto& ch:a)ch=std::vector<double>(ch.begin()+start,ch.begin()+start+len);return std::move(a);
    }throw std::runtime_error("No input for the selected FX chain");
}
TiaoPingQiAudition tiaoPingQiAudition(const Session &s, const Review &r, const Track &t, const Settings &prefs) {
    TiaoPingQiAudition out;
    out.sound.rate = mixSampleRate(r);
    auto groups = processGroup(s, r, groupOf(r, t), prefs, out.sound.rate, true, {}, false, false, true);
    for (auto &item : groups)
        if (item.t->name == t.name) {
            out.sound.before = std::move(item.dry);
            out.sound.after = std::move(item.p.audio);
            out.ride = std::move(item.ride);
        }
    check(!out.sound.before.empty(), "Select the primary track of a joined pair");
    auto b = measure(out.sound.before, out.sound.rate), a = measure(out.sound.after, out.sound.rate);
    if (b.integrated > silenceDb && a.integrated > silenceDb)
        out.sound.yinLiangPiPeiGain = std::pow(10., std::clamp(b.integrated - a.integrated, -36., 36.) / 20.);
    return out;
}
DengHuaQiAudition processAudition(const Session &s, const Review &r, const Track &t, const Settings &prefs,
                             bool clipping, const var &source, double start, double seconds,
                             const Cancel &cancel) {
    DengHuaQiAudition result;
    auto &out = result.sound;
    const Track *primary = &t;
    for (auto &other : r.tracks)
        if (other.name == t.joinedTo)
            primary = &other;
    out.rate = mixSampleRate(r);
    check(out.rate >= 4000 && out.rate <= 768000 && seconds > 0, "Invalid monitoring format");
    for (bool after : {false, true}) {
        auto copy = r;
        for (auto &mic : copy.tracks) {
            mic.plan = mic.plan.clone();
            if (!after) {
                if (clipping)
                    put(mic.plan, "xiaoFengQi", {});
                else
                    for (auto key : {"hpf", "lpf", "dengHuaQi"})
                        put(mic.plan, key, {});
            }
        }
        auto group = groupOf(copy, *primary);
        auto items = processGroup(s, copy,group, prefs, out.rate, true, cancel, !clipping);
        auto &bus = after ? out.after : out.before;
        for (auto &item : items) {
            bool main = item.t->name == primary->name;
            if (!main && (clipping || !(bool)source["enabled"]))
                continue;
            if (after && main)
                result.clip = item.clip;
            auto &audio = item.p.audio;
            if (audio.empty())
                continue;
            double gain =
                (bool)source["enabled"] && !clipping
                    ? std::pow(10.,
                               std::clamp((double)source["levels"].getProperty(item.t->name, 0.), -60., 12.) / 20.)
                    : 1.;
            if (bus.empty()) {
                bus = std::move(audio);
                if (gain != 1)
                    for (auto &ch : bus)
                        for (auto &x : ch)
                            x *= gain;
            } else {
                size_t n = std::max(bus[0].size(), audio[0].size());
                if (audio.size() > bus.size())
                    bus.resize(audio.size(), bus.front());
                for (size_t c = 0; c < bus.size(); ++c) {
                    bus[c].resize(n);
                    auto &in = audio[std::min(c, audio.size() - 1)];
                    for (size_t i = 0; i < in.size(); ++i)
                        bus[c][i] += gain * in[i];
                }
            }
        }
    }
    check(!out.before.empty() && !out.after.empty(), "No audio in the selected source");
    cropAudition(out, seconds, start);
    result.before = measure(out.before, out.rate);
    result.after = measure(out.after, out.rate);
    if (!clipping) {
        result.beforeSpectrum = auditionSpectrum(out.before);
        result.afterSpectrum = auditionSpectrum(out.after);
    }
    return result;
}
} // namespace qianzou
