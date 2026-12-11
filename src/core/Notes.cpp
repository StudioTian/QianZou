#include "Music.h"
#include <cctype>
#include <regex>
#include <set>

namespace qianzou {
namespace {
constexpr int limit = 8 * 1024 * 1024;
String hexText(std::string_view s) {
    juce::MemoryBlock bytes;
    int hi = -1;
    for (unsigned char c : s)
        if (std::isxdigit(c)) {
            int n = c <= '9' ? c - '0' : std::tolower(c) - 'a' + 10;
            if (hi < 0)
                hi = n;
            else {
                unsigned char v = (unsigned char)(hi * 16 + n);
                bytes.append(&v, 1);
                hi = -1;
            }
        }
    if (hi >= 0) {
        unsigned char v = (unsigned char)(hi * 16);
        bytes.append(&v, 1);
    }
    return String::createStringFromData(bytes.getData(), (int)bytes.getSize());
}
String rtf(const String &text) {
    auto input = text.toUTF32();
    const int length = (int)input.length();
    auto range = [&](int from, int to) { return String(input + from, input + to); };
    struct State {
        bool skip = false;
        int fallback = 1;
    };
    std::vector<State> stack(1);
    String out;
    int ignore = 0;
    for (int i = 0; i < length; ++i) {
        auto c = input[i];
        if (c == '{') {
            stack.push_back(stack.back());
            continue;
        }
        if (c == '}') {
            if (stack.size() > 1)
                stack.pop_back();
            continue;
        }
        auto &s = stack.back();
        if (c != '\\') {
            if (c != '\n' && c != '\r') {
                if (ignore)
                    --ignore;
                else if (!s.skip)
                    out += String::charToString(c);
            }
            continue;
        }
        if (++i >= length)
            break;
        c = input[i];
        if (c == '*') {
            s.skip = true;
            continue;
        }
        if (c == '\'') {
            if (i + 2 < length) {
                int v = range(i + 1, i + 3).getHexValue32();
                if (ignore)
                    --ignore;
                else if (!s.skip)
                    out += String::charToString(v);
                i += 2;
            }
            continue;
        }
        if (!juce::CharacterFunctions::isLetter(c)) {
            if (ignore)
                --ignore;
            else if (!s.skip)
                out += String::charToString(c == '~' ? ' ' : c);
            continue;
        }
        int start = i;
        while (i < length && juce::CharacterFunctions::isLetter(input[i]))
            ++i;
        String word = range(start, i);
        start = i;
        if (input[i] == '-')
            ++i;
        while (i < length && juce::CharacterFunctions::isDigit(input[i]))
            ++i;
        int value = range(start, i).getIntValue();
        if (input[i] != ' ')
            --i;
        if (StringArray{"fonttbl", "colortbl", "stylesheet", "pict", "object", "info", "header", "footer",
                        "fldinst"}
                .contains(word))
            s.skip = true;
        if (s.skip)
            continue;
        if (word == "uc")
            s.fallback = std::clamp(value, 0, 16);
        if (word == "u") {
            out += String::charToString((unsigned short)value);
            ignore = s.fallback;
        } else if (word == "line" || word == "par")
            out += "\n";
        else if (word == "tab")
            out += "\t";
    }
    return out.trim();
}
String xmlWords(const juce::XmlElement &e) {
    if (e.getTagName().fromLastOccurrenceOf(":", false, false) == "t")
        return e.getAllSubText();
    String out;
    for (auto *c : e.getChildIterator())
        if (!c->isTextElement())
            out += xmlWords(*c);
    if (e.hasTagName("w:p"))
        out += "\n";
    return out;
}
String pdfContent(std::string_view s) {
    String out;
    std::vector<String> operands;
    bool text = false;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = s[i++];
        if (isspace(c))
            continue;
        if (c == '%') {
            while (i < s.size() && s[i] != '\n' && s[i] != '\r')
                ++i;
            continue;
        }
        if (c == '(') {
            std::string str;
            int depth = 1;
            while (i < s.size() && depth) {
                char v = s[i++];
                if (v == '\\' && i < s.size()) {
                    v = s[i++];
                    if (v >= '0' && v <= '7') {
                        int n = v - '0';
                        for (int j = 0; j < 2 && i < s.size() && s[i] >= '0' && s[i] <= '7'; ++j)
                            n = n * 8 + s[i++] - '0';
                        v = (char)n;
                    } else if (v == '\n')
                        continue;
                    else if (v == '\r') {
                        if (i < s.size() && s[i] == '\n')
                            ++i;
                        continue;
                    } else if (v == 'n' || v == 'r')
                        v = '\n';
                    else if (v == 't')
                        v = '\t';
                } else if (v == '(')
                    ++depth;
                else if (v == ')' && --depth == 0)
                    break;
                str += v;
            }
            if (text)
                operands.push_back(String::createStringFromData(str.data(), (int)str.size()));
            continue;
        }
        if (c == '<' && i < s.size() && s[i] != '<') {
            auto end = s.find('>', i);
            if (end == s.npos)
                break;
            if (text)
                operands.push_back(hexText(s.substr(i, end - i)));
            i = end + 1;
            continue;
        }
        if (!std::isalpha(c) && c != '\'' && c != '"')
            continue;
        size_t start = i - 1;
        while (i < s.size() && std::isalpha((unsigned char)s[i]))
            ++i;
        auto op = s.substr(start, i - start);
        if (op == "BT")
            text = true;
        if (text && (op == "Tj" || op == "TJ" || op == "'" || op == "\"")) {
            for (auto &v : operands)
                out += v;
            out += " ";
        }
        if (op == "ET") {
            text = false;
            out += "\n";
        }
        operands.clear();
    }
    return out.trim();
}
String pdf(const juce::MemoryBlock &b) {
    std::string_view src((const char *)b.getData(), b.getSize());
    size_t pos = 0;
    String result;
    while ((pos = src.find("stream", pos)) != src.npos) {
        auto dict = src.rfind("<<", pos);
        auto start = pos + 6;
        if (start >= src.size())
            break;
        if (src[start] == '\r')
            ++start;
        if (start < src.size() && src[start] == '\n')
            ++start;
        auto end = src.find("endstream", start);
        if (end == src.npos)
            break;
        auto data = src.substr(start, end - start);
        auto header = dict == src.npos ? std::string_view{} : src.substr(dict, pos - dict);
        pos = end + 9;
        String text;
        if (header.find("FlateDecode") != header.npos) {
            juce::MemoryInputStream in(data.data(), data.size(), false);
            juce::GZIPDecompressorInputStream inflate(in);
            juce::MemoryOutputStream raw;
            raw.writeFromInputStream(inflate, limit);
            if (raw.getDataSize() < (size_t)limit)
                text = pdfContent({(const char *)raw.getData(), raw.getDataSize()});
        } else if (header.find("/Filter") == header.npos)
            text = pdfContent(data);
        if (text.isNotEmpty())
            result += text + "\n";
        if (result.length() > limit)
            break;
    }
    return result.trim();
}
String match(const std::wsmatch &m, int i) { return String(m[i].str().c_str()); }
} // namespace
String documentText(const File &f) {
    if (!f.existsAsFile() || f.getSize() > limit)
        return "[Document unavailable or too large]";
    auto ext = f.getFileExtension().toLowerCase();
    if (ext == ".docx") {
        juce::ZipFile z(f);
        auto i = z.getIndexOfFileName("word/document.xml");
        if (i >= 0 && z.getEntry(i)->uncompressedSize <= limit) {
            std::unique_ptr<juce::InputStream> in(z.createStreamForEntry(i));
            if (in) {
                juce::MemoryOutputStream raw;
                raw.writeFromInputStream(*in, limit);
                if (auto xml = juce::XmlDocument::parse(raw.toUTF8()))
                    return xmlWords(*xml).trim();
            }
        }
        return "[Unreadable Word document]";
    }
    if (ext == ".pdf") {
        juce::MemoryBlock raw;
        f.loadFileAsData(raw);
        auto t = pdf(raw);
        return t.isEmpty() ? String("[No text (scanned PDF)]") : t;
    }
    return ext == ".rtf" ? rtf(f.loadFileAsString()) : f.loadFileAsString().trim();
}
static StringArray documentNames(const Session &s) {
    auto names = s.notes;
    if (!s.archive && s.trackRoot.isDirectory()) {
        names.clear();
        for (auto &f : s.trackRoot.findChildFiles(File::findFiles, false))
            if (!f.isSymbolicLink() && f.hasFileExtension("txt;md;rtf;docx;pdf"))
                names.add(f.getFileName());
    }
    names.sortNatural();
    return names;
}
String documentSignature(const Session &s) {
    String signature;
    for (auto &name : documentNames(s))
        signature += name + "|" + juce::SHA256(s.trackRoot.getChildFile(name)).toHexString() + "\n";
    return juce::SHA256(signature.toRawUTF8(),signature.getNumBytesAsUTF8()).toHexString();
}
var readDocuments(const Session &s) {
    juce::Array<var> all;
    auto names = documentNames(s);
    for (auto n : names) {
        auto d = object();
        put(d, "name", n);
        put(d, "text", documentText(s.trackRoot.getChildFile(n)));
        all.add(d);
    }
    return all;
}
var parseNotes(String input) {
    auto result = object();
    // Keep the backing string alive across all regex matches.
    std::wstring s = input.toLowerCase()
                         .replace("’"_js, "'")
                         .replace("♯"_js, "#")
                         .replace("♭"_js, "b")
                         .replace("："_js, ":")
                         .toWideCharPointer();
    std::wsmatch m;
    static const std::wregex tempo(
        LR"((?:tempo|bpm|速度|节拍速度|速度為|速度为)\s*[:=]?\s*(\d{2,3}(?:\.\d+)?)|(\d{2,3}(?:\.\d+)?)\s*bpm)");
    if (std::regex_search(s, m, tempo)) {
        double bpm = match(m, m[1].matched ? 1 : 2).getDoubleValue();
        if (bpm >= 30 && bpm <= 320)
            put(result, "bpm", bpm);
    }
    static const std::wregex metre(LR"(([2346])\s*/\s*([48]))");
    if (std::regex_search(s, m, metre)) {
        put(result, "numerator", match(m, 1).getIntValue());
        put(result, "denominator", match(m, 2).getIntValue());
    }
    static const std::wregex key(
        LR"((?:\b(in|en|key|tonalidad|tono)\s*[:=]?\s*|调性\s*[:：]?\s*|調性\s*[:：]?\s*|)([a-g](?:#|b)?|do|re|mi|fa|sol|la|si)\s*(major|minor|mayor|menor|大调|小调|大調|小調))");
    if (std::regex_search(s, m, key)) {
        String root = match(m, 2);
        StringArray sol{"do", "re", "mi", "fa", "sol", "la", "si"}, letters{"C", "D", "E", "F", "G", "A", "B"};
        int i = sol.indexOf(root);
        root = i >= 0 ? letters[i] : root.substring(0, 1).toUpperCase() + root.substring(1);
        auto mode = match(m, 3);
        put(result, "key",
            root + (mode == "minor" || mode == "menor" || mode.startsWith("小"_js) ? " minor" : " major"));
    }
    static const std::wregex good(
        LR"((?:(?:good|use|best|buena|usar|usar la|mejor|用|保留)\s*(?:take|toma|第)?\s*[:#]?\s*(\d+)|(?:take|toma)\s*(\d+)\s*(?:is good|buena|is best)))");
    static const std::wregex omit(
        LR"((?:don't use|do not use|discard|no usar|no uses|descarta|不要用|不用|排除)\s*(?:la\s*)?(?:take|toma|第)?\s*[:#]?\s*(\d+))");
    if (std::regex_search(s, m, omit))
        put(result, "excludeTake", match(m, 1));
    auto positive = std::regex_replace(s, omit, L" ");
    if (std::regex_search(positive, m, good))
        put(result, "goodTake", match(m, m[1].matched ? 1 : 2));
    static const std::wregex excludedFile(
        LR"rx((?:don't use|do not use|discard|no usar|no uses|descarta|不要用|不用|排除)\s*["“「]([^"”」\r\n]+)["”」])rx");
    juce::Array<var> excluded;
    for (std::wsregex_iterator i(s.begin(), s.end(), excludedFile), end; i != end; ++i)
        excluded.add(match(*i, 1).trim());
    put(result, "excludeTracks", excluded);
    static const std::wregex marker(
        LR"((?:the\s+|el\s+|la\s+)?(solo|verse|chorus|bridge|intro|outro|estribillo|estrofa|puente|独奏|獨奏|副歌|主歌|间奏|間奏)\s*(?:(?:starts|begins|empieza|comienza|entra|at|en|a|las|el|在|开始|開始)\s*)*[:=]?\s*(\d{1,3}):([0-5]\d))");
    juce::Array<var> markers, changes;
    for (std::wsregex_iterator i(s.begin(), s.end(), marker), end; i != end; ++i) {
        auto v = object();
        put(v, "name", match(*i, 1));
        put(v, "at", 60. * match(*i, 2).getIntValue() + match(*i, 3).getIntValue());
        markers.add(v);
    }
    static const std::wregex change(
        LR"((?:changes?\s+to|cambia\s+a|pasa\s+a|变为|變為|改为|改為)\s*(\d{2,3}(?:\.\d+)?)\s*(?:bpm\s*)?(?:at|en|a|在)?\s*(?:el\s+)?(?:bar|compás|compas|第)\s*(\d+))");
    static const std::wregex barFirst(
        LR"((?:bar|compás|compas|第)\s*(\d+)\s*(?:小节|小節)?\s*[:：]?\s*(?:changes?\s+to|cambia\s+a|变为|變為|改为|改為)\s*(\d{2,3}(?:\.\d+)?))");
    auto collect = [&](const std::wregex &rx, int b, int n) {
        for (std::wsregex_iterator i(s.begin(), s.end(), rx), end; i != end; ++i) {
            auto v = object();
            int bar = match(*i, b).getIntValue();
            double bpm = match(*i, n).getDoubleValue();
            if (bar < 1 || bpm < 30 || bpm > 320)
                continue;
            put(v, "bar", bar);
            put(v, "bpm", bpm);
            changes.add(v);
        }
    };
    static const std::wregex timeChange(
        LR"((?:changes?\s+to|cambia\s+a|pasa\s+a|变为|變為|改为|改為)\s*(\d{2,3}(?:\.\d+)?)\s*(?:bpm\s*)?(?:at|en|a|在)\s*(\d{1,3}):([0-5]\d))");
    for (std::wsregex_iterator it(s.begin(), s.end(), timeChange), end; it != end; ++it) {
        double bpm = match(*it, 1).getDoubleValue();
        if (bpm < 30 || bpm > 320)
            continue;
        auto c = object();
        put(c, "at", 60. * match(*it, 2).getIntValue() + match(*it, 3).getIntValue());
        put(c, "bpm", bpm);
        changes.add(c);
    }
    collect(change, 2, 1);
    collect(barFirst, 1, 2);
    put(result, "markers", markers);
    put(result, "changes", changes);
    return result;
}
} // namespace qianzou
