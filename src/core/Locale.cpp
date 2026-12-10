#include "Locale.h"
#include <BinaryData.h>
#include <regex>
#include <set>
namespace qianzou {
namespace {
String language = "en";
const juce::LocalisedStrings &catalogue(const String &id) {
    static const juce::LocalisedStrings es(String::fromUTF8(BinaryData::es_txt, BinaryData::es_txtSize), false);
    static const juce::LocalisedStrings zh(String::fromUTF8(BinaryData::zhHant_txt, BinaryData::zhHant_txtSize),
                                           false);
    return id == "es" ? es : zh;
}
bool letter(juce::juce_wchar c) { return juce::CharacterFunctions::isLetterOrDigit(c) || c == '_'; }
} // namespace
String resolveLanguage(String id, String system) {
    auto code = (id == "auto" ? system : id).toLowerCase().replaceCharacter('_', '-');
    return code == "es" || code.startsWith("es-")   ? "es"
           : code == "zh" || code.startsWith("zh-") ? "zh-Hant"
                                                    : "en";
}
void setLanguage(String id) {
    language = resolveLanguage(id, juce::SystemStats::getDisplayLanguage());
    if (language == "en") {
        juce::LocalisedStrings::setCurrentMappings(nullptr);
        return;
    }
    juce::LocalisedStrings::setCurrentMappings(new juce::LocalisedStrings(catalogue(language)));
}
String activeLanguage() { return language; }
const String& traditionalChineseCharacters() {
    static const String characters = [] {
        std::set<juce::juce_wchar> unique;
        for (const auto& label : catalogue("zh-Hant").getMappings().getAllValues())
            for (auto c : label)
                if ((c >= 0x3001 && c <= 0x303f) || (c >= 0x3400 && c <= 0x9fff) ||
                    (c >= 0xf900 && c <= 0xfaff) || (c >= 0xff01 && c <= 0xff60) ||
                    (c >= 0x20000 && c <= 0x323af))
                    unique.insert(c);
        String result;
        for (auto c : unique) result += String::charToString(c);
        return result;
    }();
    return characters;
}
String translatedLabel(const String &locale, const String &key) {
    return locale == "en" ? key : catalogue(locale).translate(key);
}
bool hasTranslation(const String &locale, const String &key) {
    return catalogue(locale).getMappings().getAllKeys().contains(key);
}
String displayMessage(const String &pattern, const StringArray &arguments) {
    auto translated = juce::translate(pattern);
    String result;
    for (auto p = translated.getCharPointer(); !p.isEmpty();) {
        auto c = p.getAndAdvance();
        if (c == '{' && *p >= '0' && *p <= '9' && p[1] == '}' && int(*p - '0') < arguments.size()) {
            result += arguments[int(*p - '0')];
            p += 2;
        } else {
            result += String::charToString(c);
        }
    }
    return result;
}
String displayText(const String &text) {
    if (language == "en" || text.isEmpty()) return text;
    const auto &db = catalogue(language);
    if (auto exact = db.translate(text, {}); exact.isNotEmpty()) return exact;
    if (text.startsWith("✓ "_js))
        return "✓ "_js + db.translate(text.substring(2));

    // These are structured labels and English reasons also found in saved analyses.
    // Only a complete, recognised format may consume their parameters.
    if (auto split = text.indexOf(" · "_js); split > 0) {
        auto type = text.substring(0, split), version = text.substring(split + 3);
        int id = findType(type);
        if (id >= 0 && types()[id].versions.contains(version))
            return db.translate(type) + " · "_js + db.translate(version);
    }
    if (text.startsWith("from name: '") || text.startsWith("learned word: '")) {
        auto start = text.indexOfChar('\'') + 1, end = text.indexOfChar(start, '\'');
        if (end >= start) {
            auto stem = text.substring(0, start) + "{0}'";
            auto word = text.substring(start, end);
            if (end + 1 == text.length()) return displayMessage(stem, {word});
            auto suffix = text.substring(end + 1);
            if (suffix.startsWith(" → "_js) && findType(suffix.substring(3)) >= 0)
                return displayMessage(stem + " → {1}"_js, {word, db.translate(suffix.substring(3))});
        }
    }
    if (text.startsWith("Correlation ") || text.startsWith("Track ")) {
        static const std::regex correlation(R"(Correlation (-?[0-9]+\.[0-9]+) to (-?[0-9]+\.[0-9]+), summed band (-?[0-9]+\.[0-9]+) dB over ([0-9]+) attack windows\.)");
        static const std::regex trackRate(R"(Track ([0-9]+(?:\.[0-9]+)?) kHz)");
        const bool isTrack = text.startsWith("Track ");
        auto raw = text.toStdString();
        std::smatch fields;
        if (std::regex_match(raw, fields, isTrack ? trackRate : correlation)) {
            StringArray values;
            for (size_t i = 1; i < fields.size(); ++i) values.add(displayText(String(fields[i].str())));
            return displayMessage(isTrack ? "Track {0} kHz" : "Correlation {0} to {1}, summed band {2} dB over {3} attack windows.", values);
        }
    }
    if (language == "es" && (juce::CharacterFunctions::isDigit(text[0]) || text[0] == '-' || text[0] == '+')) {
        static const std::regex reading(R"([+-]?[0-9]+\.[0-9]+( ?(%|Hz|kHz|BPM|bit|dB|dBTP|dBFS|LUFS|LU|RMS|ms|s))?)");
        if (std::regex_match(text.toStdString(), reading)) return text.replaceCharacter('.', ',');
    }
    return text;
}
String displayHtml(const String &html, const StringArray &protectedText) {
    if (language == "en")
        return html;
    String result;
    auto cursor = html.getCharPointer();
    while (!cursor.isEmpty()) {
        const auto begin = cursor;
        bool tag = *cursor == '<';
        if (tag) {
            while (!cursor.isEmpty() && cursor.getAndAdvance() != '>') {
            }
        } else {
            while (!cursor.isEmpty() && *cursor != '<')
                ++cursor;
        }
        String part(begin, cursor);
        if (!tag) {
            // Preserve rendered names even if the client named a track "Level" or "Bass".
            bool containsName = false;
            for (auto &name : protectedText)
                if (name.isNotEmpty())
                    for (int pos = part.indexOf(name); pos >= 0; pos = part.indexOf(pos + name.length(), name))
                        if ((pos == 0 || !letter(part[pos - 1])) &&
                            (pos + name.length() == part.length() || !letter(part[pos + name.length()])))
                            containsName = true;
            result += containsName ? part : displayText(part);
        } else
            result += part;
    }
    return result;
}
String modelNotice() {
    return "YAMNet © The TensorFlow Authors. Google YAMNet weights and AudioSet class map. Apache License, Version 2.0.\n\n"_js +
           String::fromUTF8(BinaryData::Apache2_txt, BinaryData::Apache2_txtSize);
}
} // namespace qianzou
