#include "Project.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>

namespace qianzou {
Project makeProject(const File &folder, const juce::Array<var> &rows, const var &music, const var &desk, int rate,
                    int bits, double length, double pad, const String &quChuJingYinMode, bool split) {
    auto grid = renderGrid(music);
    Project p{folder,
              folder.getFileName(),
              music["key"].toString(),
              rate,
              bits,
              grid.numerator,
              grid.denominator,
              length,
              faderGain(desk.getProperty("master", 0.))};
    p.tempos.emplace_back(0, grid.bpm > 0 ? grid.bpm : 120.);
    for (auto [bar, bpm] : grid.changes) {
        double t = std::max(0., grid.atBar(bar - 1.) + pad);
        if (t == p.tempos.back().first)
            p.tempos.back().second = bpm;
        else
            p.tempos.emplace_back(t, bpm);
    }
    auto parts = sessionMarkers(music, desk);
    for (int i = 0; i < parts.size(); ++i)
        p.markers.push_back({(double)parts[i]["at"] + pad, parts[i]["name"].toString()});
    auto quantize = [&](double sec) { return std::round(sec * rate) / rate; };
    for (auto &mark : p.markers)
        mark.at = quantize(mark.at);
    for (auto &row : rows) {
        auto &t = p.tracks.emplace_back();
        t.name = row["output"].toString();
        t.original = row["original"].toString();
        t.mediaHash = row["hash"].toString();
        t.copy=row["parent"].toString().isNotEmpty();
        t.family = row["family"].toString();
        t.colour = row["colour"].toString();
        t.path = row["path"].toString();
        t.channels = row.getProperty("channels", 1);
        t.mediaStart = row["mediaStart"];
        t.mediaDuration = row.getProperty("mediaDuration", length);
        t.devices = row["devices"];
        t.midi = row["midi"];
        t.events = row["events"];
        t.note = row["note"];
        auto ch = desk["channels"].getProperty(t.original, {});
        t.gain = faderGain(ch.getProperty("db", 0.));
        t.pan = ch.getProperty("pan", 0.);
        t.mute = row["reference"] || row["mute"] || ch["mute"];
        t.envelope = readEnvelope(row["levelEnvelope"]);
        auto item = [&](double first, double end, double fi, double fo) {
            first = quantize(first);
            end = quantize(end);
            if (split && !row["reference"] && !row["auxiliary"])
                for (auto &m : p.markers)
                    if (m.at > first && m.at < end) {
                        t.clips.push_back({first, m.at, fi, 0});
                        first = m.at;
                        fi = 0;
                    }
            if (end > first)
                t.clips.push_back({first, end, fi, fo});
        };
        if (quChuJingYinMode != "Audio" && row["stripped"]) {
            if (auto *clips = row["clips"].getArray())
                for (auto &c : *clips)
                    item(c[0], c[1], quChuJingYinMode == "Clips" ? (double)c[2] : 0.,
                         quChuJingYinMode == "Clips" ? (double)c[3] : 0.);
        } else
            item(t.mediaStart, std::min(length, t.mediaStart + t.mediaDuration), 0, 0);
    }
    return p;
}
double Project::beats(double sec) const {
    double q = 0;
    for (size_t i = 0; i < tempos.size() && sec > tempos[i].first; ++i) {
        double end = i + 1 < tempos.size() ? std::min(sec, tempos[i + 1].first) : sec;
        q += (end - tempos[i].first) * tempos[i].second / 60.;
    }
    return q;
}
std::optional<int> Project::fifths() const {
    bool minor = key.endsWithIgnoreCase(" minor");
    if (!minor && !key.endsWithIgnoreCase(" major"))
        return {};
    StringArray roots =
        minor ? StringArray{"Ab", "Eb", "Bb", "F", "C", "G", "D", "A", "E", "B", "F#", "C#", "G#", "D#", "A#"}
              : StringArray{"Cb", "Gb", "Db", "Ab", "Eb", "Bb", "F", "C", "G", "D", "A", "E", "B", "F#", "C#"};
    int index = roots.indexOf(key.upToFirstOccurrenceOf(" ", false, false), true);
    if (index < 0)
        return {};
    return index - 7;
}
std::vector<GainPoint> clipEnvelope(const ProjectTrack &t, const Clip &c) {
    if (t.envelope.empty())
        return {};
    std::vector<GainPoint> v{{0, envelopeGain(t.envelope, c.start)}};
    for (auto &pt : t.envelope)
        if (pt.at > c.start && pt.at < c.end)
            v.push_back({pt.at - c.start, pt.gain});
    v.push_back({c.end - c.start, envelopeGain(t.envelope, c.end)});
    return v;
}
void writeProjectMidi(const File &path, const Project &p) {
    constexpr int ppq = 9600;
    juce::MidiFile midi;
    midi.setTicksPerQuarterNote(ppq);
    auto add = [&](juce::MidiMessageSequence &seq, juce::MidiMessage m, double time) {
        m.setTimeStamp(std::round(p.beats(time) * ppq));
        seq.addEvent(m);
    };
    juce::MidiMessageSequence conductor;
    auto text = [&](int type, String s) {
        juce::MemoryOutputStream b;
        b.writeByte((char)0xff);
        b.writeByte((char)type);
        int n = (int)s.getNumBytesAsUTF8();
        unsigned char vlq[5];
        int k = 0;
        vlq[k++] = n & 127;
        for (int len = n >> 7; len; len >>= 7)
            vlq[k++] = (len & 127) | 128;
        while (k)
            b.writeByte((char)vlq[--k]);
        b.write(s.toRawUTF8(), n);
        return juce::MidiMessage(b.getData(), (int)b.getDataSize());
    };
    add(conductor, text(3, p.title), 0);
    add(conductor, juce::MidiMessage::timeSignatureMetaEvent(p.numerator, p.denominator), 0);
    if (auto key = p.fifths())
        add(conductor, juce::MidiMessage::keySignatureMetaEvent(*key, p.key.endsWithIgnoreCase(" minor")), 0);
    for (auto [at, bpm] : p.tempos)
        add(conductor, juce::MidiMessage::tempoMetaEvent(juce::roundToInt(60000000. / bpm)), at);
    for (size_t i = 0; i < p.markers.size(); ++i) {
        auto &m = p.markers[i];
        add(conductor, text(6, m.name.isEmpty() ? String((int)i + 1) : m.name), m.at);
    }
    midi.addTrack(conductor);
    for (auto &t : p.tracks)
        if (t.midi) {
            juce::MidiMessageSequence notes;
            add(notes, text(3, t.name), 0);
            for (int i = 0; i < t.events.size(); ++i) {
                auto e = t.events[i];
                double at = e[0];
                add(notes, juce::MidiMessage::noteOn(10, t.note, (juce::uint8)(int)e[1]), at);
                add(notes, juce::MidiMessage::noteOff(10, t.note), at + .025);
            }
            midi.addTrack(notes);
        }
    auto stream = path.createOutputStream();
    if (!stream || !midi.writeTo(*stream, 1))
        throw std::runtime_error("Cannot write project MIDI");
    stream->flush();
    if (stream->getStatus().failed())
        throw std::runtime_error("Incomplete project MIDI");
}
} // namespace qianzou
