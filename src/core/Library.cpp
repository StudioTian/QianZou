#include "Core.h"
#include <cstddef>
#include "SessionLibrary.h"
#include "Platform.h"
#include "Tar.h"
#include <algorithm>
#include <filesystem>
#include <map>
#include <set>
#include <memory>
#include <system_error>
#include <utility>
#include <vector>

namespace qianzou {
String fileId(const File &f) {
    auto path = f.getFullPathName();
#if JUCE_WINDOWS
    path = path.toLowerCase();
#endif
    return juce::SHA256(path.toUTF8()).toHexString();
}
bool windowsDevice(const String &base) {
    return StringArray{"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"}.contains(base) ||
           (base.length() == 4 && (base.startsWith("COM") || base.startsWith("LPT")) &&
            juce::CharacterFunctions::isDigit(base[3]));
}
static bool writeText(const File &file, const String &text) {
    // Concurrent first writes can create any of the same parent directories.
    // create_directories treats an already-created directory as success.
    std::error_code error;
    std::filesystem::create_directories(std::filesystem::u8path(file.getParentDirectory().getFullPathName().toStdString()), error);
    if (error) return false;
    // Two SHA-256 cache keys can already put the destination close to MAX_PATH.
    juce::TemporaryFile temp(file, file.getSiblingFile(juce::Uuid().toString() + ".tmp"));
    {
        auto out = temp.getFile().createOutputStream();
        if (!out || !out->writeText(text, false, false, "\n")) return false;
        out->flush();
        if (out->getStatus().failed()) return false;
    }
    return temp.overwriteTargetFileWithTemporary();
}
bool saveJson(const File &file, const var &value) { return writeText(file, juce::JSON::toString(value, true)); }
static String scalar(String value) {
    value = value.trim();
    if (value.startsWithChar('"')) {
        auto parsed = juce::JSON::parse("[" + value + "]");
        return parsed.size() == 1 ? parsed[0].toString() : String{};
    }
    if (value.startsWithChar('\'')) return value.unquoted().replace("''", "'");
    return value == "null" ? String{} : value;
}
static String stripComment(String line) {
    juce::juce_wchar quote = 0;
    for (int i = 0; i < line.length(); ++i) {
        auto c = line[i];
        if (quote == '"' && c == '\\') {
            ++i;
            continue;
        }
        if (quote && c == quote)
            quote = 0;
        else if (!quote && (c == '"' || c == '\''))
            quote = c;
        else if (!quote && c == '#' && (!i || juce::CharacterFunctions::isWhitespace(line[i - 1])))
            return line.substring(0, i);
    }
    return line;
}
Settings Settings::load(File dir) {
    Settings s;
    s.home = dir;
    s.cache = dir.getChildFile("cache");
    String section;
    for (auto raw : StringArray::fromLines(dir.getChildFile("settings.yaml").loadFileAsString())) {
        auto line = stripComment(raw).trimEnd();
        auto split = line.indexOfChar(':');
        if (split < 0) continue;
        auto key = scalar(line.substring(0, split)), val = scalar(line.substring(split + 1));
        if (!line.startsWithChar(' ')) {
            section.clear();
            if (val.isEmpty() || key == "library" || key == "user_aliases") {
                section = key;
                continue;
            }
        }
        if(section=="instrument_colors"){
            if(val.length()==6 && val.containsOnly("0123456789abcdefABCDEF"))s.familyColours[key]=val.toLowerCase();
            continue;
        }
        if (section == "user_aliases") {
            s.aliases[normaliseAlias(key)] = val;
            continue;
        }
        auto path = [&](File &target) {
            if (File::isAbsolutePath(val)) target = File(val);
        };
        if (section == "hunYinQi") {
            double d = val.getDoubleValue();
            int n = val.getIntValue();
            if (key == "pan_law" && (d == -3 || d == 0 || d == -4.5 || d == -6))
                s.panLaw = d;
            if (key == "vu_zero")
                s.vuZero = d == -14 ? -14 : -18;
            if (key == "vu_ms")
                s.vuMs = n == 600 ? 600 : 300;
            if (key == "rate" && (n == 0 || n == 44100 || n == 48000 || n == 88200 || n == 96000))
                s.mixRate = n;
            if (key == "bits" && (n == 0 || n == 16 || n == 24 || n == 32))
                s.mixBits = n;
            if (key == "mp3_kbps" && (n == 128 || n == 192 || n == 256 || n == 320))
                s.mp3Kbps = n;
            if (key == "lame")
                path(s.lame);
        } else if (section == "render" && key == "dc_mode" &&
                   StringArray{"auto", "mean", "filter", "off"}.contains(val))
            s.dcMode = val;
        else if (section == "fixes" && key == "hpf_order" && StringArray{"1", "2", "4"}.contains(val))
            s.hpfOrder = val.getIntValue();
        else if (section == "fixes" && key == "hum_method")
            s.humMethod = val.equalsIgnoreCase("notch") ? "notch" : "subtract";
        else if (section == "fixes" && key == "gain_max_boost_db")
            s.maxBoost = std::clamp(val.getDoubleValue(), 0., 60.);
        else if (section == "library") {
            if (key == "max_depth") s.maxDepth = juce::jlimit(0, 32, val.getIntValue());
            if (key == "seven_zip_path") path(s.sevenZip);
        } else if (section.isNotEmpty()) {
            continue;
        } else if (key == "cache_dir")
            path(s.cache);
        else if (key == "ui_theme")
            { for(String theme:{"Cream","Ink","Air","Graphite"})if(val.equalsIgnoreCase(theme))s.theme=theme; }
        else if(key=="ui_language" && StringArray{"en","es","zh-Hant","auto"}.contains(val))s.language=val;
        else if (key == "last_library")
            path(s.library);
        else if (key == "last_session")
            path(s.lastSession);
        else if (key == "table_columns")
            s.columns = val;
        else if (key == "show_summary")
            s.summary = val != "false";
    }
    return s;
}
bool Settings::save() const {
    auto quote = [](String v) { return juce::JSON::toString(var(v), true); };
    auto file = home.getChildFile("settings.yaml");
    String other, libraryExtras, fixExtras, renderExtras, mixExtras, section;
    const StringArray known{"cache_dir",    "ui_theme", "last_library", "last_session", "table_columns",
                            "ui_language", "instrument_colors", "show_summary", "library", "user_aliases", "fixes", "render", "hunYinQi"};
    for (auto raw : StringArray::fromLines(file.loadFileAsString())) {
        auto line = stripComment(raw).trim();
        if (line.isEmpty()) continue;
        auto key = line.upToFirstOccurrenceOf(":", false, false);
        if (!raw.startsWithChar(' ')) section = key;
        if (!known.contains(section))
            other += raw + "\n";
        else if (section == "hunYinQi" && raw.startsWithChar(' ') &&
                 !StringArray{"pan_law", "vu_zero", "vu_ms", "rate", "bits", "mp3_kbps", "lame"}.contains(key))
            mixExtras += raw + "\n";
        else if (section == "library" && raw.startsWithChar(' ') && key != "max_depth" && key != "seven_zip_path")
            libraryExtras += raw + "\n";
        else if (section == "render" && raw.startsWithChar(' ') && key != "dc_mode")
            renderExtras += raw + "\n";
        else if (section == "fixes" && raw.startsWithChar(' ') && key != "hum_method" && key != "hpf_order" &&
                 key != "gain_max_boost_db")
            fixExtras += raw + "\n";
    }
    String text =
        "cache_dir: " + quote(cache.getFullPathName()) + "\nui_theme: " + theme + "\nui_language: " + language +
        "\nlast_library: " + quote(library.getFullPathName()) +
        "\nlast_session: " + quote(lastSession.getFullPathName()) + "\ntable_columns: " + quote(columns) +
        "\nshow_summary: " + (summary ? "true" : "false") + "\nlibrary:\n  max_depth: " + String(maxDepth) +
        "\n  seven_zip_path: " + (sevenZip == File{} ? String("null") : quote(sevenZip.getFullPathName())) + "\n" +
        libraryExtras + "fixes:\n  hum_method: " + humMethod + "\n  gain_max_boost_db: " + String(maxBoost) +
        "\n  hpf_order: " + String(hpfOrder) + "\n" + fixExtras + "render:\n  dc_mode: " + dcMode +
        "\n" + renderExtras + "user_aliases:\n";
    for (const auto &[alias, type] : aliases)
        text += "  " + quote(alias) + ": " + quote(type) + "\n";
    text+="instrument_colors:\n";
    for(auto& [family,rgb]:familyColours)text+="  "+quote(family)+": "+quote(rgb)+"\n";
    text += "hunYinQi:\n  pan_law: " + String(panLaw, 1) + "\n  vu_zero: " + String((int)vuZero) +
            "\n  vu_ms: " + String(vuMs) + "\n  rate: " + String(mixRate) + "\n  bits: " + String(mixBits) +
            "\n  mp3_kbps: " + String(mp3Kbps) + "\n  lame: " + quote(lame.getFullPathName()) + "\n" + mixExtras;
    return writeText(file, text + other);
}

namespace {
bool audio(const String &s) {
    return StringArray{"wav", "wave", "aif", "aiff", "flac"}.contains(s.fromLastOccurrenceOf(".", false, false),
                                                                      true);
}
bool note(const String &s) {
    return StringArray{"txt", "md", "rtf", "docx", "pdf"}.contains(s.fromLastOccurrenceOf(".", false, false), true);
}
void record(Session &s, const String &name) {
    if (audio(name)) {
        s.tracks.add(name);
        auto t = tokens(name);
        if (t.contains("ref") || t.contains("reference") || t.contains("mix") || t.contains("master"))
            s.references.add(name);
    } else if (note(name))
        s.notes.add(name);
}
bool safeName(const String &name) {
    if (name.isEmpty() || name.startsWithChar('/') || name.containsAnyOf(":*?\"<>|\r\n") || name.containsChar('\\'))
        return false;
    for (auto part : StringArray::fromTokens(name, "/", "")) {
        auto base = part.upToFirstOccurrenceOf(".", false, false).toUpperCase();
        if (part.isEmpty() || part == "." || part == ".." || part.endsWithChar('.') || part.endsWithChar(' ') ||
            windowsDevice(base))
            return false;
    }
    return true;
}
File sevenZip(const Settings &settings) {
    if (settings.sevenZip != File{}) return settings.sevenZip;
    return findSevenZip();
}
struct Member {
    String name;
    juce::int64 size;
    int index;
    juce::int64 offset;
};
juce::Result members(const File &file, const Settings &settings, std::vector<Member> &result, const Cancel &cancel) {
    using juce::Result;
    std::set<String> seen;
    auto add = [&](String name, juce::int64 size, int index, bool link, juce::int64 offset = 0) {
        name = name.replaceCharacter('\\', '/');
        if (!audio(name) && !note(name)) return true;
        if (link || !safeName(name) || size < 0 || !seen.insert(name.toLowerCase()).second) return false;
        result.push_back({name, size, index, offset});
        return true;
    };
    if (isTar(file))
        return listTar(file, [&](String name, juce::int64 size, juce::int64 offset, bool link) {
            return add(name, size, -1, link, offset);
        }, cancel);
    if (file.hasFileExtension("zip")) {
        juce::ZipFile zip(file);
        if (!zip.getNumEntries()) {
            juce::FileInputStream in(file);
            // An empty ZIP consists of its end-of-central-directory record and optional comment.
            if (in.openedOk() && in.readInt() == 0x06054b50 && in.readInt64() == 0 && in.readInt64() == 0 &&
                in.getTotalLength() == 22 + static_cast<unsigned short>(in.readShort()))
                return Result::ok();
            return Result::fail("Empty or unreadable ZIP directory");
        }
        for (int i = 0; i < zip.getNumEntries(); ++i) {
            auto e = zip.getEntry(i);
            if (!add(e->filename, e->uncompressedSize, i, e->isSymbolicLink))
                return Result::fail("Unsafe or ambiguous ZIP member name");
        }
    } else {
        auto exe = sevenZip(settings);
        if (!exe.existsAsFile())
            return Result::fail("7-Zip was not found. Set library.seven_zip_path in settings.yaml.");
        juce::ChildProcess proc;
        if (!proc.start(
                {exe.getFullPathName(), "l", "-ba", "-slt", "-sccUTF-8", "-p-", "--", file.getFullPathName()}))
            return Result::fail("Cannot start 7-Zip");
        auto lines = StringArray::fromLines(proc.readAllProcessOutput());
        if (!proc.waitForProcessToFinish(5000) || proc.getExitCode() != 0)
            return Result::fail("7-Zip could not list the archive");
        lines.add("");
        String name;
        juce::int64 size = -1;
        bool link = false;
        for (auto line : lines) {
            if (line.startsWith("Path = "))
                name = line.substring(7);
            else if (line.startsWith("Size = "))
                size = line.substring(7).getLargeIntValue();
            else if (line.startsWith("Symbolic Link = ") || line.startsWith("Hard Link = "))
                link = true;
            else if (line.isEmpty() && name.isNotEmpty()) {
                if (!add(name, size, -1, link)) return Result::fail("Unsafe or ambiguous archive member name");
                name.clear();
                size = -1;
                link = false;
            }
        }
    }
    return Result::ok();
}
File extractionRoot(const File &source, const Settings &s) {
    auto stamp = fileId(source) + ":" + String(source.getSize()) + ":" +
                 String(source.getLastModificationTime().toMilliseconds());
    return s.cache.getChildFile("extract").getChildFile(juce::SHA256(stamp.toUTF8()).toHexString());
}
void rememberMeasurements(const Session &session, const Settings &settings) {
    auto file = sessionCache(settings, session).getChildFile("members.json");
    auto prior = juce::JSON::parse(file);
    auto members = copyObject(prior);
    for (auto &name : session.tracks)
        put(members, fileId(session.trackRoot.getChildFile(name)), "analysis");
    if (session.archive) put(members, session.trackRoot.getFileName(), "extract");
    if (!prior.isObject() || prior.getDynamicObject()->getProperties().size() != members.getDynamicObject()->getProperties().size())
        saveJson(file, members);
}
Session archiveSession(const File &file, const Settings &s, const Cancel &cancel) {
    Session session{file, true};
    session.trackRoot = extractionRoot(file, s);
    std::vector<Member> files;
    auto status = members(file, s, files, cancel);
    for (const auto &entry : files)
        record(session, entry.name);
    session.error = status.getErrorMessage();
    session.tracks.sortNatural();
    return session;
}
void visit(const File &dir, int depth, const Settings &s, const Cancel &cancel, std::vector<Session> &sessions) {
    if ((cancel && cancel()) || dir == s.cache || dir.isSymbolicLink()) return;
    Session folder{dir};
    folder.trackRoot = dir;
    for (auto &child : dir.findChildFiles(File::findFilesAndDirectories, false)) {
        if (cancel && cancel()) return;
        if (child.isSymbolicLink()) continue;
        if (child.isDirectory()) {
            if (depth < s.maxDepth) visit(child, depth + 1, s, cancel, sessions);
        } else if (child.hasFileExtension("zip;7z;rar") || isTar(child)) {
            auto session = archiveSession(child, s, cancel);
            if (session.tracks.size() >= 2 || session.error.isNotEmpty()) sessions.push_back(std::move(session));
        } else
            record(folder, child.getFileName());
    }
    if (folder.tracks.size() >= 2) {
        folder.tracks.sortNatural();
        sessions.push_back(std::move(folder));
    }
}
} // namespace
File extractionFolder(const File &source, const Settings &s) { return extractionRoot(source, s); }
std::vector<Session> scanLibrary(const File &root, const Settings &s, const Cancel &cancel) {
    std::vector<Session> result;
    if (root.isDirectory()) visit(root, 0, s, cancel, result);
    std::sort(result.begin(), result.end(), [](const auto &a, const auto &b) { return a.source < b.source; });
    std::map<juce::int64, std::vector<Session *>> sizes;
    for (auto &session : result)
        if (session.archive && session.error.isEmpty()) sizes[session.source.getSize()].push_back(&session);
    for (auto &[size, candidates] : sizes) {
        if (candidates.size() < 2) continue;
        std::map<String, String> originals;
        for (auto *session : candidates) {
            if (cancel && cancel()) break;
            auto hash = juce::SHA256(session->source).toHexString();
            auto [it, first] = originals.emplace(hash, session->source.getFileName());
            if (!first) session->copyOf = it->second;
        }
    }
    return result;
}
juce::Result prepare(Session &session, const Settings &settings, const Cancel &cancel, StringArray *pendingExtraction,
                     const ItemProgress &extracted) {
    using juce::Result;
    if (pendingExtraction) pendingExtraction->clear();
    if (!session.source.exists()) return Result::fail("Session source is missing");
    session.error.clear();
    session.tracks.clear();
    session.references.clear();
    session.notes.clear();
    session.unreadable.clear();
    if (session.archive) {
        auto root = extractionRoot(session.source, settings);
        session.trackRoot = root;
        std::vector<Member> list;
        auto r = members(session.source, settings, list, cancel);
        if (r.failed()) return r;
        if (std::count_if(list.begin(), list.end(), [](const Member &m) { return audio(m.name); }) < 2)
            return Result::fail("A session needs two or more audio files");
        std::unique_ptr<juce::ZipFile> zip;
        std::unique_ptr<juce::InputStream> tar;
        if (session.source.hasFileExtension("zip")) zip = std::make_unique<juce::ZipFile>(session.source);
        auto extract = [&](const Member &m) -> Result {
            if (cancel && cancel()) return Result::fail("Cancelled");
            auto dest = root.getChildFile(m.name);
            if (!dest.isAChildOf(root)) return Result::fail("Archive member outside cache");
            for (File f = dest; f != settings.cache && f != f.getParentDirectory(); f = f.getParentDirectory())
                if (f.isSymbolicLink()) return Result::fail("Link in extraction destination");
            if (dest.existsAsFile() && dest.getSize() == m.size) return Result::ok();
            if (pendingExtraction) {
                pendingExtraction->add(m.name);
                return Result::ok();
            }
            if (dest.getParentDirectory().createDirectory().failed())
                return Result::fail("Cannot create extraction directory");
            juce::TemporaryFile temp(dest);
            auto out = temp.getFile().createOutputStream();
            if (!out || out->failedToOpen()) return Result::fail("Cannot write extraction cache");
            std::unique_ptr<juce::InputStream> input;
            juce::ChildProcess proc;
            if (zip) {
                input.reset(zip->createStreamForEntry(m.index));
                if (!input) return Result::fail("Cannot read " + m.name);
            } else if (isTar(session.source)) {
                if (!tar) tar = openTar(session.source);
                if (!tar) return Result::fail("Cannot read TAR archive");
                input = std::make_unique<juce::SubregionStream>(tar.get(), m.offset, m.size, false);
            } else if (!proc.start({sevenZip(settings).getFullPathName(), "x", "-so", "-spd", "-p-", "--",
                                    session.source.getFullPathName(), m.name},
                                   juce::ChildProcess::wantStdOut))
                return Result::fail("Cannot extract " + m.name);
            juce::int64 written = 0;
            char buffer[65536];
            for (;;) {
                if (cancel && cancel()) {
                    if (!input) proc.kill();
                    return Result::fail("Cancelled");
                }
                auto count =
                    input ? input->read(buffer, sizeof(buffer)) : proc.readProcessOutput(buffer, sizeof(buffer));
                if (count <= 0) break;
                written += count;
                if (written > m.size || !out->write(buffer, (size_t)count)) {
                    if (!input) proc.kill();
                    return Result::fail("Invalid member size or cache write failed: " + m.name);
                }
            }
            out->flush();
            auto status = out->getStatus();
            out.reset();
            if (status.failed() || written != m.size ||
                (!input && (!proc.waitForProcessToFinish(5000) || proc.getExitCode() != 0)) ||
                !temp.overwriteTargetFileWithTemporary())
                return Result::fail("Incomplete extraction: " + m.name);
            return Result::ok();
        };
        int finished = 0;
        for (const auto &m : list) {
            if (extracted) extracted(finished, (int)list.size(), m.name);
            record(session, m.name);
            auto status = extract(m);
            if (cancel && cancel()) return Result::fail("Cancelled");
            if (status.failed()) session.unreadable[m.name] = status.getErrorMessage();
            ++finished;
            if (extracted) extracted(finished, (int)list.size(), m.name);
        }
    } else {
        session.trackRoot = session.source;
        for (const auto &file : session.source.findChildFiles(File::findFiles, false))
            if (!file.isSymbolicLink()) record(session, file.getFileName());
    }
    session.tracks.sortNatural();
    if (session.tracks.size() < 2) return Result::fail("A session needs two or more audio files");
    if (pendingExtraction) return Result::ok();
    rememberMeasurements(session, settings);
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    for (auto name : session.tracks) {
        if (cancel && cancel()) return Result::fail("Cancelled");
        if (session.unreadable.count(name)) continue;
        auto file = session.trackRoot.getChildFile(name);
        auto size = file.getSize(), mtime = file.getLastModificationTime().toMilliseconds();
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (!reader) {
            auto &error = session.unreadable[name];
            error = "Audio header is unreadable or file is missing";
            cacheAnalysisError(file, settings.cache, error, size, mtime);
        }
    }
    return Result::ok();
}
} // namespace qianzou
