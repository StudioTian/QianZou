#include "SessionLibrary.h"
#include <memory>
#include "Tar.h"
#include "Music.h"
#include "Locale.h"
#include <algorithm>
#include <map>
#include <set>

namespace qianzou {
using juce::Result;
namespace {
File stateDir(const Settings &s, const Session &session) {
    return s.home.getChildFile("state").getChildFile(fileId(session.source));
}
File decisions(const File &dir, const String &id) {
    if (id == "original") return dir.withFileExtension(".json");
    return dir.getChildFile(id + ".json");
}
bool validName(const String &value) {
    return value.isNotEmpty() && safeName(value) == value && !value.containsAnyOf("\r\n\t");
}
bool validId(const String &id) {
    return id == "original" || (id.length() == 32 && id.containsOnly("0123456789abcdef"));
}
Result writeError() { return Result::fail(TRANS("Could not save session state")); }
Result invalidFile() { return Result::fail(TRANS("Invalid QianZou session file.")); }
Result store(const File &dir, const SessionEntry &entry) {
    if (!entry.valid) return invalidFile();
    auto data = object();
    put(data, "version", 1);
    put(data, "alias", entry.alias);
    put(data, "hidden", entry.hidden);
    put(data, "opened", entry.opened);
    put(data, "alternatives", var(entry.alternatives));
    put(data, "ids", var(entry.ids));
    put(data, "active", entry.active);
    return saveJson(dir.getChildFile("index.json"), data) ? Result::ok() : writeError();
}
var portableState(const Settings &settings, Session session, const SessionEntry &entry, int i) {
    entry.bind(session);
    session.decisionId = entry.ids[i];
    if (entry.ids.size() > 1) session.alternative = entry.alternatives[i];
    auto state = readState(settings, session);
    auto library = state["xiaoGuoQiChuanJieLibrary"];
    state.getDynamicObject()->removeProperty("xiaoGuoQiChuanJieLibrary");
    state.getDynamicObject()->removeProperty("portableChains");
    auto chains = object();
    auto collect = [&](auto &&self, const var &value) -> void {
        if (auto *obj = value.getDynamicObject()) {
            auto preset = value.getProperty("xiaoGuoQiChuanJie", {})["preset"].toString();
            if (preset.isNotEmpty() && library.hasProperty(preset)) put(chains, preset, library.getProperty(preset, {}));
            for (auto &p : obj->getProperties()) self(self, p.value);
        } else if (auto *array = value.getArray())
            for (auto &item : *array) self(self, item);
    };
    collect(collect, state);
    if (chains.getDynamicObject()->getProperties().size()) put(state, "portableChains", chains);
    state.getDynamicObject()->removeProperty("lastRenderFolder");
    return state;
}
bool validState(const var &state) {
    if (!state.getDynamicObject()) return false;
    for (auto key : {"sessionOptions", "timing", "hunYinQi", "cuHun", "notes", "portableChains"})
        if (state.hasProperty(key) && !state[key].getDynamicObject()) return false;
    if (state.hasProperty("copies")) {
        if (!state["copies"].isArray()) return false;
        for (auto &copy : *state["copies"].getArray())
            if (!copy["id"].isString() || !copy["parent"].isString()) return false;
    }
    for (auto &p : state.getDynamicObject()->getProperties())
        if (p.name.toString().endsWithIgnoreCase(".wav") && !p.value.isObject()) return false;
    return true;
}
String trackPrint(const File &file) {
    juce::FileInputStream in(file);
    if (!in.openedOk()) return {};
    juce::MemoryOutputStream sample;
    constexpr int block = 16384;
    auto length = in.getTotalLength();
    sample.writeInt64(length);
    sample.writeFromInputStream(in, block);
    if (length > block) {
        in.setPosition(std::max<juce::int64>(block, length - block));
        sample.writeFromInputStream(in, block);
    }
    return juce::SHA256(sample.getData(), sample.getDataSize()).toHexString();
}
using NameMap = std::map<String, String>;
NameMap matchTracks(const var &tracks, const Session &session) {
    StringArray available = session.tracks;
    for (const auto &track : *tracks.getArray()) available.removeString(track["path"].toString());
    NameMap names;
    for (bool byContent : {false, true}) {
        if (available.isEmpty()) break;
        std::map<String, StringArray> current, saved;
        auto basename = [](const String &name) { return name.fromLastOccurrenceOf("/", false, false).toLowerCase(); };
        for (const auto &track : *tracks.getArray()) {
            auto name = track["path"].toString();
            if (session.tracks.contains(name) || names.count(name)) continue;
            auto key = byContent ? track["sample"].toString() : basename(name);
            if (key.isNotEmpty()) saved[key].add(name);
        }
        if (saved.empty()) break;
        for (const auto &name : available) {
            auto key = byContent ? trackPrint(session.trackRoot.getChildFile(name)) : basename(name);
            if (saved.contains(key)) current[key].add(name);
        }
        for (const auto &[key, old] : saved)
            if (old.size() == 1 && current[key].size() == 1) {
                names[old[0]] = current[key][0];
                available.removeString(current[key][0]);
            }
    }
    return names;
}
var remapTracks(const var &value, const NameMap &names, String field = {}) {
    if (names.empty()) return value;
    if (auto *obj = value.getDynamicObject()) {
        auto result = object();
        for (auto &prop : obj->getProperties()) {
            auto key = prop.name.toString();
            bool trackKeys = field.isEmpty() || field == "channels" || field == "levels";
            auto name = names.find(key);
            put(result, trackKeys && name != names.end() ? name->second : key, remapTracks(prop.value, names, key));
        }
        return result;
    }
    if (auto *array = value.getArray()) {
        var result(juce::Array<var>{});
        for (auto &item : *array) result.append(remapTracks(item, names, field));
        return result;
    }
    if (value.isString() && StringArray{"parent", "reference", "joinTrack", "firstDesk", "primary", "link"}.contains(field))
        if (auto name = names.find(value.toString()); name != names.end()) return name->second;
    return value;
}
String noteTitle(const String &text) {
    auto lines = StringArray::fromLines(text.trim());
    for (auto line : lines) {
        line = line.trim();
        for (String prefix : StringArray{"Title:", "Song:", "Song title:", "Track title:", "Título:"_js, "曲名："_js, "歌名："_js, "# "})
            if (line.startsWithIgnoreCase(prefix)) {
                auto title = line.substring(prefix.length()).trim();
                if (validName(title)) return title;
            }
    }
    if (lines.size() > 1 && double(parseNotes(lines[1])["bpm"]) > 0) {
        auto heading = lines[0].trim();
        if (validName(heading) && heading.length() <= 64 && !heading.containsAnyOf(":;.?!") &&
            !tokens(heading).contains("notes") && !heading.equalsIgnoreCase("readme")) return heading;
    }
    return {};
}
}

String Session::title(bool includeExtension) const {
    auto name = alias.isNotEmpty() ? alias : archive && !includeExtension ? source.getFileNameWithoutExtension()
                                                                          : source.getFileName();
    if (alias.isEmpty() && archive && !includeExtension && source.getFileName().endsWithIgnoreCase(".tar.gz"))
        name = name.dropLastCharacters(4);
    return alternative.isEmpty() ? name : name + " · "_js + alternative;
}
String renderTitle(const Session &session) {
    auto title = session.title();
    auto name = safeName(title);
    if (session.alternative.isNotEmpty() && title.length() > 140)
        name = name.substring(0, 125) + "-" + juce::SHA256(title.toUTF8()).toHexString().substring(0, 12);
    return name;
}
File sessionCache(const Settings &s, const Session &session) {
    return s.cache.getChildFile("sessions").getChildFile(fileId(session.source));
}
SessionEntry sessionEntry(const Settings &s, const Session &session) {
    auto dir = stateDir(s, session);
    auto index = juce::JSON::parse(dir.getChildFile("index.json"));
    SessionEntry e;
    e.valid = !dir.getChildFile("index.json").exists();
    e.opened = decisions(dir, "original").existsAsFile();
    if (index["version"] == var(1) && index["ids"].size() > 0 &&
        index["alternatives"].size() == index["ids"].size() && index["active"].isInt() &&
        juce::isPositiveAndBelow(int(index["active"]), index["ids"].size())) {
        StringArray ids, names;
        for (int i = 0; i < index["ids"].size(); ++i) {
            auto id = index["ids"][i].toString(), name = index["alternatives"][i].toString();
            if (!validId(id) || !validName(name) || names.contains(name, true) || ids.contains(id)) return e;
            ids.add(id);
            names.add(name);
        }
        e.ids = ids;
        e.valid = true;
        e.alternatives = names;
        e.active = index["active"];
        e.alias = index["alias"].toString();
        e.opened = index["opened"];
        e.hidden = index["hidden"];
    }
    for (auto &id : e.ids)
        if (decisions(dir, id).withFileExtension(".render.json").existsAsFile()) e.rendered = true;
    return e;
}
void SessionEntry::bind(Session &session) const {
    session.alias = alias;
    session.alternative = ids.size() > 1 ? alternatives[active] : String{};
    session.decisionId = ids[active];
}
bool SessionEntry::matches(const Session &session, String query, bool showHidden) const {
    return (!hidden || showHidden) && (alias.containsIgnoreCase(query.trim()) ||
                                        session.source.getFileName().containsIgnoreCase(query.trim()));
}
File stateFile(const Settings &s, const Session &session) {
    auto id = session.decisionId;
    if (id.isEmpty()) {
        auto entry = sessionEntry(s, session);
        id = entry.ids[entry.active];
    }
    return decisions(stateDir(s, session), id);
}
bool markSessionOpened(const Settings &s, const Session &session, const var &state) {
    auto entry = sessionEntry(s, session);
    if (!entry.valid) return false;
    auto file = stateFile(s, session);
    if (!file.existsAsFile() && !saveState(file, state)) return false;
    auto dir = stateDir(s, session);
    if (entry.opened || !dir.getChildFile("index.json").exists()) return true;
    entry.opened = true;
    return store(dir, entry).wasOk();
}
Result renameSession(const Settings &s, const Session &session, String name) {
    auto e = sessionEntry(s, session);
    name = name.trim();
    if (name.isNotEmpty() && !validName(name)) return Result::fail(TRANS("Choose a valid file name."));
    e.alias = name == session.source.getFileName() ? String{} : name;
    return store(stateDir(s, session), e);
}
Result hideSession(const Settings &s, const Session &session, bool hidden) {
    auto e = sessionEntry(s, session);
    e.hidden = hidden;
    return store(stateDir(s, session), e);
}
Result selectAlternative(const Settings &s, const Session &session, int index) {
    auto e = sessionEntry(s, session);
    if (!juce::isPositiveAndBelow(index, e.ids.size())) return invalidFile();
    e.active = index;
    return store(stateDir(s, session), e);
}
namespace {
Result branch(const Settings &s, const Session &session, String name, bool restart) {
    auto dir = stateDir(s, session);
    auto e = sessionEntry(s, session);
    if (!e.valid) return invalidFile();
    if (restart) {
        name = TRANS("Before start over");
        for (int n = 2; e.alternatives.contains(name, true); ++n) name = TRANS("Before start over") + " " + String(n);
    }
    if (!validName(name) || e.alternatives.contains(name, true))
        return Result::fail(TRANS("Choose a unique alternative name that can be used in a file name."));
    Session current = session;
    e.bind(current);
    auto state = readState(s, current);
    state.getDynamicObject()->removeProperty("lastRenderFolder");
    auto id = juce::Uuid().toString();
    auto newFile = decisions(dir, id);
    if (!saveState(newFile, restart ? object() : state)) return writeError();
    // Freeze the effective workflow defaults before the first branch changes them.
    if (!saveState(stateFile(s, current), state)) {
        newFile.deleteFile();
        return writeError();
    }
    e.alternatives.add(name);
    if (restart) {
        auto previous = e.ids[e.active];
        e.ids.add(previous);
        e.ids.set(e.active, id);
    } else {
        e.ids.add(id);
        e.active = e.ids.size() - 1;
    }
    auto result = store(dir, e);
    if (result.failed()) newFile.deleteFile();
    return result;
}
}
Result newAlternative(const Settings &s, const Session &session, String name) {
    return branch(s, session, name.trim(), false);
}
Result restartAlternative(const Settings &s, const Session &session) { return branch(s, session, {}, true); }
double pickerTempo(const Settings &s, const Session &session) {
    auto state = juce::JSON::parse(stateFile(s, session));
    auto info = juce::JSON::parse(sessionCache(s, session).getChildFile("tempo.json"));
    auto timing = state["timing"];
    if (timing["tempoSource"] == "detected" && double(info["measured"]) > 0) return info["measured"];
    if (double(timing["bpm"]) > 0) return timing["bpm"];
    if (auto pasted = state["notes"]["message"].toString(); pasted.isNotEmpty())
        if (double bpm = parseNotes(pasted)["bpm"]; bpm > 0) return bpm;
    if (double bpm = info["bpm"]; bpm > 0) return bpm;
    for (auto &name : session.notes) {
        auto file = session.trackRoot.getChildFile(name);
        if (file.existsAsFile() && file.hasFileExtension("txt;md"))
            if (double bpm = parseNotes(documentText(file))["bpm"]; bpm > 0) return bpm;
    }
    return 0;
}
String suggestSessionName(const Settings &s, const Session &session) {
    auto state = juce::JSON::parse(stateFile(s, session));
    if (auto title = noteTitle(state["notes"]["message"].toString()); title.isNotEmpty()) return title;
    for (auto docs : {state["notes"]["documents"], readDocuments(session)})
        for (int i = 0; i < docs.size(); ++i)
            if (auto title = noteTitle(docs[i]["text"].toString()); title.isNotEmpty()) return title;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    for (auto &name : session.tracks) {
        auto file = session.trackRoot.getChildFile(name);
        if (!file.existsAsFile() || !file.hasFileExtension("wav;wave")) continue;
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (reader)
            for (auto key : {juce::WavAudioFormat::riffInfoTitle, "Title", "PROJECT"})
                if (auto title = reader->metadataValues.getValue(key, {}).trim(); validName(title)) return title;
    }
    for (auto &ref : session.references) {
        auto title = session.trackRoot.getChildFile(ref).getFileNameWithoutExtension();
        if (validName(title) && !StringArray{"ref", "mix", "reference", "master", "reference mix"}.contains(title, true))
            return title;
    }
    if (session.archive) {
        if (!session.tracks.isEmpty()) {
            auto folder = session.tracks[0].upToFirstOccurrenceOf("/", false, false);
            if (session.tracks[0].containsChar('/') && validName(folder)) return folder;
        }
        return session.source.getFileNameWithoutExtension();
    }
    return {};
}

Result savePortableSession(const File &file, const Settings &s, const Session &session) {
    auto e = sessionEntry(s, session);
    if (!e.valid) return invalidFile();
    auto library = s.library;
    if (library == File{} || (session.source != library && !session.source.isAChildOf(library)))
        library = session.source.getParentDirectory();
    auto doc = object();
    put(doc, "format", "QianZou Session");
    put(doc, "version", 1);
    put(doc, "library", library.getFullPathName());
    put(doc, "source", session.source == library ? "." : session.source.getRelativePathFrom(library).replaceCharacter('\\', '/'));
    put(doc, "alias", e.alias);
    put(doc, "active", e.active);
    var tracks(juce::Array<var>{});
    for (auto &name : session.tracks) {
        auto track = object();
        put(track, "path", name);
        put(track, "sample", trackPrint(session.trackRoot.getChildFile(name)));
        tracks.append(track);
    }
    put(doc, "tracks", tracks);
    var entries(juce::Array<var>{});
    for (int i = 0; i < e.ids.size(); ++i) {
        auto disk = decisions(stateDir(s, session), e.ids[i]);
        if (disk.exists() && !juce::JSON::parse(disk).getDynamicObject()) return invalidFile();
        auto item = object();
        put(item, "name", e.alternatives[i]);
        put(item, "state", portableState(s, session, e, i));
        entries.append(item);
    }
    put(doc, "alternatives", entries);
    return saveJson(file, doc) ? Result::ok() : writeError();
}
Result openPortableSession(const File &file, const Settings &s, File &library, File &source) {
    auto records = juce::JSON::parse("[" + file.loadFileAsString() + "]");
    if (!records.isArray() || records.size() != 1) return invalidFile();
    auto doc = records[0];
    if (!doc.getDynamicObject() || doc["format"].toString() != "QianZou Session")
        return Result::fail(TRANS("This file is not a QianZou session."));
    if (!doc["version"].isInt() || int(doc["version"]) != 1)
        return Result::fail(TRANS("Unsupported QianZou session version."));
    auto relative = doc["source"].toString(), path = doc["library"].toString();
    const auto &items = doc["alternatives"];
    auto nativePath = File::isAbsolutePath(path);
    bool absoluteLibrary = nativePath || path.startsWithChar('/') || path.startsWith("\\\\") ||
        (path.length() > 2 && path[1] == ':' && (path[2] == '\\' || path[2] == '/'));
    if (!doc["source"].isString() || relative.isEmpty() || File::isAbsolutePath(relative) ||
        relative.containsAnyOf(":\\") || StringArray::fromTokens(relative, "/", "").contains("..") ||
        !doc["library"].isString() || !absoluteLibrary || !doc["active"].isInt() ||
        !items.isArray() || !juce::isPositiveAndBelow(int(doc["active"]), items.size())) return invalidFile();
    if (!doc["tracks"].isArray()) return invalidFile();
    std::set<String> trackNames;
    for (const auto &track : *doc["tracks"].getArray())
        if (!track["path"].isString() || track["path"].toString().isEmpty() ||
            !track["sample"].isString() || !trackNames.insert(track["path"].toString()).second) return invalidFile();
    SessionEntry entry;
    entry.alias = doc["alias"].toString();
    if (!doc["alias"].isString() || (entry.alias.isNotEmpty() && !validName(entry.alias))) return invalidFile();
    entry.alternatives.clear();
    entry.ids.clear();
    entry.active = doc["active"];
    entry.opened = true;
    for (const auto &item : *items.getArray()) {
        auto name = item["name"].toString();
        if (!item["name"].isString() || !validName(name) || entry.alternatives.contains(name, true) ||
            !validState(item["state"])) return invalidFile();
        entry.alternatives.add(name);
        entry.ids.add(juce::Uuid().toString());
    }
    File root = nativePath ? File(path) : s.library;
    if (root == File{}) return Result::fail(TRANS("The source session could not be found in the library."));
    auto locate = [&](const File &base) { return relative == "." ? base : base.getChildFile(relative); };
    if (!locate(root).exists() && s.library.isDirectory()) root = s.library;
    auto target = locate(root);
    if (!root.isDirectory() || !target.exists() ||
        (!target.isDirectory() && !target.hasFileExtension("zip;rar;7z") && !isTar(target)))
        return Result::fail(TRANS("The source session could not be found in the library."));
    Session session{target, !target.isDirectory()};
    StringArray pending;
    auto available = prepare(session, s, {}, &pending);
    if (available.failed())
        return Result::fail(TRANS("The source session could not be found in the library."));
    auto names = matchTracks(doc["tracks"], session);
    auto dir = stateDir(s, session);
    auto previous = sessionEntry(s, session);
    if (!previous.valid) return invalidFile();
    auto rollback = [&] {
        for (auto &id : entry.ids) {
            decisions(dir, id).deleteFile();
            decisions(dir, id).withFileExtension(".render.json").deleteFile();
        }
        return writeError();
    };
    for (int i = 0; i < items.size(); ++i) {
        auto fresh = decisions(dir, entry.ids[i]);
        if (!saveState(fresh, remapTracks(items[i]["state"], names))) return rollback();
        int old = previous.alternatives.indexOf(entry.alternatives[i], true);
        if (old >= 0) {
            auto location = decisions(dir, previous.ids[old]).withFileExtension(".render.json");
            if (location.existsAsFile() && !location.copyFileTo(fresh.withFileExtension(".render.json"))) return rollback();
        }
    }
    if (store(dir, entry).failed()) return rollback();
    for (auto &id : previous.ids) {
        auto old = decisions(dir, id);
        old.deleteFile();
        old.withFileExtension(".render.json").deleteFile();
    }
    library = root;
    source = target;
    return Result::ok();
}
Result removeSession(const Settings &s, const Session &session, juce::int64 &freed, File &backup) {
    auto dir = stateDir(s, session);
    auto original = decisions(dir, "original");
    auto location = original.withFileExtension(".render.json");
    freed = 0;
    backup = File{};
    if (original.exists() || dir.exists() || location.exists()) {
        auto target = s.home.getChildFile("backups").getNonexistentChildFile(safeName(session.title()), ".qianzou");
        auto saved = savePortableSession(target, s, session);
        if (saved.failed()) return saved;
        backup = target;
    }
    std::set<File> paths{original, location, dir, sessionCache(s, session), s.cache.getChildFile("reference").getChildFile(fileId(session.source))};
    auto trackRoot = session.archive ? extractionFolder(session.source, s) : session.source;
    for (auto &track : session.tracks) {
        auto key = fileId(trackRoot.getChildFile(track));
        for (auto ext : {".json", ".sound.json"}) paths.insert(s.cache.getChildFile("analysis").getChildFile(key + ext));
    }
    if (session.archive) paths.insert(trackRoot);
    auto members = juce::JSON::parse(sessionCache(s, session).getChildFile("members.json"));
    if (auto *obj = members.getDynamicObject())
        for (const auto &p : obj->getProperties()) {
            auto id = p.name.toString();
            if (id.length() != 64 || !id.containsOnly("0123456789abcdef")) continue;
            if (p.value == var("extract")) paths.insert(s.cache.getChildFile("extract").getChildFile(id));
            if (p.value == var("analysis"))
                for (auto ext : {".json", ".sound.json"}) paths.insert(s.cache.getChildFile("analysis").getChildFile(id + ext));
        }
    auto sessionId = fileId(session.source);
    for (const auto &meta : s.cache.getChildFile("hunYinQi").findChildFiles(File::findFiles, false, "*.json"))
        if (juce::JSON::parse(meta)["sessionId"].toString() == sessionId) {
            paths.insert(meta);
            paths.insert(meta.withFileExtension(".pcm"));
        }
    for (auto &path : paths) {
        juce::int64 size = 0;
        if (path.isDirectory() && !path.isSymbolicLink()) {
            for (auto &file : path.findChildFiles(File::findFiles, true, "*", File::FollowSymlinks::no)) size += file.getSize();
        } else size = path.getSize();
        if (!path.deleteRecursively(false)) return Result::fail(TRANS("Could not remove session data.") + " " + path.getFullPathName());
        freed += size;
    }
    if (backup.existsAsFile()) freed = std::max<juce::int64>(0, freed - backup.getSize());
    return Result::ok();
}
} // namespace qianzou
