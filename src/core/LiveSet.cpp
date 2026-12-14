#include "Project.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace qianzou {
namespace {
using Xml = juce::XmlElement;
Xml &child(Xml &parent, const char *name) { return *parent.createNewChildElement(name); }
template <class T> void value(Xml &parent, const char *name, T data) {
    child(parent, name).setAttribute("Value", data);
}
Xml &indexed(Xml &parent, const char *name, int id) {
    auto &x = child(parent, name);
    x.setAttribute("Id", id);
    return x;
}
// Live stores palette indices. These swatches cover the family colours used in our desk.
int palette(String rgb) {
    constexpr int swatches[] = {0xff94a6, 0xffa529, 0xcc9927, 0xf7f47c, 0xbffb00, 0x1aff2f, 0x25ffa8,
                                0x5cffe8, 0x8bc5ff, 0x5480e4, 0x92a7ff, 0xd86ce4, 0xe553a0, 0xffffff,
                                0xff3636, 0xf66c03, 0x99724b, 0xfff034, 0x87ff67, 0x3dc300, 0x00bfaf,
                                0x19e9ff, 0x10a4ee, 0x007dc0, 0x886ce4, 0xb677c6, 0xff39d4, 0xd0d0d0};
    int best = 0, distance = INT_MAX, col = rgb.getHexValue32();
    for (int i = 0; i < (int)std::size(swatches); ++i) {
        int d = 0;
        for (int shift : {0, 8, 16}) {
            int diff = ((swatches[i] >> shift) & 255) - ((col >> shift) & 255);
            d += diff * diff;
        }
        if (d < distance) {
            distance = d;
            best = i;
        }
    }
    return best;
}
struct Set {
    const Project &p;
    int next = 1;
    Xml &hunYinQi(Xml &track, double gain, double pan, bool mute) {
        auto &dev = child(track, "DeviceChain");
        auto &mix = child(dev, "Mixer");
        for (auto [name, v] : {std::pair{"Volume", std::min(gain, std::pow(10., 6. / 20.))}, {"Pan", pan}}) {
            auto &param = child(mix, name);
            value(param, "Manual", v);
            indexed(param, "AutomationTarget", next++);
        }
        value(child(mix, "On"), "Manual", "true");
        auto &on = child(mix, "Speaker");
        value(on, "Manual", mute ? "false" : "true");
        indexed(on, "AutomationTarget", next++);
        return dev;
    }
    Xml &track(Xml &tracks, const char *tag, String name, int group, String rgb, double gain, double pan,
               bool mute) {
        auto &tr = indexed(tracks, tag, next++);
        value(tr, "LomId", 0);
        auto &n = child(tr, "Name");
        value(n, "EffectiveName", name);
        value(n, "UserName", name);
        value(tr, "Color", palette(rgb));
        value(tr, "TrackGroupId", group);
        auto &dev = hunYinQi(tr, gain, pan, mute);
        auto &routing = child(dev, "AudioOutputRouting");
        value(routing, "Target", group < 0 ? String("AudioOut/Master") : "AudioOut/GroupTrack");
        value(routing, "UpperDisplayString", group < 0 ? "Master" : "Group");
        value(routing, "LowerDisplayString", "");
        child(child(dev, "DeviceChain"), "Devices");
        return tr;
    }
    void clips(Xml &tr, const ProjectTrack &t) {
        auto &seq = child(*tr.getChildByName("DeviceChain"), "MainSequencer");
        auto &arranger = child(child(seq, t.midi ? "ClipTimeable" : "Sample"), "ArrangerAutomation");
        auto &events = child(arranger, "Events");
        for (auto &c : t.clips) {
            auto &x = indexed(events, t.midi ? "MidiClip" : "AudioClip", next++);
            double start = p.beats(c.start), end = p.beats(c.end);
            x.setAttribute("Time", start);
            value(x, "CurrentStart", start);
            value(x, "CurrentEnd", end);
            auto &loop = child(x, "Loop");
            auto origin = p.beats(t.mediaStart);
            value(loop, "LoopStart", start - origin);
            value(loop, "LoopEnd", end - origin);
            value(loop, "StartRelative", 0);
            value(loop, "LoopOn", "false");
            value(loop, "OutMarker", end - origin);
            value(loop, "HiddenLoopStart", 0);
            value(loop, "HiddenLoopEnd", end - origin);
            value(x, "Name", t.name);
            value(x, "Color", palette(t.colour));
            value(x, "Disabled", "false");
            auto &ts = indexed(child(child(x, "TimeSignature"), "TimeSignatures"), "RemoteableTimeSignature", 0);
            value(ts, "Time", 0);
            value(ts, "Numerator", p.numerator);
            value(ts, "Denominator", p.denominator);
            if (t.midi) {
                auto &notes = child(x, "Notes");
                auto &kt = indexed(child(notes, "KeyTracks"), "KeyTrack", 0);
                value(kt, "MidiKey", t.note);
                auto &ns = child(kt, "Notes");
                int id = 1;
                for (int j = 0; j < t.events.size(); ++j) {
                    auto e = t.events[j];
                    double at = e[0];
                    if (at < c.start || at >= c.end)
                        continue;
                    auto &n = child(ns, "MidiNoteEvent");
                    n.setAttribute("Time", p.beats(at));
                    n.setAttribute("Duration", p.beats(at + .025) - p.beats(at));
                    n.setAttribute("Velocity", (int)e[1]);
                    n.setAttribute("NoteId", id++);
                    n.setAttribute("IsEnabled", "true");
                }
                value(child(notes, "NoteIdGenerator"), "NextId", id);
                continue;
            }
            auto &sample = child(x, "SampleRef");
            auto &f = child(sample, "FileRef");
            value(f, "RelativePathType", 3);
            value(f, "RelativePath", t.path);
            value(f, "Path", p.folder.getChildFile(t.path).getFullPathName());
            value(f, "Type", 1);
            value(sample, "DefaultDuration", String((juce::int64)std::llround(t.mediaDuration * p.rate)));
            value(sample, "DefaultSampleRate", p.rate);
            value(x, "IsWarped", "false");
            auto &warp = child(x, "WarpMarkers");
            auto warpAt = [&](double at) {
                auto &m = indexed(warp, "WarpMarker", next++);
                m.setAttribute("SecTime", at - t.mediaStart);
                m.setAttribute("BeatTime", p.beats(at) - origin);
            };
            warpAt(t.mediaStart);
            for (auto [at, bpm] : p.tempos)
                if (at > t.mediaStart && at < t.mediaStart + t.mediaDuration) warpAt(at);
            warpAt(t.mediaStart + t.mediaDuration);
            auto &fades = child(x, "Fades");
            value(fades, "FadeInLength", p.beats(c.start + c.fadeIn) - start);
            value(fades, "FadeOutLength", end - p.beats(c.end - c.fadeOut));
            value(x, "Fade", (c.fadeIn || c.fadeOut) ? "true" : "false");
        }
    }
};
} // namespace
void writeLiveSet(const File &out, const Project &p) {
    Xml xml("Ableton");
    xml.setAttribute("MajorVersion", "5");
    xml.setAttribute("MinorVersion", "11.0_11300");
    xml.setAttribute("SchemaChangeCount", "3");
    xml.setAttribute("Creator", "QianZou");
    Set set{p};
    auto &live = child(xml, "LiveSet");
    auto &next = child(live, "NextPointeeId");
    auto &tracks = child(live, "Tracks");
    int group = -1;
    String family;
    for (auto &t : p.tracks) {
        if (group == -1 || family != t.family) {
            family = t.family;
            group = set.track(tracks, "GroupTrack", family, -1, t.colour, 1, 0, family == "Originals").getIntAttribute("Id");
        }
        auto &tr =
            set.track(tracks, t.midi ? "MidiTrack" : "AudioTrack", t.name, group, t.colour, t.gain, t.pan, t.mute);
        set.clips(tr, t);
    }
    auto &master = child(live, "MasterTrack");
    auto &hunYinQi = *set.hunYinQi(master, p.master, 0, false).getChildByName("Mixer");
    int target = set.next++;
    auto &tempo = child(hunYinQi, "Tempo");
    value(tempo, "Manual", p.tempos.front().second);
    indexed(tempo, "AutomationTarget", target);
    value(child(hunYinQi, "TimeSignature"), "Manual", 99 * (int)std::log2(p.denominator) + p.numerator - 1);
    auto &env = indexed(child(child(master, "AutomationEnvelopes"), "Envelopes"), "AutomationEnvelope", 0);
    value(child(env, "EnvelopeTarget"), "PointeeId", target);
    auto &events = child(child(env, "Automation"), "Events");
    int i = 0;
    auto event = [&](double beat, double bpm) {
        auto &x = indexed(events, "FloatEvent", i++);
        x.setAttribute("Time", beat);
        x.setAttribute("Value", bpm);
    };
    double previous = p.tempos.front().second;
    for (auto [at, bpm] : p.tempos) {
        double beat = p.beats(at);
        if (beat > 0)
            event(std::max(0., beat - 1e-8), previous);
        event(beat, bpm);
        previous = bpm;
    }
    auto &loc = child(child(live, "Locators"), "Locators");
    for (size_t j = 0; j < p.markers.size(); ++j) {
        auto &m = p.markers[j];
        auto &x = indexed(loc, "Locator", (int)j);
        value(x, "Time", p.beats(m.at));
        value(x, "Name", m.name.isEmpty() ? String((int)j + 1) : m.name);
        value(x, "Annotation", "");
        value(x, "IsSongStart", "false");
    }
    auto &cue = child(live, "PreHearTrack");
    set.hunYinQi(cue, 1, 0, false);
    child(live, "SendPre");
    auto &scenes = child(live, "Scenes");
    auto &scene = indexed(scenes, "Scene", 0);
    value(scene, "Name", "");
    value(scene, "Color", -1);
    auto &transport = child(live, "Transport");
    value(transport, "LoopOn", "false");
    value(transport, "LoopStart", 0);
    value(transport, "LoopLength", p.beats(p.duration));
    value(transport, "CurrentTime", 0);
    if (auto fifths = p.fifths()) {
        bool minor = p.key.endsWithIgnoreCase(" minor");
        auto &scale = child(live, "ScaleInformation");
        value(scale, "RootNote", ((*fifths * 7 + (minor ? 9 : 0)) % 12 + 12) % 12);
        value(scale, "Name", minor ? "Minor" : "Major");
    }
    next.setAttribute("Value", set.next);
    auto stream = out.createOutputStream();
    if (!stream)
        throw std::runtime_error("Cannot create Live Set");
    {
        juce::GZIPCompressorOutputStream gzip(*stream, 6, juce::GZIPCompressorOutputStream::windowBitsGZIP);
        xml.writeTo(gzip);
        gzip.flush();
    }
    stream->flush();
    if (stream->getStatus().failed())
        throw std::runtime_error("Incomplete Live Set");
}
} // namespace qianzou
