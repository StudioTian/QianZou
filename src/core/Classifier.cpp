#include "Core.h"
#include <climits>
#include <locale>

namespace qianzou {
const std::vector<Type> &types() {
    static const std::vector<Type> list{
        {"Drum Stem", "Drums and percussion", "drumstem|drum stem|drums|drum kit|batterie|bateria"},
        {"Kick",
         "Drums and percussion",
         "kick|kik|bd|bass drum|cassa|bombo|bumbo|grosse caisse|bassdrum",
         {"In", "Out", "Sub", "Sample"}},
        {"Snare",
         "Drums and percussion",
         "snare|sn|sd|rullante|caja|caixa|caisse claire|kleine trommel|sidestick|cross stick|rim",
         {"Top", "Bottom", "Sample", "Rim"}},
        {"Hi-hat", "Drums and percussion", "hi hat|hihat|hh|charles|chimbal|charleston"},
        {"Tom", "Drums and percussion", "tom|toms|ft|timbale", {"Rack", "Floor", "Sample"}},
        {"Ride", "Drums and percussion", "ride"},
        {"Cymbals", "Drums and percussion", "cymbal|cymbals|crash|china|splash|piatti|platillos|becken"},
        {"Overheads", "Drums and percussion", "overheads|overhead|oh|ovh"},
        {"Room", "Drums and percussion", "room|raum|sala|ambience|ambiente"},
        {"Drum loop", "Drums and percussion", "drum loop|drumloop|loop|beatloop"},
        {"Claps", "Drums and percussion", "claps|clap|palmas"},
        {"Shaker", "Drums and percussion", "shaker|maracas"},
        {"Tambourine", "Drums and percussion", "tambourine|tambourin|pandeiro|pandereta"},
        {"Congas/bongos/cajón"_js, "Drums and percussion", "congas|conga|bongo|bongos|cajon|cajón"_js},
        {"Percussion (other)", "Drums and percussion", "percussion|perc|percussioni|percussao"},
        {"Electric bass", "Bass", "bass|bajo|baixo|basso|basse|ebass", {"DI", "Amp"}},
        {"Double bass", "Bass",
         "double bass|upright bass|contra bajo|contrabajo|kontrabass|contrebasse|contrabbasso"},
        {"Synth bass / 808", "Bass", "synth bass|bass synth|synthbass|808"},
        {"Lead vocal", "Vocals", "lead vocal|lead vox|ldvox|lv|vox|voc|vocals|vocal|voz|voce|gesang|chant"},
        {"Lead vocal double", "Vocals", "lead vocal double|vox double|vocal double"},
        {"Backing vocals", "Vocals", "backing vocals|backing|background|bvs|bv|bgv|bvox|harmony|harmonies|coros"},
        {"Choir (ensemble)", "Vocals", "choir|chorale|choral|chor|coro"},
        {"Acoustic guitar",
         "Guitars",
         "acoustic guitar|acoustic gtr|ac gtr|acgtr|agtr|acoustic|acustica|violao|violão"_js,
         {"DI", "Mic"}},
        {"Electric guitar",
         "Guitars",
         "electric guitar|elec gtr|egtr|gtr|guitar|guitarra|chitarra|gitarre|guitare",
         {"DI", "Amp"}},
        {"Banjo/mandolin/ukulele", "Guitars", "banjo|mandolin|mandoline|ukulele|uke"},
        {"Piano", "Keyboards and synths", "piano|pno|grand"},
        {"Electric piano", "Keyboards and synths", "electric piano|e piano|ep|rhodes|wurli|wurlitzer"},
        {"Organ", "Keyboards and synths", "organ|organo|orgel|orgue|hammond"},
        {"Keyboards (other)", "Keyboards and synths", "keys|keyboard|keyboards|teclas|tastiera"},
        {"Synth pad", "Keyboards and synths", "synth pad|pad|pads"},
        {"Lead synth", "Keyboards and synths", "lead synth|synth lead"},
        {"Synthesizer (other)", "Keyboards and synths", "synth|synthesizer|sintetizador"},
        {"Vibraphone/marimba/glockenspiel", "Keyboards and synths", "vibraphone|vibes|marimba|glockenspiel"},
        {"Strings (section)", "Strings", "strings|string section|cuerdas|archi|streicher"},
        {"Violin/viola", "Strings", "violin|violino|viola|violon|geige"},
        {"Cello", "Strings", "cello|violoncello|violoncelle"},
        {"Harp", "Strings", "harp|arpa|harfe|harpe"},
        {"Brass (section)", "Winds", "brass|horns|metales|ottoni"},
        {"Trumpet", "Winds", "trumpet|trompette|trompeta|tromba"},
        {"Trombone", "Winds", "trombone|posaune|trombon"},
        {"Saxophone", "Winds", "saxophone|sax|sassofono"},
        {"Flute/clarinet…"_js, "Winds", "flute|flûte|flauta|clarinet|clarinette|flauto"_js},
        {"Harmonica", "Winds", "harmonica|armonica|mundharmonika"},
        {"Effects", "Effects", "effects|fx|sfx|risers|riser"},
        {"Click track", "Others", "click|metronome|claqueta|klick"},
        {"Mix", "Others", "mix|ref|reference|master|instrumental|roughmix"},
        {"Unclassified", "Others", ""}};
    return list;
}

static String basename(String name) {
    name = name.replaceCharacter('\\', '/').fromLastOccurrenceOf("/", false, false);
    if (name.endsWithIgnoreCase(".wav") || name.endsWithIgnoreCase(".flac") || name.endsWithIgnoreCase(".aiff") ||
        name.endsWithIgnoreCase(".aif") || name.endsWithIgnoreCase(".wave"))
        return name.upToLastOccurrenceOf(".", false, false);
    return name;
}
StringArray tokens(String name) {
    // Use each system's built-in Unicode ctype, independent of setlocale() in the host.
#if JUCE_WINDOWS
    static const std::locale unicode("en-US.UTF-8");
#elif JUCE_MAC
    static const std::locale unicode("en_US.UTF-8");
#else
    static const std::locale unicode("C.UTF-8");
#endif
    const auto& chars = std::use_facet<std::ctype<wchar_t>>(unicode);
    const auto s = basename(name);
    StringArray out;
    String word;
    auto is = [&](juce::juce_wchar c, std::ctype_base::mask mask) {
        return c <= WCHAR_MAX && chars.is(mask, static_cast<wchar_t>(c));
    };
    juce::juce_wchar previous = 0;
    for (auto it = s.getCharPointer(); !it.isEmpty();) {
        auto c = it.getAndAdvance();
        if (c >= 0x0300 && c <= 0x036f) {
            if (word.isNotEmpty()) word += String::charToString(c);
            continue;
        }
        auto next = it;
        while (*next >= 0x0300 && *next <= 0x036f) ++next;
        // Supplementary characters have no single wchar_t on Windows. Keep ideographs in
        // learned aliases and allow pictographs to delimit instrument names on every OS.
        bool literal = c > 0xffff && !(c >= 0x1f000 && c <= 0x1faff);
        bool letterOrDigit = c > 0xffff ? literal : is(c, std::ctype_base::alnum);
        bool camelBoundary = is(c, std::ctype_base::upper) &&
            (is(previous, std::ctype_base::lower) ||
             (is(previous, std::ctype_base::upper) && is(*next, std::ctype_base::lower)));
        if ((!letterOrDigit || camelBoundary || is(c, std::ctype_base::digit) != is(previous, std::ctype_base::digit)) &&
            word.isNotEmpty()) {
            out.add(word);
            word.clear();
        }
        if (letterOrDigit) word += String::charToString(literal ? c : chars.tolower(static_cast<wchar_t>(c)));
        previous = c;
    }
    if (word.isNotEmpty()) out.add(word);
    return out;
}

// Fold Latin accents only for matching; clean names and file paths retain their spelling.
static String aliasKey(const String& word) {
    if (word.getNumBytesAsUTF8() == static_cast<size_t>(word.length())) return word;
    static const auto accented = "àáâãäåāăąçćčďèéêëēĕėęěìíîïīĭįłñńňòóôõöøōŏőřśšşťùúûüūŭůűųýÿźżž"_js;
    static const String plain = "aaaaaaaaacccdeeeeeeeeeiiiiiiilnnnooooooooorssstuuuuuuuuuyyzzz";
    auto folded = word.replaceCharacters(accented, plain).replace("ß"_js,"ss").replace("œ"_js,"oe").replace("æ"_js,"ae");
    String result;
    bool latinBase = false;
    for (auto c : folded) {
        if (c >= 0x0300 && c <= 0x036f && latinBase) continue;
        result += String::charToString(c);
        latinBase = c >= 'a' && c <= 'z';
    }
    return result;
}
String normaliseAlias(const String& alias) {
    return aliasKey(tokens(alias).joinIntoString(" "));
}
static bool oneEdit(String a, String b) {
    if (std::abs(a.length() - b.length()) > 1) return false;
    if (a.length() > b.length()) std::swap(a, b);
    int i = 0, j = 0, errors = 0;
    while (i < a.length() && j < b.length()) {
        if (a[i] == b[j]) {
            ++i;
            ++j;
            continue;
        }
        if (++errors > 1) return false;
        if (a.length() == b.length()) ++i;
        ++j;
    }
    return errors + b.length() - j <= 1;
}
int findType(const String &name) {
    for (int i = 0; i < (int)types().size(); ++i)
        if (types()[i].name.equalsIgnoreCase(name)) return i;
    if (name.getNumBytesAsUTF8() != (size_t)name.length())
        for (int i = 0; i < (int)types().size(); ++i)
            if (legacyLabel(types()[i].name).equalsIgnoreCase(name)) return i;
    return -1;
}
static int indexOf(const String &name) {
    int i = findType(name);
    return i >= 0 ? i : (int)types().size() - 1;
}
static bool has(const StringArray &t, const String &choices) {
    for (auto s : StringArray::fromTokens(choices, "|", ""))
        if (t.contains(s)) return true;
    return false;
}
Classification classify(const String &name, const Aliases &aliases) {
    auto t = tokens(name);
    for (auto& word : t) word = aliasKey(word);
    String words = " " + t.joinIntoString(" ") + " ", matched;
    int best = 0, type = indexOf("Unclassified");
    double certainty = 0;
    auto choose = [&](int id, String word, int score, double confidence) {
        if (score > best) {
            best = score;
            type = id;
            matched = word;
            certainty = confidence;
        }
    };
    for (const auto &[alias, target] : aliases) {
        auto key = normaliseAlias(alias);
        if (key.isNotEmpty() && words.contains(" " + key + " "))
            choose(indexOf(target), key, 1000 + key.length(), 1);
    }
    for (int i = 0; i < (int)types().size(); ++i) {
        for (auto word : StringArray::fromTokens(types()[i].words, "|", "")) {
            word = aliasKey(word);
            if (words.contains(" " + word + " ")) {
                int priority = 100 + 10 * word.containsChar(' ') +
                               (word == "808" || word == "drums" || word == "synth" ? -8 : 0);
                choose(i, word, priority + juce::jmin(7, word.length()), 0.96);
            } else if (word.length() >= 5 && !word.containsChar(' ')) {
                for (auto tok : t)
                    if (tok.length() >= 5 && oneEdit(tok, word)) choose(i, tok, 20, 0.65);
            }
        }
    }
    bool learned = best >= 1000;
    auto mic = [&](String pattern, String target) {
        if (words.contains(" " + pattern + " ")) choose(indexOf(target), pattern, 40, 0.58);
    };
    mic("d 112", "Kick");
    mic("beta 91", "Kick");
    mic("sm 91", "Kick");
    mic("r 121", "Electric guitar");
    mic("m 81", "Snare");
    if (!learned && type == indexOf("Lead vocal") && has(t, "dt|dbl|dup|double"))
        type = indexOf("Lead vocal double");
    String ver;
    auto kind = types()[type].name;
    if (kind == "Kick" || kind == "Snare" || kind == "Tom") {
        if (kind == "Kick" && has(t, "808|sub"))
            ver = "Sub";
        else if (has(t, "909|707|606|linn|sample|samp|trigger"))
            ver = "Sample";
        else if (kind == "Kick") {
            if (has(t, "in|inside|batter") || words.contains(" sm 91 ") || words.contains(" beta 91 "))
                ver = "In";
            else if (has(t, "out|outside|reso"))
                ver = "Out";
        } else if (kind == "Snare") {
            if (has(t, "top|up|above"))
                ver = "Top";
            else if (has(t, "down|btm|bottom|under"))
                ver = "Bottom";
            else if (has(t, "rim|sidestick") || words.contains(" cross stick "))
                ver = "Rim";
        } else if (has(t, "ft|low|floor"))
            ver = "Floor";
        else if (has(t, "hi|high|mid|rack"))
            ver = "Rack";
    } else if (types()[type].versions.contains("DI")) {
        if (t.contains("di"))
            ver = "DI";
        else if (has(t, "amp|cab|mic") || words.contains(" r 121 "))
            ver = kind == "Acoustic guitar" ? "Mic" : "Amp";
    }
    return {type, ver,
            best ? (learned ? "learned word: '" : "from name: '") + matched + "' → "_js + kind
                 : "No instrument word in the file name",
            certainty};
}
String Classification::label() const {
    return types()[type].name + (version.isEmpty() ? String() : " · "_js + version);
}

static String title(String w) {
    if (w == "di" || w == "dt" || w == "fx") return w.toUpperCase();
    if (w == "l") return "Left";
    if (w == "r") return "Right";
    return w.substring(0, 1).toUpperCase() + w.substring(1);
}
static StringArray cleanWords(const String &name) {
    auto t = tokens(name);
    StringArray result;
    for (int i = 0; i < t.size(); ++i) {
        if (!i && t[i].containsOnly("0123456789")) continue;
        if (i + 1 < t.size() && has({t[i]}, "sm|beta|d|r|m|md|u|km|c|fet") && t[i + 1].containsOnly("0123456789")) {
            ++i;
            continue;
        }
        if (has({t[i]}, "mono|stereo|cons")) continue;
        result.add(t[i]);
    }
    return result;
}
String cleanName(const String &name) {
    StringArray result;
    for (auto w : cleanWords(name))
        result.add(title(w));
    return result.isEmpty() ? basename(name) : result.joinIntoString(" ");
}
String autoName(const String &name, const Classification &c) {
    auto &type = types()[c.type];
    if (type.name == "Unclassified") return cleanName(name).replace(" ", "_");
    String base =
        type.name.upToFirstOccurrenceOf(" (", false, false).upToFirstOccurrenceOf("/", false, false).trim();
    StringArray parts;
    for (auto part : tokens(base))
        parts.add(title(part));
    String stem = parts.joinIntoString("");
    if (type.name == "Electric guitar") stem = "ElecGtr";
    if (type.name == "Acoustic guitar") stem = "AcGtr";
    if (type.name == "Lead vocal") stem = "LeadVox";
    StringArray result{stem};
    if (c.version.isNotEmpty()) result.add(c.version);
    auto t = cleanWords(name);
    auto rules = type.words.replace("|", " ");
    for (auto w : t) {
        if ((" " + rules + " ").contains(" " + w + " ") || w == c.version.toLowerCase() ||
            has({w}, "in|out|bottom|under|up|down|btm|batter|inside|reso|outside|hi|high|rack|floor|samp|sample|"
                     "trigger|cab|amp|audio|elec|take|mono|stereo"))
            continue;
        result.addIfNotAlreadyThere(title(w));
    }
    return result.joinIntoString("_");
}
} // namespace qianzou
