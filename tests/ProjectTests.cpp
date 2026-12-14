#include "CompoundReader.h"
#include "core/Locale.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <objbase.h>
#include <wrl/client.h>
#endif
using namespace qianzou;
namespace {
using Xml = juce::XmlElement;
struct Checks {
    int count = 0;
    void operator()(bool ok, String why) {
        if (!ok)
            throw std::runtime_error(("Project export: " + why).toStdString());
        ++count;
    }
};
Xml &child(const Xml &x, String tag) {
    auto *y = x.getChildByName(tag);
    if (!y)
        throw std::runtime_error(("Missing XML child " + tag).toStdString());
    return *y;
}
Xml &path(const Xml &x, String route) {
    auto *node = &x;
    for (auto s : StringArray::fromTokens(route, "/", ""))
        node = &child(*node, s);
    return *const_cast<Xml *>(node);
}
std::vector<Xml *> find(const Xml &x, String tag, String attr = {}, String attrValue = {}) {
    std::vector<Xml *> out;
    for (auto *n : x.getChildIterator()) {
        if (n->hasTagName(tag) && (attr.isEmpty() || n->getStringAttribute(attr) == attrValue))
            out.push_back(n);
        auto children = find(*n, tag, attr, attrValue);
        out.insert(out.end(), children.begin(), children.end());
    }
    return out;
}
std::unique_ptr<Xml> unzip(const File &f, String entry) {
    juce::ZipFile zip(f);
    int i = zip.getIndexOfFileName(entry);
    if (i < 0)
        throw std::runtime_error("Missing DAWproject XML");
    std::unique_ptr<juce::InputStream> in(zip.createStreamForEntry(i));
    return juce::parseXML(in->readEntireStreamAsString());
}
std::unique_ptr<Xml> liveXml(const File &f) {
    auto in = f.createInputStream();
    if (!in)
        return {};
    juce::GZIPDecompressorInputStream gz(in.get(), false, juce::GZIPDecompressorInputStream::gzipFormat);
    return juce::parseXML(gz.readEntireStreamAsString());
}
void compoundTests(const File &root, Checks &check) {
    CompoundEntry r{"Root Entry"};
    auto &nested = r.folder("Nested");
    Bytes shortData(63, 0xa2), medium(4095, 0x4d), big(8 * 1024 * 1024, 0);
    for (size_t i = 0; i < big.size(); ++i)
        big[i] = (uint8_t)(i ^ (i >> 8));
    nested.stream("empty", {});
    nested.stream("boundary", medium);
    nested.stream("short", shortData);
    r.stream("large", big);
    auto f = root.getChildFile("roundtrip.cfb");
    writeCompound(f, r);
#if JUCE_WINDOWS
    {
        Microsoft::WRL::ComPtr<IStorage> storage;
        auto opened = StgOpenStorage(f.getFullPathName().toWideCharPointer(), nullptr,
                                     STGM_READ | STGM_SHARE_DENY_WRITE, nullptr, 0, &storage);
        check(SUCCEEDED(opened) && storage, "Windows structured storage opens extended-DIFAT container");
        Microsoft::WRL::ComPtr<IStream> stream;
        auto accessed = storage->OpenStream(L"large", nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream);
        check(SUCCEEDED(accessed) && stream, "native directory lookup");
        Bytes recovered(big.size());
        ULONG n = 0;
        auto read = stream->Read(recovered.data(), (ULONG)recovered.size(), &n);
        check(SUCCEEDED(read) && n == recovered.size() && recovered == big,
              "native FAT stream round-trip (HRESULT " + String::toHexString((int)read) + ", bytes " +
                  String((int)n) + ")");
    }
#endif
    cfbtest::Reader reader(f);
    check(reader.streams.at("/large") == big, "regular stream, FAT and extended DIFAT");
    check(reader.streams.at("/Nested/boundary") == medium, "mini-sector cutoff");
    check(reader.streams.at("/Nested/short") == shortData && reader.streams.at("/Nested/empty").empty(),
          "nested short and empty streams");
}
void stereoDelivery(const File &root, const Settings &settings, Checks &check) {
    Session s;
    s.source = s.trackRoot = root.getChildFile("Stereo delivery");
    s.trackRoot.createDirectory();
    String name = "Piano.wav";
    auto input = s.trackRoot.getChildFile(name);
    constexpr int sr = 16000;
    juce::AudioBuffer<float> samples(2, 2 * sr);
    samples.clear();
    for (int i = 0; i < 2 * sr; ++i)
        if ((i > sr / 5 && i < sr / 2) || (i > sr && i < sr * 3 / 2)) {
            samples.setSample(0, i, .27f * std::sin(.12f * i));
            samples.setSample(1, i, .14f * std::cos(.17f * i));
        }
    {
        std::unique_ptr<juce::OutputStream> stream = input.createOutputStream();
        auto writer = juce::WavAudioFormat().createWriterFor(
            stream, juce::AudioFormatWriterOptions().withSampleRate(sr).withNumChannels(2).withBitsPerSample(24));
        check(writer && writer->writeFromAudioSampleBuffer(samples, 0, samples.getNumSamples()),
              "stereo strip fixture");
    }
    s.tracks.add(name);
    auto state = object(), opt = object(), entry = object(), quChuJingYin = quChuJingYinSettings("Drum hits");
    put(quChuJingYin, "enabled", true);
    put(entry, "quChuJingYin", quChuJingYin);
    put(state, name, entry);
    put(opt, "preset", presetData("As recorded"));
    put(state, "sessionOptions", opt);
    auto r = review(s, {{name, analyse(input, settings.cache)}}, {}, state);
    RenderOptions o;
    o.destination = root.getChildFile("Stereo projects");
    o.aaf = o.liveSet = true;
    o.logic = false;
    o.reaper = false;
    auto folder = renderSession(s, r, settings, o).folder;
    auto meta = juce::JSON::parse(folder.getChildFile("Report/report.json"));
    auto row = meta["outputs"][0];
    auto title = folder.getFileName(), stem = row["output"].toString();
    auto xml = unzip(folder.getChildFile(title + ".dawproject"), "project.xml"),
         live = liveXml(folder.getChildFile(title + ".als"));
    auto edits = find(*xml, "Clip", "name", stem), als = find(*live, "AudioClip");
    check(edits.size() == 2 && als.size() == 2 && edits[0]->getDoubleAttribute("time") > 0 &&
              edits[0]->getDoubleAttribute("fadeInTime") > 0,
          "Strip silence gaps and edge fades in exported clips");
    auto left = folder.getChildFile("Audio/AAF/" + stem + ".L.wav"),
         right = folder.getChildFile("Audio/AAF/" + stem + ".R.wav");
    double rate = 0;
    auto original = readAudio(folder.getChildFile(row["path"].toString()), rate);
    auto l = readAudio(left, rate), rr = readAudio(right, rate);
    check(l.size() == 1 && rr.size() == 1 && original.size() == 2 && l[0] == original[0] && rr[0] == original[1],
          "Pro Tools mono external WAVs equal the stereo channels");
    auto file = folder.getChildFile(title + ".aaf");
    cfbtest::Reader cfb(file);
    String mobs = "/Header-2/Content-3b03/Mobs-1901", locator = "/EssenceDescription-4701/Locator-2f01{0}";
    auto url = [&](const cfbtest::Reader &doc, int slot) {
        auto bytes = doc.property(mobs + "{" + String(slot) + "}" + locator, 0x4001);
        return String(juce::CharPointer_UTF16((const juce::CharPointer_UTF16::CharType *)bytes.data()));
    };
    check(url(cfb, 1).endsWith(".L.wav") && url(cfb, 2).endsWith(".R.wav"), "external mono locator paths");
    auto seq = mobs + "{0}/Slots-4403{0}/Segment-4803/InputSegments-0b02{0}/InputSegments-0b02{0}";
    for (int i = 0; i < 2; ++i) {
        auto clip = seq + "/Components-1001{" + String(2 * i + 1) + "}";
        auto start = cfbtest::word(cfb.property(clip, 0x1201), 0, 8),
             length = cfbtest::word(cfb.property(clip, 0x0202), 0, 8);
        check(start == std::llround(edits[i]->getDoubleAttribute("time") * sr) &&
                  length == std::llround(edits[i]->getDoubleAttribute("duration") * sr) &&
                  std::abs(als[i]->getDoubleAttribute("Time") * .5 * sr - start) < .01,
              "same strip boundary in AAF, Live and DAWproject");
    }
    auto changed = meta["desk"].clone();
    auto ch = changed["channels"].getProperty(name, {});
    put(ch, "db", -12.);
    put(ch, "pan", .4);
    auto liveFile = folder.getChildFile(title + ".als");
    liveFile.appendText("user edit");
    auto fingerprint = juce::SHA256(liveFile);
    String error;
    check(sendCuHun(folder, changed, error), "send rough controls without a Reaper project: " + error);
    auto newLive = liveXml(folder.getChildFile(title + " (new render).als"));
    auto newDaw = unzip(folder.getChildFile(title + ".dawproject"), "project.xml");
    check(juce::SHA256(liveFile) == fingerprint && newLive &&
              std::abs(path(*find(*newLive, "AudioTrack")[0], "DeviceChain/Mixer/Pan/Manual")
                           .getDoubleAttribute("Value") -
                       .4) < 1e-9,
          "send protects a DAW-edited Live Set");
    check(std::abs(path(*find(*newDaw, "Track", "name", stem)[0], "Channel/Volume").getDoubleAttribute("value") -
                   faderGain(-12)) < 1e-9,
          "rough send updates external DAWproject");
    o.logic = true;
    renderSession(s, r, settings, o);
    cfbtest::Reader logic(file);
    check(url(logic, 1) == url(logic, 2) && !url(logic, 1).endsWith(".L.wav"),
          "Logic AAF uses original interleaved media for both channels");
}
} // namespace
int projectTests(const File &root, const Session &session, Review review, const Settings &preferences) {
    auto settings=preferences;
    settings.familyColours["Drums and percussion"]="a53d92";
    Checks check;
    compoundTests(root, check);
    stereoDelivery(root, settings, check);
    review.music = review.music.clone();
    put(review.music, "key", "C major");
    auto channel = object(), channels = object(), desk = object();
    put(channel, "db", -8.);
    put(channel, "pan", -.3);
    put(channels, "Kick In.wav", channel);
    auto vocal = object();
    put(vocal, "db", -3.);
    put(vocal, "mute", true);
    put(channels, "Ldvox.wav", vocal);
    put(desk, "channels", channels);
    review.cuHun = desk;
    RenderOptions o;
    o.destination = root.getChildFile("Project delivery");
    check(o.cubase, "Cubase Track Archive is the default DAWproject target");
#if JUCE_MAC
    check(o.logic, "Logic is the default AAF target on macOS");
#else
    check(!o.logic, "Pro Tools is the default AAF target outside macOS");
#endif
    o.splitParts = true;
    o.snapToGrid = true;
    setLanguage("es");
    auto dest = renderSession(session, review, settings, o).folder;
    setLanguage("en");
    auto spanish=dest.getChildFile("Report/report.html").loadFileAsString();
    check(spanish.contains("Archivos de proyecto") && spanish.contains("En Cubase, selecciona") &&
              spanish.contains("por el nombre"),"Spanish render report, import directions and type reason");
    auto title = dest.getFileName();
    auto file = [&](String ext) { return dest.getChildFile(title + ext); };
    auto report = [&] { return juce::JSON::parse(dest.getChildFile("Report/report.json")); };
    auto meta = report();
    auto archive = juce::parseXML(file(" - tiaoPingQi.xml"));
    check(archive && archive->hasTagName("tracklist2"), "Cubase Track Archive parses");
    var voice, kick;
    for (int i = 0; i < meta["outputs"].size(); ++i) {
        auto row = meta["outputs"][i];
        if (row["original"].toString() == "Ldvox.wav")
            voice = row;
        else
            kick = row;
    }
    auto points = readEnvelope(voice["levelEnvelope"]);
    auto ev = find(*archive, "obj", "class", "MAudioEvent");
    check(!points.empty() && ev.size() == 2, "Cubase Leveler events on both sides of part split");
    auto field = [&](Xml &e, String name) {
        for (auto *c : e.getChildIterator())
            if (c->getStringAttribute("name") == name)
                return c->getDoubleAttribute("value");
        throw std::runtime_error("Missing archive field");
    };
    double rate = meta["rate"];
    int checked = 0;
    double maxError = 0;
    for (auto *e : ev) {
        double start = field(*e, "Start");
        for (auto *pt : find(*e, "obj", "class", "MEnvelopePoint")) {
            double pos = (start + field(*pt, "Position")) / rate;
            maxError =
                std::max(maxError, std::abs(20 * std::log10(field(*pt, "Value") / envelopeGain(points, pos))));
            ++checked;
        }
    }
    check(checked > 5 && maxError < .01, "Cubase event gain matches Leveler to 0.01 dB");
    auto oldArchive = file(" - tiaoPingQi.xml");
    oldArchive.appendText("user archive edit");
    auto oldArchiveHash = juce::SHA256(oldArchive).toHexString();
    renderSession(session, review, settings, o);
    check(juce::SHA256(oldArchive).toHexString() == oldArchiveHash &&
              dest.getChildFile(title + " - tiaoPingQi (new render).xml").existsAsFile(),
          "modified Cubase archive protected");
    o.aaf = o.liveSet = true;
    o.logic = false;
    renderSession(session, review, settings, o);
    meta = report();
    check((int)meta["bits"] == 24, "Pro Tools PCM forced to 24 bit");
    auto xml = unzip(file(".dawproject"), "project.xml"), metadata = unzip(file(".dawproject"), "metadata.xml"),
         live = liveXml(file(".als"));
    check(xml && metadata && live && xml->hasTagName("Project") && live->hasTagName("Ableton") &&
              child(*metadata, "Title").getAllSubText() == title,
          "zip and gzip XML readback");
    auto structure = find(child(*xml, "Structure"), "Track");
    std::vector<String> names;
    for (auto t : structure)
        if (t->getStringAttribute("contentType") != "tracks" && t->getStringAttribute("id") != "master")
            names.push_back(t->getStringAttribute("name"));
    check(names.size() == 2 + meta["drums"].size() && names.front() == kick["output"].toString() &&
              names.back() == voice["output"].toString(),
          "DAWproject track count and preset order with drum MIDI after kit");
    auto &lane = path(*xml, "Structure");
    auto tracks = find(lane, "Track", "name", kick["output"]);
    auto &k = *tracks.at(0);
    check(lane.findParentElementOf(&k)->getStringAttribute("name") == kick["family"].toString() &&
              k.getStringAttribute("color") == "#" + kick["colour"].toString().getLastCharacters(6).toUpperCase(),
          "family folder and colour");
    check(k.getStringAttribute("color")=="#A53D92","custom family colour reaches DAWproject");
    auto approximately = [](double a, double b) { return std::abs(a - b) < 1.e-6; };
    check(approximately(path(k, "Channel/Volume").getDoubleAttribute("value"), faderGain(-8)) &&
              approximately(path(k, "Channel/Pan").getDoubleAttribute("value"), .35),
          "DAWproject fader and pan");
    check(path(*find(lane, "Track", "name", voice["output"]).at(0), "Channel/Mute").getBoolAttribute("value"),
          "DAWproject rough mute");
    auto clips = find(*xml, "Clip", "name", kick["output"]);
    auto marker = find(*xml, "Marker", "name", "Middle").at(0);
    double cut = marker->getDoubleAttribute("time");
    check(approximately(cut, 3.125) && clips.size() == 2 &&
              approximately(clips[1]->getDoubleAttribute("time"), cut) &&
              approximately(clips[0]->getDoubleAttribute("duration"), cut) &&
              approximately(clips[1]->getDoubleAttribute("playStart"), cut),
          "DAWproject clip and source offsets include grid lead-in");
    check(dest.getChildFile(kick["path"].toString()) ==
              File(path(*clips[0], "Audio/File").getStringAttribute("path")),
          "external audio resolves");
    auto &set = child(*live, "LiveSet");
    auto groups = find(child(set, "Tracks"), "GroupTrack");
    auto audio = find(child(set, "Tracks"), "AudioTrack");
    auto *kt = audio.at(0);
    check(groups.size() >= 3 && audio.size() == 2 &&
              path(*kt, "Name/EffectiveName").getStringAttribute("Value") == kick["output"].toString() &&
              child(*kt, "TrackGroupId").getIntAttribute("Value") == groups[0]->getIntAttribute("Id"),
          "ALS groups, order and routing");
    check(approximately(path(*kt, "DeviceChain/Mixer/Pan/Manual").getDoubleAttribute("Value"), -.3) &&
              approximately(path(*kt, "DeviceChain/Mixer/Volume/Manual").getDoubleAttribute("Value"),
                            faderGain(-8)) &&
              !path(*audio.back(), "DeviceChain/Mixer/Speaker/Manual").getBoolAttribute("Value"),
          "ALS mix state");
    auto alsClips = find(*kt, "AudioClip");
    auto q = cut * 2;
    check(alsClips.size() == 2 && approximately(alsClips[1]->getDoubleAttribute("Time"), q) &&
              approximately(child(*alsClips[0], "CurrentEnd").getDoubleAttribute("Value"), q) &&
              !child(*alsClips[1], "IsWarped").getBoolAttribute("Value"),
          "ALS unwarped part split in quarter notes");
    check(approximately(path(set, "Locators/Locators/Locator/Time").getDoubleAttribute("Value"), q) &&
              path(set, "Locators/Locators/Locator/Name").getStringAttribute("Value") == "Middle" &&
              find(set, "MidiNoteEvent").size() >= 3,
          "ALS locator and drum events");
    String storage = "/Header-2/Content-3b03", cm = storage + "/Mobs-1901{0}",
           seg = cm + "/Slots-4403{0}/Segment-4803/InputSegments-0b02{0}/InputSegments-0b02{0}";
    cfbtest::Reader aaf(file(".aaf"));
    check(aaf.folders.contains("/Header-2") && aaf.folders.contains(cm) &&
              aaf.folders.contains(storage + "/Mobs-1901{1}") && !aaf.folders.contains(storage + "/Mobs-1901{2}"),
          "AAF content storage, composition, external source and muted track omission");
    auto intProp = [&](String node, int pid) { return cfbtest::word(aaf.property(node, pid), 0, 8); };
    check(intProp(seg + "/Components-1001{0}", 0x0202) == std::llround(cut * rate) &&
              intProp(seg + "/Components-1001{1}", 0x1201) == std::llround(cut * rate),
          "AAF SourceClip duration and offset in samples");
    auto mark = cm + "/Slots-4403{1}/Segment-4803/Components-1001{0}";
    check(intProp(mark, 0x0601) == std::llround(cut * rate) && aaf.property(mark, 0x0602)[0] == 'M',
          "AAF event position and marker name");
    auto rpp = file(".rpp").loadFileAsString();
    check(rpp.contains("POSITION " + String(cut, 9)) && rpp.contains("MARKER 1 " + String(cut, 9)) &&
              rpp.contains("LENGTH " + String(cut, 9)),
          "same boundary and marker in Reaper, DAWproject, Live and AAF");
    auto outer = cm + "/Slots-4403{0}/Segment-4803";
    auto constant = [&](String op) {
        auto raw = aaf.property(op + "/Parameters-0b03{0}", 0x4d01);
        return double(cfbtest::word(raw, 17, 4)) / cfbtest::word(raw, 21, 4);
    };
    check(approximately(constant(outer), .35) &&
              approximately(constant(outer + "/InputSegments-0b02{0}"), faderGain(-8)),
          "AAF constant pan and gain operations");
    auto delta = object();
    put(delta, "bar", 2);
    put(delta, "bpm", 150.);
    put(review.music, "changes", juce::Array<var>{delta});
    renderSession(session, review, settings, o);
    auto mapped = unzip(file(".dawproject"), "project.xml");
    auto tempo = find(child(*mapped, "Arrangement"), "RealPoint");
    double change = renderGrid(review.music).atBar(1);
    check(tempo.size() == 2 && approximately(tempo.back()->getDoubleAttribute("time"), change) &&
              approximately(tempo.back()->getDoubleAttribute("value"), 150.),
          "DAWproject tempo change in seconds");
    auto mappedLive = liveXml(file(".als"));
    auto changeEvents = find(*mappedLive, "FloatEvent");
    check(approximately(changeEvents.back()->getDoubleAttribute("Time"), change * 2) &&
              approximately(changeEvents.back()->getDoubleAttribute("Value"), 150),
          "Live master tempo map");
    auto mi = file(".mid").createInputStream();
    juce::MidiFile smf;
    check(mi && smf.readFrom(*mi) && smf.getNumTracks() >= 2, "format-1 project MIDI");
    mi.reset();
    smf.convertTimestampTicksToSeconds();
    int nt = 0, noteCount = 0;
    bool meter = false, markOk = false, tempoOk = false, keyOk = false;
    for (int i = 0; i < smf.getNumTracks(); ++i)
        for (auto event : *smf.getTrack(i)) {
            auto &m = event->message;
            if (m.isTempoMetaEvent()) {
                ++nt;
                if (approximately(m.getTempoSecondsPerQuarterNote(), .4))
                    tempoOk = std::abs(m.getTimeStamp() - change) < .0001;
            }
            if (m.isKeySignatureMetaEvent())
                keyOk = m.isKeySignatureMajorKey() && m.getKeySignatureNumberOfSharpsOrFlats() == 0;
            if (m.isTimeSignatureMetaEvent()) {
                int a, b;
                m.getTimeSignatureInfo(a, b);
                meter = a == 4 && b == 4;
            }
            if (m.isMetaEvent() && m.getMetaEventType() == 6)
                markOk = m.getTextFromTextMetaEvent() == "Middle" && approximately(m.getTimeStamp(), 1.25);
            if (m.isNoteOn() && m.getNoteNumber() == 35 && m.getChannel() == 10)
                ++noteCount;
        }
    check(nt == 2 && tempoOk && meter && keyOk && markOk && noteCount == 3,
          "MIDI tempo, signature, named marker and drum channel read back");
    auto html = dest.getChildFile("Report/report.html").loadFileAsString();
    check(html.contains("AAF beta") && html.contains(title + ".mid") && html.contains(title + ".als") &&
              html.contains(title + ".dawproject"),
          "report lists written formats and AAF status");
    for (auto ext : {".aaf", ".als", ".rpp", ".mid", ".dawproject"})
        file(ext).appendText("user edit");
    auto result = renderSession(session, review, settings, o);
    check(result.written == 0 && result.skipped == 2, "project edits leave PCM untouched");
    for (auto ext : {".aaf", ".als", ".rpp", ".mid", ".dawproject"}) {
        auto alternate = file(" (new render)" + String(ext));
        check(alternate.existsAsFile() && juce::SHA256(alternate) != juce::SHA256(file(ext)),
              "protected sibling " + String(ext));
    }
    file(" (new render).als").appendText("second edit");
    auto second = juce::SHA256(file(" (new render).als"));
    renderSession(session, review, settings, o);
    check(juce::SHA256(file(" (new render).als")) == second &&
              report()["projectFiles"].getProperty(title + ".als", {})["path"].toString() !=
                  title + " (new render).als",
          "edited alternate protected on subsequent render");
    o.protectEdits = false;
    renderSession(session, review, settings, o);
    check(report()["projectFiles"].getProperty(title + ".als", {})["path"].toString() == title + ".als" &&
              liveXml(file(".als")),
          "explicit overwrite replaces managed canonical file");
    o.originals = true;
    renderSession(session, review, settings, o);
    auto originalsLive = liveXml(file(".als"));
    auto folders = find(*originalsLive, "GroupTrack");
    auto originals = std::find_if(folders.begin(), folders.end(), [&](const auto *track) {
        return path(*track, "Name/EffectiveName").getStringAttribute("Value") == "Originals";
    });
    check(originals != folders.end() && !path(**originals, "DeviceChain/Mixer/Speaker/Manual").getBoolAttribute("Value"),
          "Live originals group is muted");
    auto children = find(*originalsLive, "AudioTrack");
    check(std::count_if(children.begin(), children.end(), [&](const auto *track) {
              return child(*track, "TrackGroupId").getIntAttribute("Value") == (*originals)->getIntAttribute("Id");
          }) == 2, "Live references both original recordings under that group");
    cfbtest::Reader originalsAaf(file(".aaf"));
    check(originalsAaf.folders.contains(storage + "/Mobs-1901{1}") &&
              !originalsAaf.folders.contains(storage + "/Mobs-1901{2}"),
          "enabling originals keeps muted source tracks out of AAF");
    std::cout << "Project exporters, compound streams and protected re-render: " << check.count
              << " checks passed\n";
    return check.count;
}
