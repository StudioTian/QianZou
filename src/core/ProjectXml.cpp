#include "Project.h"
#include <stdexcept>
namespace qianzou {
namespace {
using Xml = juce::XmlElement;
Xml &child(Xml &parent, const String &tag) { return *parent.createNewChildElement(tag); }
Xml &named(Xml &parent, const String &tag, const String &name) {
    auto &x = child(parent, tag);
    x.setAttribute("name", name);
    return x;
}
void parameter(Xml &parent, const String &tag, double value, const String &unit, const String &id = {}) {
    auto &x = child(parent, tag);
    x.setAttribute("value", value);
    x.setAttribute("unit", unit);
    if (id.isNotEmpty())
        x.setAttribute("id", id);
}
void packXml(juce::ZipFile::Builder &zip, String filename, const Xml &xml) {
    auto data = xml.toString();
    zip.addEntry(std::make_unique<juce::MemoryInputStream>(data.toRawUTF8(), data.getNumBytesAsUTF8(), true), 6,
                 filename, juce::Time(2000, 0, 1, 0, 0));
}
String colour(const String &rgb) { return "#" + rgb.getLastCharacters(6).toUpperCase(); }
Xml &track(Xml &parent, String name, String id, String content, String rgb, String role, String destination,
           int channels, double gain, double pan, bool muted) {
    auto &t = named(parent, "Track", name);
    t.setAttribute("id", id);
    t.setAttribute("contentType", content);
    t.setAttribute("loaded", "true");
    if (rgb.isNotEmpty())
        t.setAttribute("color", colour(rgb));
    auto &c = child(t, "Channel");
    c.setAttribute("id", id + "-channel");
    c.setAttribute("role", role);
    c.setAttribute("audioChannels", channels);
    if (destination.isNotEmpty())
        c.setAttribute("destination", destination + "-channel");
    child(c, "Mute").setAttribute("value", muted ? "true" : "false");
    parameter(c, "Pan", (pan + 1.) * .5, "normalized");
    parameter(c, "Volume", gain, "linear");
    return t;
}
} // namespace
void writeDawProject(const File &out, const Project &p) {
    Xml xml("Project");
    xml.setAttribute("version", "1.0");
    auto &app = named(xml, "Application", "QianZou");
    app.setAttribute("version", "0.1");
    auto &transport = child(xml, "Transport");
    parameter(transport, "Tempo", p.tempos.front().second, "bpm", "tempo");
    auto &sig = child(transport, "TimeSignature");
    sig.setAttribute("id", "meter");
    sig.setAttribute("numerator", p.numerator);
    sig.setAttribute("denominator", p.denominator);
    auto &structure = child(xml, "Structure");
    track(structure, "Master", "master", "audio", "", "master", "", 2, p.master, 0, false);
    auto &arrangement = child(xml, "Arrangement");
    arrangement.setAttribute("id", "arrangement");
    auto &lanes = child(arrangement, "Lanes");
    lanes.setAttribute("timeUnit", "seconds");
    String family, groupId;
    Xml *group = nullptr;
    juce::ZipFile::Builder zip;
    for (size_t i = 0; i < p.tracks.size(); ++i) {
        auto &t = p.tracks[i];
        String id = "track-" + String((int)i + 1);
        if (!group || family != t.family) {
            family = t.family;
            groupId = "group-" + String((int)i + 1);
            group = &track(structure, family, groupId, "tracks", t.colour, "regular", "master", 2, 1, 0, family == "Originals");
        }
        auto &channelTrack = track(*group, t.name, id, t.midi ? "notes" : "audio", t.colour, "regular", groupId,
              t.midi ? 2 : t.channels, t.gain, t.pan, t.mute);
        if (auto *slots = t.devices.getArray(); slots && !slots->isEmpty()) {
            auto *channel = channelTrack.getChildByName("Channel");
            auto *devices = new Xml("Devices");
            channel->prependChildElement(devices);
            for (auto &slot : *slots) {
                juce::MemoryBlock bytes;
                if (!bytes.fromBase64Encoding(slot["preset"].toString()) || bytes.getSize() < 48)
                    throw std::runtime_error("Invalid live plugin preset");
                auto &device = named(*devices, "Vst3Plugin", slot["name"]);
                device.setAttribute("deviceName", slot["name"].toString());
                device.setAttribute("deviceID", String::fromUTF8(static_cast<const char *>(bytes.getData()) + 8, 32));
                device.setAttribute("deviceRole", "audioFX");
                child(device, "Enabled").setAttribute("value", (bool)slot["bypass"] ? "false" : "true");
                auto &state = child(device, "State");
                auto path = slot["path"].toString();
                state.setAttribute("path", path);
                state.setAttribute("external", "false");
                zip.addEntry(std::make_unique<juce::MemoryInputStream>(bytes, true), 6, path, juce::Time(2000, 0, 1, 0, 0));
            }
        }
        auto &lane = child(lanes, "Lanes");
        lane.setAttribute("track", id);
        auto &clips = child(lane, "Clips");
        for (auto &c : t.clips) {
            auto &clip = named(clips, "Clip", t.name);
            clip.setAttribute("time", c.start);
            clip.setAttribute("duration", c.end - c.start);
            clip.setAttribute("contentTimeUnit", "seconds");
            clip.setAttribute("playStart", c.start - t.mediaStart);
            if (c.fadeIn > 0)
                clip.setAttribute("fadeInTime", c.fadeIn);
            if (c.fadeOut > 0)
                clip.setAttribute("fadeOutTime", c.fadeOut);
            if (t.midi) {
                auto &notes = child(clip, "Notes");
                for (int j = 0; j < t.events.size(); ++j) {
                    auto event = t.events[j];
                    auto &note = child(notes, "Note");
                    note.setAttribute("time", (double)event[0]);
                    note.setAttribute("duration", .025);
                    note.setAttribute("key", t.note);
                    note.setAttribute("channel", 9);
                    note.setAttribute("velocity", (int)event[1] / 127.);
                }
            } else {
                auto &audio = child(clip, "Audio");
                audio.setAttribute("channels", t.channels);
                audio.setAttribute("sampleRate", p.rate);
                audio.setAttribute("duration", t.mediaDuration);
                audio.setAttribute("algorithm", "raw");
                auto &file = child(audio, "File");
                file.setAttribute("external", "true");
                file.setAttribute("path",
                                  p.folder.getChildFile(t.path).getFullPathName().replaceCharacter('\\', '/'));
            }
        }
    }
    if (p.tempos.size() > 1) {
        auto &automation = child(arrangement, "TempoAutomation");
        automation.setAttribute("timeUnit", "seconds");
        automation.setAttribute("unit", "bpm");
        child(automation, "Target").setAttribute("parameter", "tempo");
        for (auto [at, bpm] : p.tempos) {
            auto &pt = child(automation, "RealPoint");
            pt.setAttribute("time", at);
            pt.setAttribute("value", bpm);
            pt.setAttribute("interpolation", "hold");
        }
    }
    auto &markers = child(arrangement, "Markers");
    markers.setAttribute("timeUnit", "seconds");
    for (size_t i = 0; i < p.markers.size(); ++i) {
        auto &m = p.markers[i];
        auto &marker = named(markers, "Marker", m.name.isEmpty() ? String((int)i + 1) : m.name);
        marker.setAttribute("time", m.at);
    }
    Xml meta("MetaData");
    child(meta, "Title").addTextElement(p.title);
    if (p.key.isNotEmpty())
        child(meta, "Comment").addTextElement("Key: " + p.key);
    packXml(zip, "project.xml", xml);
    packXml(zip, "metadata.xml", meta);
    auto stream = out.createOutputStream();
    if (!stream || !zip.writeToStream(*stream, nullptr))
        throw std::runtime_error("Cannot write DAWproject archive");
    stream->flush();
    if (stream->getStatus().failed())
        throw std::runtime_error("Incomplete DAWproject archive");
}
namespace {
Xml &field(Xml &parent, String tag, String name, String value) {
    auto &x = named(parent, tag, name);
    x.setAttribute("value", value);
    return x;
}
Xml &archiveObject(Xml &parent, String cls, String name, int &id) {
    auto &x = child(parent, "obj");
    x.setAttribute("class", cls);
    x.setAttribute("ID", ++id);
    if (name.isNotEmpty())
        x.setAttribute("name", name);
    return x;
}
Xml &list(Xml &parent, String name) {
    auto &x = named(parent, "list", name);
    x.setAttribute("type", "obj");
    return x;
}
} // namespace
void writeTrackArchive(const File &out, const Project &p) {
    Xml xml("tracklist2");
    field(xml, "int", "Flags", "1");
    auto &tracks = list(xml, "track");
    int id = 0;
    for (auto &t : p.tracks)
        if (!t.envelope.empty()) {
            auto &trackEvent = archiveObject(tracks, "MAudioTrackEvent", "", id);
            auto &node = archiveObject(trackEvent, "MAudioTrack", "Node", id);
            field(node, "string", "Name", t.name);
            field(node, "int", "ChannelCount", String(t.channels));
            auto &events = list(node, "Events");
            for (auto &c : t.clips) {
                auto &event = archiveObject(events, "MAudioEvent", "", id);
                field(event, "string", "Name", t.name);
                field(event, "float", "Start", String(c.start * p.rate, 0));
                field(event, "float", "Length", String((c.end - c.start) * p.rate, 0));
                field(event, "float", "Offset", String(c.start * p.rate, 0));
                field(event, "float", "FadeInLength", String(c.fadeIn * p.rate, 0));
                field(event, "float", "FadeOutLength", String(c.fadeOut * p.rate, 0));
                auto &clip = archiveObject(event, "MAudioClip", "AudioClip", id);
                field(clip, "string", "Name", t.name);
                auto &media = archiveObject(clip, "MAudioFile", "AudioFile", id);
                field(media, "string", "FileName", p.folder.getChildFile(t.path).getFullPathName());
                field(media, "float", "SampleRate", String(p.rate));
                auto &envelope = archiveObject(event, "MVolumeEnvelope", "VolumeEnvelope", id);
                auto &points = list(envelope, "Points");
                for (auto pt : clipEnvelope(t, c)) {
                    auto &point = archiveObject(points, "MEnvelopePoint", "", id);
                    field(point, "float", "Position", String(pt.at * p.rate, 9));
                    field(point, "float", "Value", String(pt.gain, 14));
                }
            }
        }
    if (!xml.writeTo(out))
        throw std::runtime_error("Cannot write Cubase Track Archive");
}
} // namespace qianzou
