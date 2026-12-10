#include "RenderMedia.h"
#include "TiaoPingQi.h"
#include "HunYinQi.h"
#include "XiaoGuoQiChuanJie.h"
#include <numeric>
#include <bit>
#include <filesystem>
#include <stdexcept>
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif JUCE_MAC
#include <mach/mach.h>
#elif JUCE_LINUX
#include <unistd.h>
#endif
namespace qianzou {
namespace {
void require(bool valid, const String &msg) {
    if (!valid)
        throw std::runtime_error(msg.toStdString());
}
void checkCancel(const Cancel &cancel) { require(!cancel || !cancel(), "Cancelled"); }
uint64_t freeMemory() {
#if JUCE_WINDOWS
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    if (GlobalMemoryStatusEx(&m))
        return m.ullAvailPhys;
#elif JUCE_MAC
    vm_statistics64_data_t vm{};
    auto count = static_cast<mach_msg_type_number_t>(HOST_VM_INFO64_COUNT);
    auto host = mach_host_self();
    vm_size_t pageSize = 0;
    const auto ok = host_page_size(host, &pageSize) == KERN_SUCCESS &&
        host_statistics64(host, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm), &count) == KERN_SUCCESS;
    mach_port_deallocate(mach_task_self(), host);
    if (ok) return (uint64_t(vm.free_count) + vm.inactive_count) * pageSize;
#elif JUCE_LINUX
    for (const auto &line : StringArray::fromLines(File("/proc/meminfo").loadFileAsString()))
        if (line.startsWith("MemAvailable:"))
            return uint64_t(line.fromFirstOccurrenceOf(":", false, false).trim().getLargeIntValue()) * 1024;
    auto pages = sysconf(_SC_AVPHYS_PAGES), bytes = sysconf(_SC_PAGESIZE);
    if (pages > 0 && bytes > 0) return uint64_t(pages) * uint64_t(bytes);
#endif
    return uint64_t(juce::SystemStats::getMemorySizeInMegabytes()) << 20;
}
void budget(uint64_t wanted, const Cancel &cancel, const std::function<void(bool)> &notice) {
    // Leave 25% of currently available RAM for the OS, audio device and the section still playing.
    bool waiting = false;
    while (wanted > freeMemory() * .75) {
        if (!notice)
            throw std::runtime_error("Insufficient available memory for this section");
        if (!waiting)
            notice(true);
        waiting = true;
        checkCancel(cancel);
        juce::Thread::sleep(150);
    }
    if (waiting)
        notice(false);
}
String sha(const String &s) { return juce::SHA256(s.toRawUTF8(), s.getNumBytesAsUTF8()).toHexString(); }
struct Spool {
    File file;
    int before = 0, after = 0;
    int64_t n = 0;
    double monoChange=0;
    std::vector<Clip> clips;
};
Spool describe(const File &stem) {
    Spool info{stem};
    auto meta = juce::JSON::parse(stem.withFileExtension("json"));
    info.before = meta["before"];
    info.after = meta["after"];
    info.n = (juce::int64)meta["frames"];info.monoChange=meta["monoChange"];
    if (info.before < 1 || info.after < 1 || info.before + info.after > 128 || info.n < 0 ||
        info.n > INT64_MAX / (8 * (info.before + info.after)) || !stem.existsAsFile() ||
        stem.getSize() != info.n * 8 * (info.before + info.after))
        return {};
    if (auto *clips = meta["clips"].getArray())
        for (auto &v : *clips)
            if (v.size() == 4)
                info.clips.push_back({v[0], v[1], v[2], v[3]});
    return info;
}
void writeSpool(const File &file, Audio before, const StemAudio &stem, const Cancel &cancel) {
    juce::TemporaryFile temp(file);
    auto out = temp.getFile().createOutputStream();
    require(out != nullptr, "Cannot write mixer cache");
    size_t length = std::max(before[0].size(), stem.after[0].size());
    std::array<double, 4096> zeros{};
    for (auto *audio : {static_cast<const Audio *>(&before), &stem.after})
        for (auto &c : *audio) {
            checkCancel(cancel);
            require(out->write(c.data(), c.size() * sizeof(double)), "mixer cache is full");
            for (size_t i = c.size(); i < length; i += zeros.size())
                require(out->write(zeros.data(), std::min(zeros.size(), length - i) * 8), "mixer cache is full");
        }
    out->flush();
    require(out->getStatus().wasOk(), "mixer cache write failed");
    out.reset();
    require(temp.overwriteTargetFileWithTemporary(), "Cannot publish Mixer audio");
    auto m = object();
    put(m, "before", (int)before.size());
    put(m, "after", (int)stem.after.size());
    put(m, "frames", (juce::int64)length);put(m,"monoChange",stem.monoChange);
    juce::Array<var> cs;
    for (auto &c : stem.clips)
        cs.add(juce::Array<var>{c.start, c.end, c.fadeIn, c.fadeOut});
    put(m, "clips", cs);
    require(saveJson(file.withFileExtension("json"), m), "Cannot publish mixer cache metadata");
}
Audio original(const Session &s, const Track &t, int rate) {
    double sr = 0;
    auto a = readAudio(s.trackRoot.getChildFile(t.sourceName()), sr);
    if (sr != rate)
        a = resample(a, sr, rate);
    if (auto other = t.plan["joinTrack"].toString(); other.isNotEmpty() && a.size() == 1) {
        auto b = readAudio(s.trackRoot.getChildFile(other), sr);
        if (sr != rate)
            b = resample(b, sr, rate);
        auto n = std::max(a.front().size(), b.front().size());
        a.front().resize(n);
        b.front().resize(n);
        a.push_back(std::move(b.front()));
    }
    return a;
}
Audio slice(juce::FileInputStream &in, const Spool &src, int channel, int count, int64_t start, size_t n) {
    Audio out(count, std::vector<double>(n));
    auto readable = (size_t)std::clamp<int64_t>(src.n - start, 0, (int64_t)n);
    for (auto &c : out) {
        if (readable) {
            require(in.setPosition((channel * src.n + start) * 8) &&
                        in.read(c.data(), (int)readable * 8) == readable * 8,
                    "Incomplete mixer cache");
        }
        ++channel;
    }
    return out;
}
Audio referenceBlock(juce::AudioFormatReader &ref, double start, size_t frames, int rate) {
    Audio out;
    auto pos = (juce::int64)std::llround(start * ref.sampleRate);
    int n = juce::roundToInt(frames * ref.sampleRate / rate);
    juce::AudioBuffer<float> raw(std::min(2, (int)ref.numChannels), std::max(n, 1));
    raw.clear();
    int skip = (int)std::clamp<juce::int64>(-pos, 0, n);
    if (skip < n)
        require(ref.read(&raw, skip, n - skip, std::max<juce::int64>(0, pos), true, true),
                "Reference read failed");
    for (int ch = 0; ch < raw.getNumChannels(); ++ch)
        out.emplace_back(raw.getReadPointer(ch), raw.getReadPointer(ch) + n);
    if (rate != ref.sampleRate)
        out = resample(out, ref.sampleRate, rate);
    for (auto &ch : out)
        ch.resize(frames);
    return out;
}
} // namespace
Review cuHunTracks(const var &manifest, const Review &source) {
    Review r;
    r.music = object();
    auto rows = manifest["outputs"];
    for (int j = 0; j < rows.size(); ++j) {
        auto row = rows[j];
        if ((bool)row["reference"])
            continue;
        Track t;
        t.name = row["original"].toString(); t.parent=row["parent"].toString(); t.copyTag=row["copyTag"].toString();t.plan=row["operations"];
        t.classification = classify(t.name);
        for (auto &original : source.tracks)
            if (original.name == t.name) {
                t.classification = original.classification;
                break;
            }
        if (auto id = findType(row["typeName"].toString()); id >= 0) {
            t.classification.type = id;
            t.classification.version = row["version"].toString();
        }
        t.output = row["output"].toString();
        t.outputNumber = t.output.getIntValue();
        t.hunYinQi = true;
        t.data = object();
        put(t.data, "samples", manifest["lengthSamples"]);
        put(t.data, "rate", manifest["rate"]);
        put(t.data, "channels", row["channels"]);
        put(t.data, "rms", row.getProperty("rms", row["LUFS"]));
        put(t.data, "waveMax", row["waveform"]);
        put(t.data, "waveMin", row["waveform"]);
        r.tracks.push_back(std::move(t));
    }
    return r;
}
HunYinQiDesk cuHunDesk(const Review &r, const var &manifest, const var &saved) {
    auto base = manifest["desk"];
    HunYinQiDesk desk(r, base);
    std::map<String, double> levels;
    for (const auto &t : r.tracks)
        levels[t.name] = t.data["rms"];
    for (auto &c : desk.channels)
        c.needsStart = !base["channels"].getProperty(c.id, {}).hasProperty("db");
    desk.startFaders(levels);
    for (auto &c : desk.channels) {
        auto entry = base["channels"].getProperty(c.id, {});
        auto edits = saved["channels"].getProperty(c.id, {});
        c.db = edits.getProperty("db", c.db);
        c.pan = edits.getProperty("pan", entry.getProperty("pan", c.pan));
        if(c.panLocked)c.pan=0;
        c.mute = edits.getProperty("mute", entry.getProperty("mute", c.copy));
        c.needsStart = false;
    }
    desk.master = saved.getProperty("master", base["master"]);
    desk.started = true;
    desk.reference.clear();
    desk.parts.clear();
    auto parts = manifest["markers"];
    for (int i = 0; i < parts.size(); ++i)
        desk.parts.push_back(
            {(double)parts[i]["at"] + (double)manifest["gridLeadInSeconds"], parts[i]["name"].toString()});
    desk.stretch = {0, desk.duration};
    return desk;
}
var cuHunState(const HunYinQiDesk &desk) {
    auto state = object(), channels = object();
    for (auto &c : desk.channels) {
        auto e = object();
        put(e, "db", c.db);
        put(e, "pan", c.pan);
        put(e, "mute", c.mute);
        put(channels, c.id, e);
    }
    put(state, "master", desk.master);
    put(state, "channels", channels);
    return state;
}
void prepareCuHunSection(const File &root, const var &manifest, const SectionUpdate &publish, const Cancel &cancel,
                         std::function<void(bool)> notice, String referenceChoice, const Settings *prefs) {
    struct Stem {
        String id;
        std::unique_ptr<juce::AudioFormatReader> reader;
        std::vector<Clip> clips;
        std::vector<GainPoint> envelope;
        bool quChuJingYin = false;
    };
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::vector<Stem> stems;
    auto section = std::make_shared<HunYinQiSection>();
    int rate = manifest["rate"];
    auto length = (juce::int64)manifest["lengthSamples"];
    require(rate > 0 && length > 0, "Invalid rendered session");
    section->rate = rate;
    section->stretch = {0, length / (double)rate};
    section->referenceInfo = manifest["referenceAlignment"].toString();
    auto open = [&](String path) {
        auto f = root.getChildFile(path);
        require(f.isAChildOf(root) && !path.contains("..") && !File::isAbsolutePath(path),
                "Invalid rendered audio path");
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(f));
        require(reader && reader->sampleRate == rate && reader->lengthInSamples >= length,
                "Missing or changed rendered audio: " + path);
        return reader;
    };
    auto rows = manifest["outputs"];
    uint64_t channels = 0;
    for (int i = 0; i < rows.size(); ++i) {
        auto row = rows[i];
        if ((bool)row["reference"])
            continue;
        auto &stem = stems.emplace_back();
        stem.id = row["original"].toString();
        stem.reader = open(row["path"].toString());
        stem.quChuJingYin = (bool)row["stripped"] && !(bool)manifest["quChuJingYinBaked"];
        auto clips = row["clips"];
        for (int j = 0; j < clips.size(); ++j)
            stem.clips.push_back({clips[j][0], clips[j][1], clips[j][2], clips[j][3]});
        stem.envelope = readEnvelope(row["levelEnvelope"]);
        channels += std::min(2u, stem.reader->numChannels);
    }
    auto path = manifest["referencePath"].toString();
    std::unique_ptr<juce::AudioFormatReader> ref;
    double offset = 0;
    if (File::isAbsolutePath(referenceChoice) && prefs) {
        Session source;
        source.source = source.trackRoot = root;
        Review mix;
        for (int i = 0; i < rows.size(); ++i) {
            auto row = rows[i];
            if (row["reference"])
                continue;
            Track tr;
            tr.name = row["path"].toString();
            tr.classification = classify(row["original"].toString());
            mix.tracks.push_back(std::move(tr));
        }
        File chosen(referenceChoice);
        ref.reset(formats.createReaderFor(chosen));
        require(ref != nullptr, "Cannot open selected reference");
        auto timing = referenceTiming(source, mix, *prefs, chosen, cancel);
        offset = timing.offset;
        section->referenceInfo = timing.description();
    } else if (referenceChoice != "-" && path.isNotEmpty())
        ref = open(path);
    if (ref)
        channels += 2;
    budget((length + 4ull * rate) * channels * 8, cancel, notice);
    section->renderedOverview.resize(1024);
    for (juce::int64 pos = 0; pos < length;) {
        checkCancel(cancel);
        int n = (int)std::min<juce::int64>(length - pos, (pos ? 4 : 2) * rate);
        auto block = std::make_shared<HunYinQiBlock>();
        block->rate = rate;
        block->frames = n;
        block->start = pos / (double)rate;
        auto read = [&](juce::AudioFormatReader &reader) {
            int nc = std::min(2, (int)reader.numChannels);
            juce::AudioBuffer<float> buf(nc, n);
            require(reader.read(&buf, 0, n, pos, true, true), "Rendered WAV read failed");
            Audio audio;
            for (int c = 0; c < nc; ++c)
                audio.emplace_back(buf.getReadPointer(c), buf.getReadPointer(c) + n);
            return audio;
        };
        for (auto &s : stems) {
            checkCancel(cancel);
            auto audio = read(*s.reader);
            if (s.quChuJingYin) {
                auto clips = s.clips;
                for (auto &c : clips) {
                    c.start -= block->start;
                    c.end -= block->start;
                }
                applyClips(audio, rate, clips);
            }
            auto points = s.envelope;
            for (auto &p : points)
                p.at -= block->start;
            applyRide(audio, rate, points);
            block->stems.push_back({s.id, {}, std::move(audio), s.clips});
        }
        Audio sum(2, std::vector<double>(n));
        for (auto &stem : block->stems)
            for (int i = 0; i < n; ++i) {
                sum[0][i] += stem.after.front()[i];
                sum[1][i] += stem.after.back()[i];
            }
        for (int i = 0; i < n; ++i) {
            auto &peak = section->renderedOverview[(pos + i) * section->renderedOverview.size() / length];
            peak = std::max(peak, .5 * (sum[0][i] * sum[0][i] + sum[1][i] * sum[1][i]));
        }
        if (ref)
            block->reference = referenceBlock(*ref, block->start + offset, n, rate);
        pos += n;
        section->ready = (size_t)pos;
        section->blocks.push_back(block);
        publish(std::make_shared<HunYinQiSection>(*section));
    }
}
int mixSampleRate(const Review &r) {
    for (auto &t : r.tracks)
        if (t.enabled && !t.removed && t.joinedTo.isEmpty())
            return (int)t.data["rate"];
    return 48000;
}
std::vector<double> songOverview(const Session &s, const Review &r, const Cancel &cancel) {
    // Sum signed channels first so out-of-phase microphones cancel in the overview as they do in the song.
    struct Source {
        std::unique_ptr<juce::AudioFormatReader> reader;
        juce::AudioBuffer<float> block;
    };
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::vector<Source> sources;
    double rate = 0, duration = 0;
    for (auto &t : r.tracks)
        if (t.parent.isEmpty() && (t.enabled || t.hunYinQi) && !t.removed) {
            auto *reader = formats.createReaderFor(s.trackRoot.getChildFile(t.sourceName()));
            require(reader != nullptr, "Cannot read " + t.name);
            sources.emplace_back().reader.reset(reader);
            rate = std::max(rate, reader->sampleRate);
            duration = std::max(duration, reader->lengthInSamples / reader->sampleRate);
        }
    int64_t frames = std::llround(duration * rate);
    std::vector<double> peaks(1024);
    for (int64_t start = 0; start < frames; start += 4096) {
        checkCancel(cancel);
        int n = (int)std::min<int64_t>(4096, frames - start);
        double sum[2][4096]{};
        for (auto &src : sources) {
            auto &reader = *src.reader;
            double ratio = reader.sampleRate / rate, offset = start * ratio;
            auto first = (int64_t)std::floor(offset);
            if (first >= reader.lengthInSamples)
                continue;
            double frac = offset - first;
            int needed = 2 + (int)std::floor(frac + (n - 1) * ratio);
            int channels = std::min(2, (int)reader.numChannels);
            src.block.setSize(channels, needed, false, false, true);
            require(reader.read(&src.block, 0, needed, first, true, true), "Cannot read song overview");
            for (int c = 0; c < 2; ++c) {
                auto *samples = src.block.getReadPointer(std::min(c, channels - 1));
                for (int j = 0; j < n; ++j) {
                    double at = frac + j * ratio;
                    int i = (int)at;
                    sum[c][j] += std::lerp((double)samples[i], (double)samples[i + 1], at - i);
                }
            }
        }
        for (int j = 0; j < n; ++j) {
            auto &bin = peaks[(size_t)((start + j) * peaks.size() / frames)];
            bin = std::max(bin, .5 * (sum[0][j] * sum[0][j] + sum[1][j] * sum[1][j]));
        }
    }
    return peaks;
}
File referenceFile(const Session &s, const Review &r, const HunYinQiDesk &desk) {
    if (desk.reference == "-")
        return {};
    if (File::isAbsolutePath(desk.reference))
        return File(desk.reference);
    for (auto name : s.references)
        if (name.endsWithIgnoreCase(".wav"))
            return s.trackRoot.getChildFile(name);
    if (!s.references.isEmpty())
        return s.trackRoot.getChildFile(s.references[0]);
    for (auto &t : r.tracks)
        if (types()[t.classification.type].name == "Mix")
            return s.trackRoot.getChildFile(t.sourceName());
    return {};
}
std::shared_ptr<const HunYinQiSection> prepareSection(const Session &s, const Review &r, const HunYinQiDesk &requested,
                                                 const Settings &prefs, int rate, Stretch stretch,
                                                 const SectionUpdate &publish, const Cancel &cancel,
                                                 std::function<void(bool)> notice) {
    require(rate >= 4000 && rate <= 768000 && stretch.start >= 0 && stretch.length > 0, "Invalid Mixer stretch");
    auto dir = prefs.cache.getChildFile("hunYinQi");
    require(dir.createDirectory().wasOk(), "Cannot create mixer cache");
    std::map<String, const Track *> tracks;
    for (auto &t : r.tracks)
        tracks[t.name] = &t;
    auto desk=requested;
    for(auto& c:requested.channels){auto* t=tracks.at(c.id);if(!t->fxCopy||!enabled(t->plan["kuanDu"]))continue;
        if(std::none_of(desk.channels.begin(),desk.channels.end(),[&](auto& other){return other.id==t->parent;})){
            HunYinQiChannel parent;parent.id=t->parent;desk.channels.push_back(std::move(parent));
        }
    }
    std::vector<int> order(desk.channels.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(),
                     [&](int a, int b) { return desk.channels[a].solo > desk.channels[b].solo; });
    StringArray xiaoGuoQiChuanJieNotices; juce::TemporaryFile failedSpools(dir.getChildFile("failed-section"));
    std::map<String, Spool> paths;
    size_t total = (size_t)std::llround(stretch.length * rate);
    uint64_t sectionBytes = total * 8ull * 2;
    for (auto i : order) {
        auto *t = tracks.at(desk.channels[i].id);
        sectionBytes +=
            total * 8ull * 2 * std::max((int)t->data["channels"], t->plan.hasProperty("joinTrack") ? 2 : 1);
    }
    budget(sectionBytes, cancel, notice);
    // Global gain, hum fits and zero-phase filters depend on the whole take. Cache that M2 pass once per group.
    for (auto i : order) {
        checkCancel(cancel);
        auto &c = desk.channels[i];
        auto &t = *tracks.at(c.id);
        String dep = "mix-v2|" + String(rate) + "|" + prefs.humMethod + "|" + String(prefs.maxBoost) + "|" +
                     fileId(s.source);
        uint64_t work = 0;
        for (auto &m : r.tracks)
            if (m.sourceGroup == t.sourceGroup) {
                auto f = s.trackRoot.getChildFile(m.sourceName());
                require(f.getSize() == (juce::int64)m.data["size"] &&
                            f.getLastModificationTime().toMilliseconds() == (juce::int64)m.data["mtime"],
                        "Analyze changed file " + m.name);
                dep += "|" + m.name + "|" + m.data["pcmHash"].toString() + "|" + String((int)m.enabled) +
                       String((int)m.removed) + juce::JSON::toString(m.plan, true);
                if(enabled(m.plan["xiaoGuoQiChuanJie"]))dep+=xiaoGuoQiChuanJieSignature(value(m.plan["xiaoGuoQiChuanJie"]));
                work += (uint64_t)(std::max(1, (int)m.data["channels"]) * 8. * (double)m.data["samples"] *
                                   std::max(1., rate / (double)m.data["rate"]) * 6);
            }
        auto path = [&](String id) { return dir.getChildFile(sha(dep + "|" + id) + ".pcm"); };
        auto file = path(c.id);
        auto info = describe(file);
        if (info.file == File{}) {
            budget(work + sectionBytes, cancel, notice);
            for (auto &stem : renderMixGroup(s, r, t, prefs, rate, cancel)) {
                checkCancel(cancel);
                auto f = path(stem.id);
                if(stem.notice.isNotEmpty()){
                    xiaoGuoQiChuanJieNotices.addIfNotAlreadyThere(tracks.at(stem.id)->sourceName()+"  "+stem.notice);
                    require(failedSpools.getFile().createDirectory().wasOk(),"Cannot stage silent channel");f=failedSpools.getFile().getChildFile(f.getFileName());
                    writeSpool(f,original(s,*tracks.at(stem.id),rate),stem,cancel);
                    if(stem.id==c.id)file=f;
                    continue;
                }
                if (describe(f).file == File{})
                    writeSpool(f, original(s, *tracks.at(stem.id), rate), stem, cancel);
            }
            info = describe(file);
            require(info.file != File{}, "Unable to prepare " + c.id);
        }
        paths[c.id] = std::move(info);
    }
    auto refFile = referenceFile(s, r, desk);
    auto duiQiSettings=referenceTiming(s,r,prefs,refFile,cancel);
    std::unique_ptr<juce::AudioFormatReader> ref;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    if (refFile.existsAsFile())
        ref.reset(formats.createReaderFor(refFile));
    auto section = std::make_shared<HunYinQiSection>();
    section->rate = rate;
    for(auto& [id,spool]:paths)section->monoChanges[id]=spool.monoChange;
    section->xiaoGuoQiChuanJieNotice=xiaoGuoQiChuanJieNotices.joinIntoString("  /  ");
    section->referenceInfo=ref?duiQiSettings.description():String{};
    section->stretch = stretch;
    std::map<String, std::pair<double, int64_t>> energy;
    std::map<String, std::pair<std::unique_ptr<HunYinQiMeter>, std::unique_ptr<HunYinQiMeter>>> meters;
    for (size_t offset = 0; offset < total;) {
        checkCancel(cancel);
        auto block = std::make_shared<HunYinQiBlock>();
        block->rate = rate;
        block->start = stretch.start + offset / (double)rate;
        block->frames = std::min(total - offset, (size_t)(rate * (offset ? 4 : 2)));
        budget((sectionBytes / total) * block->frames, cancel, notice);
        int64_t start = std::llround(stretch.start * rate) + (int64_t)offset;
        for (int i : order) {
            checkCancel(cancel);
            auto &id = desk.channels[i].id;
            auto &p = paths.at(id);
            juce::FileInputStream in(p.file);
            require(in.openedOk(), "Cannot read mixer cache");
            auto &stem = block->stems.emplace_back();
            stem.id = id;
            stem.clips = p.clips;
            stem.before = slice(in, p, 0, p.before, start, block->frames);
            stem.after = slice(in, p, p.before, p.after, start, block->frames);
            auto &[before, after] = meters[id];
            if (!before) {
                before = std::make_unique<HunYinQiMeter>(rate);
                after = std::make_unique<HunYinQiMeter>(rate);
            }
            auto &v = energy[id];
            for (size_t n = 0; n < block->frames; ++n) {
                before->push(stem.before[0][n], p.before > 1 ? stem.before[1][n] : 0.);
                after->push(stem.after[0][n], p.after > 1 ? stem.after[1][n] : 0.);
                for (auto &ch : stem.after)
                    v.first += ch[n] * ch[n] / p.after;
            }
            v.second += block->frames;
            double a = before->reading().integrated, b = after->reading().integrated;
            section->matches[id] =
                a <= silenceDb || b <= silenceDb ? 1. : std::pow(10., std::clamp(b - a, -36., 36.) / 20);
            section->levels[id] = powerDb(v.first / std::max<int64_t>(1, v.second));
        }
        if (ref) {
            block->reference=referenceBlock(*ref,block->start+duiQiSettings.offset,block->frames,rate);
        }
        section->blocks.push_back(block);
        section->ready += block->frames;
        offset += block->frames;
        if (publish)
            publish(std::make_shared<HunYinQiSection>(*section));
    }
    return section;
}
Stereo panSample(const Audio &a, size_t n, double l, double r) {
    if (a.empty() || n >= a[0].size())
        return {};
    if (a.size() == 1)
        return {l * a[0][n], r * a[0][n]};
    // A stereo channel uses balance. Its centre retains the recorded stereo image at unity.
    double normal = std::max(l, r);
    return normal > 0 ? Stereo{a[0][n] * l / normal, a[1][n] * r / normal} : Stereo{};
}
Audio mixSection(const HunYinQiSection &s, const HunYinQiDesk &desk, double law, bool after, bool yinLiangPiPei) {
    Audio out(2, std::vector<double>(s.ready));
    size_t offset = 0;
    for (auto &b : s.blocks) {
        for (int i = 0; i < (int)desk.channels.size(); ++i) {
            auto &c = desk.channels[i];
            if (!desk.audible(i))
                continue;
            auto it = std::find_if(b->stems.begin(), b->stems.end(), [&](auto &stem) { return stem.id == c.id; });
            if (it == b->stems.end())
                continue;
            auto [l, r] = panGains(c.pan, law);
            double gain = faderGain(c.db) * faderGain(desk.master) *
                          (!after && yinLiangPiPei && s.matches.count(c.id) ? s.matches.at(c.id) : 1.);
            for (size_t n = 0; n < b->frames; ++n) {
                auto p = panSample(after ? it->after : it->before, n, l, r);
                out[0][offset + n] += gain * p.l;
                out[1][offset + n] += gain * p.r;
            }
        }
        offset += b->frames;
    }
    return out;
}
double referenceMatch(const HunYinQiSection &source, HunYinQiDesk desk, double law) {
    desk.master = 0;
    HunYinQiMeter master(source.rate), reference(source.rate);
    for (auto &block : source.blocks) {
        if (block->reference.empty())
            continue;
        HunYinQiSection part;
        part.rate = source.rate;
        part.ready = block->frames;
        part.blocks = {block};
        auto bus = mixSection(part, desk, law);
        for(size_t i=0;i<block->frames;++i){
            master.push(bus[0][i],bus[1][i]);
            reference.push(block->reference.front()[i],block->reference.back()[i]);
        }
    }
    double m=master.reading().integrated,r=reference.reading().integrated;
    return m<=silenceDb || r<=silenceDb?1.:std::pow(10.,std::clamp(m-r,-48.,48.)/20.);
}
void trimMix(Audio &a, int rate) {
    if (a.empty() || a.front().empty())
        return;
    size_t first = a.front().size(), end = 0;
    for (auto &ch : a)
        for (size_t i = 0; i < ch.size(); ++i)
            if (std::abs(ch[i]) > 1.e-6) {
                first = std::min(first, i);
                end = std::max(end, i + 1);
            }
    if (!end) {
        for (auto &ch : a)
            ch.assign(1, 0);
        return;
    }
    for (auto &ch : a) {
        ch = std::vector<double>(ch.begin() + first, ch.begin() + end);
        size_t fade = std::min(ch.size() / 2, (size_t)(rate * .005));
        for (size_t i = 0; i < fade; ++i) {
            double g = i / (double)fade;
            ch[i] *= g;
            ch[ch.size() - 1 - i] *= g;
        }
    }
}
double exportGain(double db, OverDecision decision) {
    if (decision == OverDecision::cancel)
        return -1.;
    return decision == OverDecision::lower && db > 0 ? std::pow(10., -db / 20) : 1.;
}
String exportDescription(String f, int bits, int rate, int kbps) {
    String encoding = f == "MP3"   ? String(kbps) + " kbps"
                      : f == "OGG" ? String("Vorbis")
                                   : String(f == "FLAC" || f == "AIFF" ? std::min(bits, 24) : bits) +
                                         (f == "WAV" && bits == 32 ? " bit float" : " bit");
    return f + " · "_js + encoding + " · "_js +
           (rate % 1000 == 0 ? String(rate / 1000) : String(rate / 1000., 1)) + " kHz";
}
File exportMix(const Audio &a, int sourceRate, const File &dir, const String &name, String fmt, int bits, int rate,
               const Settings &s, double gain, const Cancel &cancel) {
    require(a.size() == 2 && !a[0].empty() && a[0].size() == a[1].size() && sourceRate >= 4000 &&
                sourceRate <= 768000 && rate >= 4000 && rate <= 768000 && std::isfinite(gain) && gain >= 0 &&
                (bits == 16 || bits == 24 || bits == 32),
            "Invalid export request");
    checkCancel(cancel);
    std::unique_ptr<juce::AudioFormat> codec;
    String ext;
    if (fmt == "WAV") {
        codec = std::make_unique<juce::WavAudioFormat>();
        ext = ".wav";
    } else if (fmt == "AIFF") {
        codec = std::make_unique<juce::AiffAudioFormat>();
        ext = ".aiff";
        bits = std::min(bits, 24);
    } else if (fmt == "FLAC") {
        codec = std::make_unique<juce::FlacAudioFormat>();
        ext = ".flac";
        bits = std::min(bits, 24);
    } else if (fmt == "OGG") {
        codec = std::make_unique<juce::OggVorbisAudioFormat>();
        ext = ".ogg";
        bits = 32;
    } else if (fmt == "MP3" && s.lame.existsAsFile()) {
        codec = std::make_unique<juce::LAMEEncoderAudioFormat>(s.lame);
        ext = ".mp3";
        bits = 16;
    }
    require(codec != nullptr, "Encoder not available");
    require(dir.createDirectory().wasOk(), "Cannot create exports folder");
    Audio converted;
    if (rate != sourceRate)
        converted = resample(a, sourceRate, rate);
    auto &audio = rate == sourceRate ? a : converted;
    juce::TemporaryFile temp(dir.getChildFile("writing" + ext));
    std::unique_ptr<juce::OutputStream> out = temp.getFile().createOutputStream();
    auto opt = juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(2).withBitsPerSample(bits);
    if (fmt == "MP3")
        opt = opt.withQualityOptionIndex(codec->getQualityOptions().indexOf(String(s.mp3Kbps) + " Kb/s CBR"));
    if (fmt == "OGG")
        opt = opt.withQualityOptionIndex(6);
    auto writer = codec->createWriterFor(out, opt);
    require(writer != nullptr, fmt + " encoder rejected " + String(rate) + " Hz / " + String(bits) + " bit");
    juce::Random rng(0x4d5850);
    std::array<std::array<int, 4096>, 2> data;
    const int *ptr[]{data[0].data(), data[1].data(), nullptr};
    for (size_t pos = 0; pos < audio[0].size(); pos += 4096) {
        checkCancel(cancel);
        int n = (int)std::min<size_t>(4096, audio[0].size() - pos);
        for (int c = 0; c < 2; ++c)
            for (int j = 0; j < n; ++j) {
                double v = audio[c][pos + j] * gain;
                if (writer->isFloatingPoint())
                    data[c][j] = std::bit_cast<int>((float)v);
                else {
                    double scale = std::ldexp(1., bits - 1),
                           noise = (bits < 32 && v != 0) ? rng.nextDouble() - rng.nextDouble() : 0.;
                    auto q = (int64_t)std::clamp(std::round(v * scale + noise), -scale, scale - 1);
                    data[c][j] = (int)(q * (int64_t(1) << (32 - bits)));
                }
            }
        require(writer->write(ptr, n), "Export write failed");
    }
    writer.reset();
    checkCancel(cancel);
    require(temp.getFile().getSize() > 0, "Encoder produced no audio");
    juce::AudioFormatManager readers;
    readers.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> verify(readers.createReaderFor(temp.getFile()));
    require(verify && verify->lengthInSamples > 0, fmt + " export could not be decoded");
    verify.reset();
    auto base = safeName(name);
    auto dest = dir.getChildFile(base + ext);
    juce::InterProcessLock lock("QianZou-exports-" + fileId(dir));
    require(lock.enter(3000), "Exports folder busy");
    for (int i = 2; dest.exists(); ++i)
        dest = dir.getChildFile(base + " (" + String(i) + ")" + ext);
    // A hard link publishes the finished file atomically and fails if another writer claimed the name.
    std::error_code ec;
    const auto from = std::filesystem::u8path(temp.getFile().getFullPathName().toStdString());
    const auto to = std::filesystem::u8path(dest.getFullPathName().toStdString());
    std::filesystem::create_hard_link(from, to, ec);
    if (ec) {
        ec.clear();
        require(
            std::filesystem::copy_file(from, to, std::filesystem::copy_options::none, ec),
            "Cannot publish " + dest.getFileName());
    }
    return dest;
}
} // namespace qianzou
