#include "XiaoGuoQiChuanJie.h"
#include "DengHuaQi.h"
#include "TiaoPingQi.h"
#include "Music.h"
#include <set>
#include <regex>

namespace qianzou {
namespace {
var props(std::initializer_list<std::pair<juce::Identifier, var>> values) {
    auto v = object();
    for (auto &[key, item] : values)
        put(v, key, item);
    return v;
}
bool checked(const Track &t, const String &name) {
    for (auto &w : t.warnings)
        if (w.name == name)
            return w.checked;
    return false;
}
String basename(const String &name) {
    return name.replaceCharacter('\\', '/')
        .fromLastOccurrenceOf("/", false, false)
        .upToLastOccurrenceOf(".", false, false);
}
String stripNumber(const String &stem) {
    int i = 0;
    while (juce::CharacterFunctions::isDigit(stem[i]))
        ++i;
    return i && i < stem.length() ? stem.substring(i).trimCharactersAtStart("_-. ") : stem;
}
} // namespace
String microphoneGroup(const Track &t) {
    const auto &type = types()[t.classification.type];
    if (type.name == "Kick" || type.name == "Snare" || type.name == "Tom" || type.name == "Electric bass" ||
        type.name == "Electric guitar" || type.name == "Acoustic guitar" || type.name == "Room" ||
        type.name == "Overheads") {
        auto path = t.name.replaceCharacter('\\', '/');
        String group = path.substring(0, path.lastIndexOfChar('/') + 1) + type.name;
        auto words = tokens(stripNumber(basename(t.name)));
        auto aliases = StringArray::fromTokens(type.words.replace("|", " "), " ", "");
        StringArray positions{"in",      "out",    "sub",   "sample", "top",  "bottom", "up",
                              "down",    "batter", "reso",  "di",     "amp",  "mic",    "l",
                              "r",       "left",   "right", "audio",  "mono", "stereo", "inside",
                              "outside", "under",  "btm",   "cab",    "sm",   "md",     "beta"};
        for (int i = 0; i < words.size(); ++i) {
            if (StringArray{"sm", "m", "r", "d", "md", "u", "beta", "km", "re", "fet", "c", "e", "mic"}.contains(words[i]) &&
                i + 1 < words.size() && words[i + 1].containsOnly("0123456789")) {
                ++i;
                continue;
            }
            if (!aliases.contains(words[i]) && !positions.contains(words[i]))
                group += "_" + words[i];
        }
        return group;
    }
    return t.partner.isEmpty() ? t.name : std::min(t.name, t.partner);
}
namespace {
bool residualDrumBleed(const Track &target, const Track &key, double spill) {
    const auto &levels = target.data["vocalLevels"], &other = key.data["vocalLevels"];
    double hit = target.data["hitLevel"], spillDb = 20. * std::log10(spill);
    int hold = int(std::ceil(std::clamp(2. * double(target.data["hitDecayMs"]), 80., 500.) / 20.));
    auto offset = std::llround((double(target.plan["timelineStart"]) - double(key.plan["timelineStart"])) / .02);
    std::vector<double> residual;
    int ringing = 0;
    for (int i = 0; i < levels.size(); ++i) {
        double level = levels[i];
        auto j = int64_t(i) + offset;
        double pickup = j >= 0 && j < other.size() ? double(other[int(j)]) + spillDb : silenceDb;
        if (level > hit - 6. && level > pickup + 5.) ringing = i + hold;
        if (i >= ringing && level > pickup + 5. && level > -63.) residual.push_back(level);
    }
    if (residual.size() < 3) return false;
    auto median = residual.begin() + residual.size() / 2;
    std::nth_element(residual.begin(), median, residual.end());
    return hit - *median >= 12.;
}
double lowest(const var &d, bool drum) {
    const auto &s = d.hasProperty("activeLowSpectrum") ? d["activeLowSpectrum"] : d["lowSpectrum"];
    double step = d["lowBinHz"], top = silenceDb;
    if (step <= 0 || s.size() < 4)
        return 40;
    for (int k = 1; k < s.size() && k * step < 850; ++k)
        if (k * step >= 22)
            top = std::max(top, (double)s[k]);
    for (int k = 1; k + 1 < s.size() && k * step < 850; ++k) {
        int hum = d["humHz"];
        double hz = k * step;
        if (hum && hz > hum * .8 && std::abs(hz - std::round(hz / hum) * hum) < 2.5)
            continue;
        if (k * step >= 22 && (double)s[k] >= top - (drum ? 12 : 22) && (double)s[k] > (double)s[k - 1] &&
            (double)s[k] >= (double)s[k + 1])
            return k * step;
    }
    return 40;
}
void propose(Track &t, const String &key, var defaults, String reason, const var &type, const var &entry) {
    overlayProperties(defaults, type[juce::Identifier(key)]);
    auto applied = defaults.clone();
    overlayProperties(applied, entry[juce::Identifier(key)]);
    put(t.plan, key,
        props({{"proposed", defaults},
               {"user", entry[juce::Identifier(key)]},
               {"value", applied},
               {"reason", reason}}));
}
String noRecordingTags(const String &name) {
    auto s = stripNumber(basename(name)).toStdString();
    static const std::regex dates(R"((^|[ _.-])(?:19|20)[0-9]{2}[-_.]?[01][0-9][-_.]?[0-3][0-9](?=$|[ _.-]))");
    static const std::regex takes(
        R"((?:[ _.-]*(?:take|playlist|region)[ _.-]*\d+(?:[._-]\d+)*|\.\d+(?:[_-]\d+)*)$)", std::regex::icase);
    static const std::regex preamp(
        R"((^|[ _.-])(?:preamp(?:[ _.-]+[a-zA-Z]+)?[ _.-]*[0-9]*|Neve[ _.-]*[0-9]+|API[ _.-]*[0-9]+)(?=$|[ _.-]))",
        std::regex::icase);
    auto plain = std::regex_replace(std::regex_replace(s, dates, " "), takes, "");
    return String::fromUTF8(std::regex_replace(plain, preamp, " ").c_str());
}
String autoStem(const Track &t, const std::set<String> &shared) {
    auto stem = noRecordingTags(t.name);
    auto words = tokens(stem);
    const auto &type = types()[t.classification.type];
    String base = type.name;
    if (base == "Electric bass")
        base = "Bass";
    else if (base == "Synth bass / 808")
        base = "SynthBass";
    else if (base == "Electric guitar")
        base = "ElecGtr";
    else if (base == "Acoustic guitar")
        base = "AcGtr";
    else if (base == "Lead vocal")
        base = "LeadVox";
    else if (base == "Backing vocals")
        base = "BV";
    else if (base == "Unclassified")
        base = "";
    else
        base = base.upToFirstOccurrenceOf(" (", false, false)
                   .upToFirstOccurrenceOf("/", false, false)
                   .removeCharacters(" ");
    if (base == "Room" && words.contains("drums"))
        base = "Drums_Room";
    if (base == "Hi-hat")
        base = "HiHat";
    String specific;
    for (auto w : words)
        if (StringArray{"accordion", "hammond", "banjo", "mandolin", "ukulele", "conga", "bongo", "cajon",
                        "marimba", "clarinet"}
                .contains(w)) {
            specific = w;
            base = w.substring(0, 1).toUpperCase() + w.substring(1);
            break;
        }
    StringArray parts, mics, sides;
    if (base.isNotEmpty())
        parts.add(base);
    if (t.classification.version.isNotEmpty())
        parts.add(t.classification.version);
    auto aliases = StringArray::fromTokens(type.words.replace("|", " "), " ", "");
    const StringArray redundant{"in",     "out",    "top",    "bottom",  "batter", "reso",  "down", "up",
                                "btm",    "under",  "inside", "outside", "amp",    "cab",   "di",   "mono",
                                "stereo", "preamp", "drum",   "drums",   "hi",     "floor", "rack", "take",
                                "sample", "bass",   "synth",  "audio",   "cons"};
    std::map<int, std::pair<int, String>> compounds;
    int offset = 0;
    for (auto chunk : StringArray::fromTokens(stem, " _.-()[]/", "")) {
        auto pieces = tokens(chunk);
        bool keep = pieces.size() > 1 && !pieces[0].containsOnly("0123456789") && !aliases.contains(pieces[0]) &&
                    !StringArray{"sm", "m", "r", "d", "md", "u", "beta", "km", "mic", "fet"}.contains(pieces[0]);
        for (auto w : pieces)
            if (aliases.contains(w) || (redundant.contains(w) && w != "take") || shared.count(w))
                keep = false;
        if (keep)
            compounds.emplace(offset, std::pair{pieces.size(), chunk});
        offset += pieces.size();
    }
    for (int i = 0; i < words.size(); ++i) {
        auto w = words[i];
        if (auto it = compounds.find(i); it != compounds.end()) {
            parts.addIfNotAlreadyThere(it->second.second);
            i += it->second.first - 1;
            continue;
        }
        if (w == specific)
            continue;
        if (w == "di" && t.classification.version.isEmpty()) {
            parts.addIfNotAlreadyThere("DI");
            continue;
        }
        if (w == "rhodes" || w == "wurli") {
            parts.addIfNotAlreadyThere(w.substring(0, 1).toUpperCase() + w.substring(1));
            continue;
        }
        if (StringArray{"sm", "m", "r", "d", "md", "u", "beta", "km", "mic", "fet"}.contains(w) &&
            i + 1 < words.size() && words[i + 1].containsOnly("0123456789")) {
            mics.add((w == "mic" ? String("Mic") : w.toUpperCase()) + words[++i]);
        } else if (w == "l" || w == "left" || w == "r" || w == "right")
            sides.add(w.startsWith("l") ? "L" : "R");
        else if (!aliases.contains(w) && !redundant.contains(w) && !shared.count(w) &&
                 w != t.classification.version.toLowerCase())
            parts.addIfNotAlreadyThere(w.substring(0, 1).toUpperCase() + w.substring(1));
    }
    if (base == "Bass" && parts.size() == 1 && basename(t.name).containsChar('.'))
        parts.add("1");
    parts.addArray(mics);
    if (t.partner.isEmpty() || !checked(t, "L/R pair"))
        parts.addArray(sides);
    return parts.isEmpty() ? cleanName(t.name) : parts.joinIntoString("_");
}
} // namespace
void overlayProperties(var &dest, const var &source) {
    if (auto *d = source.getDynamicObject())
        for (auto &p : d->getProperties())
            put(dest, p.name, p.value);
}
StringArray factoryPresets() { return {"Standard", "Gentle", "Clean only", "As recorded"}; }
StringArray quChuJingYinPresets() { return {"Vocals", "Drum hits", "Percussion", "Instruments"}; }
StringArray nameFormats() {
    return {"{n}_{auto}",           "{n} {auto}",  "{n}_{type}_{version}-{name}", "{n}_{name}",
            "{n} {template}",       "{n} {clean}", "{n} {family} - {clean}",      "{n}_{type}_{clean}",
            "{session}_{n}_{clean}"};
}
String safeName(String s) {
    s = juce::File::createLegalFileName(s.replaceCharacters("<>:\"/\\|?*", "_________"))
            .trim()
            .trimCharactersAtEnd(". ");
    if (s.length() > 140)
        s = s.substring(0, 140).trimCharactersAtEnd(". ");
    if (s.isEmpty())
        s = "Untitled";
    auto device = s.upToFirstOccurrenceOf(".", false, false).toUpperCase();
    if (windowsDevice(device)) s = "_" + s;
    return s;
}
String familyColour(const String &family) {
    static const std::map<String, String> colours{
        {"Drums and percussion", "e4b078"}, {"Bass", "b9a6e9"},    {"Vocals", "f1a6b6"}, {"Guitars", "99c5ea"},
        {"Keyboards and synths", "84d7cb"}, {"Strings", "bad184"}, {"Winds", "e0c47e"},  {"Effects", "c5acdb"}};
    auto it = colours.find(family);
    return it == colours.end() ? "b5c4c5" : it->second;
}
var presetData(const String &name) {
    return props({{"title", name},
                  {"base", factoryPresets().contains(name) ? name : String("Standard")},
                  {"types", object()},
                  {"sameGain", false}});
}
var loadPreset(const Settings &s, const String &name) {
    if (!factoryPresets().contains(name)) {
        auto data = juce::JSON::parse(s.home.getChildFile("level_presets").getChildFile(safeName(name) + ".yaml"));
        if (data.isObject() && factoryPresets().contains(data["base"].toString()))
            return data;
    }
    return presetData(name);
}
bool storePreset(const Settings &s, const String &name, const var &data) {
    if (name.trim().isEmpty() || factoryPresets().contains(name, true) || safeName(name) != name ||
        !data.isObject())
        return false;
    auto copy = data.clone();
    put(copy, "title", name);
    return saveJson(s.home.getChildFile("level_presets").getChildFile(name + ".yaml"),
                    copy); // JSON is a YAML 1.2 flow document.
}
var quChuJingYinSettings(const String &name) {
    // Millisecond margins protect consonants on voices and keep transients tight on drums.
    bool drum = name == "Drum hits", perc = name == "Percussion", voice = name == "Vocals";
    return props({{"preset", name},
                  {"open", drum    ? -37.
                           : voice ? -44.
                                   : -42.},
                  {"close", drum    ? -37.
                            : voice ? -44.
                                    : -42.},
                  {"link", true},
                  {"minOpen", drum   ? 8.
                              : perc ? 12.
                                     : 30.},
                  {"minClosed", voice  ? 350.
                                : drum ? 85.
                                : perc ? 150.
                                       : 250.},
                  {"pre", drum ? 8. : 25.},
                  {"post", voice  ? 150.
                           : drum ? 50.
                                  : 90.},
                  {"fadeIn", drum ? 1. : 4.},
                  {"fadeOut", voice ? 22. : 8.}});
}
void nameOutputs(Review &review, const Session &session, const var &state) {
    auto opts = state["sessionOptions"];
    auto format = opts.getProperty("format", "{n}_{auto}").toString();
    auto slots = StringArray::fromLines(opts["template"].toString());
    slots.trim();
    slots.removeEmptyStrings();
    std::map<String, int> frequency;
    for (auto &t : review.tracks) {
        auto list = tokens(noRecordingTags(t.name));
        list.removeDuplicates(false);
        for (auto &word : list)
            ++frequency[word];
    }
    std::set<String> shared;
    for (auto &[word, n] : frequency)
        if (n >= 3 && n * 3 >= (int)review.tracks.size() * 2 &&
            (!word.containsOnly("0123456789") || word.getIntValue() >= 40))
            shared.insert(word);
    std::map<String, int> slotIndex;
    std::set<String> matched;
    for (int i = 0; i < slots.size(); ++i) {
        auto c = classify(slots[i]);
        int best = -1, score = 0;
        for (int j = 0; j < (int)review.tracks.size(); ++j) {
            auto &t = review.tracks[j];
            if (!t.enabled || t.removed || t.joinedTo.isNotEmpty() || matched.count(t.name) ||
                t.classification.type != c.type)
                continue;
            if (c.version.isNotEmpty() && c.version != t.classification.version)
                continue;
            int rank = 1;
            auto ws = tokens(t.name);
            for (auto w : tokens(slots[i]))
                if (ws.contains(w))
                    rank += w.containsOnly("0123456789") ? 8 : 1;
            if (rank > score) {
                score = rank;
                best = j;
            }
        }
        if (best >= 0) {
            auto name = review.tracks[best].name;
            matched.insert(name);
            slotIndex[name] = i;
        }
    }
    // An unnumbered slot can also collect additional mics/takes of its instrument.
    for (auto &t : review.tracks)
        if (t.enabled && !t.removed && t.joinedTo.isEmpty() && !matched.count(t.name)) {
            for (int i = 0; i < slots.size(); ++i) {
                auto c = classify(slots[i]);
                if (c.type != t.classification.type ||
                    (c.version.isNotEmpty() && c.version != t.classification.version))
                    continue;
                bool generic = true;
                for (auto w : tokens(slots[i]))
                    if (w.containsOnly("0123456789") || StringArray{"left", "right", "l", "r"}.contains(w))
                        generic = false;
                if (generic) {
                    slotIndex[t.name] = i;
                    break;
                }
            }
        }
    auto rank = [&](const Track &t) {
        auto it = slotIndex.find(t.name);
        return it == slotIndex.end() ? slots.size() : it->second;
    };
    std::stable_sort(review.tracks.begin(), review.tracks.end(),
                     [&](auto &a, auto &b) { return rank(a) < rank(b); });
    std::map<String, int> counts;
    std::map<String, String> stems;
    for (auto &t : review.tracks)
        if (t.enabled && !t.removed && t.joinedTo.isEmpty()) {
            stems[t.name] = autoStem(t, shared);
            ++counts[stems[t.name].toLowerCase()];
        }
    std::map<String, int> remaining, ordinals;
    for (auto &t : review.tracks)
        if (stems.count(t.name)) {
            auto &stem = stems[t.name];
            if (counts[stem.toLowerCase()] > 1) {
                for (auto w : tokens(noRecordingTags(t.name)))
                    if (!tokens(stem).contains(w) && !shared.count(w) && w != "stereo" && w != "mono")
                        stem += "_" + w.substring(0, 1).toUpperCase() + w.substring(1);
            }
            ++remaining[stem.toLowerCase()];
        }
    std::set<String> used;
    int n = 0;
    for (auto &t : review.tracks) {
        t.handName = state.getProperty(t.name, {})["handName"].toString().trim();
        t.output.clear();
        t.outputNumber = 0;
        if (!stems.count(t.name))
            continue;
        String stem = stems[t.name], name = stripNumber(basename(t.name));
        if (remaining[stem.toLowerCase()] > 1)
            stem += "_" + String(++ordinals[stem.toLowerCase()]);
        auto clean = cleanName(t.name), family = types()[t.classification.type].family;
        if (t.plan["joinTrack"].toString().isNotEmpty()) {
            auto words = StringArray::fromTokens(clean, " ", "");
            for (auto side : {"Left", "Right", "L", "R"})
                words.removeString(side, true);
            if (!words.isEmpty())
                clean = words.joinIntoString(" ");
        }
        bool spaced = format.contains(" {auto}") || format.startsWith("{auto} ");
        auto autoLabel = spaced
                             ? stem.replace("_", " ").replace("SynthBass", "Synth Bass").replace("HiHat", "Hi-Hat")
                         : format.contains("-{auto}") ? stem.replace("_", "-")
                                                      : stem;
        std::map<String, String> fields{{"n", String(++n).paddedLeft('0', 2)},
                                        {"auto", autoLabel},
                                        {"name", name},
                                        {"clean", clean},
                                        {"type", types()[t.classification.type].name},
                                        {"version", t.classification.version},
                                        {"family", family},
                                        {"original", basename(t.name)},
                                        {"session", session.archive ? session.source.getFileNameWithoutExtension()
                                                                    : session.source.getFileName()},
                                        {"template", slotIndex.count(t.name) ? slots[slotIndex[t.name]] : clean}};
        String result;
        for (int i = 0; i < format.length(); ++i) {
            if (format[i] == '{') {
                int end = format.indexOfChar(i + 1, '}');
                if (end > i && fields.count(format.substring(i + 1, end))) {
                    result += fields[format.substring(i + 1, end)];
                    i = end;
                    continue;
                }
            }
            result += format[i];
        }
        auto &hand = t.handName;
        result =
            result.replace("_-", "-").replace("-_", "_").replace("__", "_").replace("  ", " ").trimCharactersAtEnd(
                " _-");
        String base = safeName(hand.isEmpty() ? result : hand), unique = base;
        for (int suffix = 2; !used.insert(unique.toLowerCase()).second; ++suffix)
            unique = base + " (" + String(suffix) + ")";
        t.outputNumber = n;
        t.output = unique;
    }
}
void applyPlans(Review &r, const Session &session, const var &state, const ItemProgress &progress) {
    std::erase_if(r.tracks, [](const Track& t){return t.parent.isNotEmpty();});
    r.mix = state["hunYinQi"];r.cuHun=state["cuHun"];
    r.music = musicalDecisions(session.musicalAnalysis, state);
    auto preset = state["sessionOptions"]["preset"];
    auto base = preset.getProperty("base", "Standard").toString();
    bool raw = base == "As recorded";
    StringArray order;
    if (auto *arr = preset["order"].getArray())
        for (auto &v : *arr)
            order.add(v.toString());
    auto rank = [&](int type) {
        int i = order.indexOf(types()[type].name);
        return i < 0 ? order.size() + type : i;
    };
    std::stable_sort(r.tracks.begin(), r.tracks.end(),
                     [&](auto &a, auto &b) { return rank(a.classification.type) < rank(b.classification.type); });
    std::erase_if(r.warnings,[](auto& w){return w.name=="Notes tempo";});
    if((bool)r.music["tempoMismatch"])r.warnings.push_back({"Notes tempo","Review tempo","Notes give "+String((double)r.music["notes"]["bpm"],1)+" BPM; measured "+String((double)r.music["measuredBpm"],1)+" BPM.",Warning::amber});
    auto notes = r.music["notes"];
    for (auto &t : r.tracks) {
        if (state.getProperty(t.name, {}).hasProperty("enabled"))
            continue;
        auto stem = basename(t.name);
        for (int i = 0; i < notes["excludeTracks"].size(); ++i) {
            auto excluded = notes["excludeTracks"][i].toString();
            if (excluded.equalsIgnoreCase(t.name) || excluded.equalsIgnoreCase(stem))
                t.enabled = false;
        }
        auto words = tokens(stem);
        for (int i = 0; i + 1 < words.size(); ++i)
            if ((words[i] == "take" || words[i] == "toma") && words[i + 1].containsOnly("0123456789") &&
                notes.hasProperty("excludeTake") &&
                words[i + 1].getIntValue() == notes["excludeTake"].toString().getIntValue())
                t.enabled = false;
    }
    std::map<String, double> groupCut;
    long double origin = std::numeric_limits<long double>::infinity();
    auto timestamp = [](const Track &t) {
        return (long double)(juce::int64)t.data["timeReference"] / (double)t.data["rate"];
    };
    for (const auto &t : r.tracks)
        if (!t.removed && t.data.hasProperty("timeReference") && (double)t.data["rate"] > 0)
            origin = std::min(origin, timestamp(t));
    std::map<String, int> microphones;
    for (auto &t : r.tracks) {
        t.sourceGroup = microphoneGroup(t);
        ++microphones[t.sourceGroup];
        auto &kind = types()[t.classification.type];
        bool drum = kind.family == "Drums and percussion";
        double fundamental = lowest(t.data, drum);
        double hz = std::clamp(std::round(fundamental * .56), 16., 350.);
        auto [it, added] = groupCut.emplace(t.sourceGroup, hz);
        if (!added)
            it->second = std::min(it->second, hz);
    }
    int planned = 0;
    for (auto &t : r.tracks) {
        if (progress) progress(planned++, (int)r.tracks.size(), t.name);
        auto &kind = types()[t.classification.type];
        auto name = kind.name;
        auto entry = state[juce::Identifier(t.name)], type = preset["types"][juce::Identifier(name)].clone();
        if (!type.isObject())
            type = object();
        if (auto *version = preset["types"][juce::Identifier(t.classification.label())].getDynamicObject())
            for (auto &p : version->getProperties()) {
                auto op = type[p.name].clone();
                if (!op.isObject())
                    op = object();
                overlayProperties(op, p.value);
                put(type, p.name, op);
            }
        t.plan = object();
        if (!t.removed && t.data.hasProperty("timeReference") && (double)t.data["rate"] > 0)
            put(t.plan, "timelineStart", double(timestamp(t) - origin));
        t.joinedTo.clear();
        if (t.enabled && !t.removed && checked(t, "L/R pair") && t.partner.isNotEmpty()) {
            auto ws = tokens(t.name);
            if (ws.contains("r") || ws.contains("right"))
                for (auto &p : r.tracks)
                    if (p.name == t.partner && p.enabled && !p.removed && checked(p, "L/R pair"))
                        t.joinedTo = p.name;
        }
        auto &d = t.data;
        double rms = d["rms"], gap = d["gap"], activity = d["activity"];
        bool drum = kind.family == "Drums and percussion",
             close = name == "Kick" || name == "Snare" || name == "Tom";
        double fundamental = lowest(d, drum);
        double hz =
            name == "Kick" ? std::clamp(std::round(fundamental * .56), 16., 350.) : groupCut[t.sourceGroup];
        bool lpf = name == "Kick" || name == "Snare" || name == "Electric bass" ||
                   (name == "Electric guitar" && t.classification.version == "Amp");
        // Auto retains the fundamental (0.56x HPF); LPF is above the last octave within 32 dB of its strongest
        // band.
        auto bands = d["octaves"];
        double strongest = silenceDb, high = 2000;
        for (int i = 0; i < bands.size(); ++i)
            strongest = std::max(strongest, (double)bands[i]);
        for (int i = 0; i < bands.size(); ++i)
            if ((double)bands[i] > strongest - 32)
                high = 16 * std::pow(2., i + .8);
        String mode = type["hpf"].getProperty("mode", "Auto").toString();
        if (mode == "Fixed")
            hz = type["hpf"].getProperty("hz", 45.);
        double subEnergy = silenceDb;
        for (int i = 1; i < d["lowSpectrum"].size() && i * (double)d["lowBinHz"] < hz; ++i)
            subEnergy = std::max(subEnergy, (double)d["lowSpectrum"][i]);
        bool hp = mode == "Always" || mode == "Fixed" || (mode == "Auto" && subEnergy > -78);
        auto hpDefault = props(
            {{"enabled", !raw && hp},
             {"offered", !raw},
             {"hz", hz},
             {"slope", 0},
             {"phase", "Auto"},
             // Avoid pre-ringing on an isolated drum, preserve phase between related microphones.
             {"autoPhase", drum && microphones[t.sourceGroup] == 1 && (int)d["channels"] == 1 ? "Min" : "Zero"},
             {"option", "A"},
             {"mode", mode}});
        propose(t, "hpf", hpDefault,
                "Lowest source peak " + String(fundamental, 1) + " Hz; energy below " + String(hz, 0) +
                    " Hz: " + String(subEnergy, 1) + " dB.",
                type, entry);
        propose(t, "lpf",
                props({{"enabled", !raw && lpf},
                       {"offered", lpf},
                       {"hz", std::clamp(std::round(high), 1500., 18000.)},
                       {"option", "A"},
                       {"slope", 0}}),
                "Upper occupied octave ends near " + String(high, 0) + " Hz.", type, entry);
        double bleed = d.getProperty("quietHits", gap), hit = d.getProperty("hitLevel", rms),
               contrast = hit - bleed;
        bool ghost = (double)d.getProperty("softHitFraction", 0.) > .22;
        // Require a measurable gap floor. At 12 dB separation a midpoint threshold leaves 6 dB on either side.
        bool offer = t.classification.version != "Sample" && t.classification.version != "Rim" && !ghost &&
                     bleed > -63 && contrast > 3 && (close || name == "Hi-hat" || name == "Ride");
        double decay = d.getProperty("hitDecayMs", 100.);
        propose(t, "zaoYinMen",
                props({{"enabled", !raw && base != "Clean only" && offer && close && contrast >= 12},
                       {"offered", offer},
                       {"threshold", std::clamp((bleed + hit) / 2., -72., -6.)},
                       {"ratio", 4.},
                       {"range", 18.},
                       {"hysteresis", 4.},
                       {"attack", 2.},
                       {"lookahead", 3.},
                       {"hold", std::clamp(decay * .4, 15., 180.)},
                       {"release", std::clamp(decay, 40., 500.)},
                       {"detectHP", std::max(18., fundamental * .45)},
                       {"detectLP", std::min(16000., fundamental * (name == "Snare" ? 20. : 7.))}}),
                String(ghost ? "Soft hits protected. " : "") + "Hit level " + String(hit, 1) + " dB, quiet hits " +
                    String(bleed, 1) + " dB; decay " + String(decay, 0) + " ms.",
                type, entry);
        bool percussion = drum && !StringArray{"Kick",    "Snare", "Tom",       "Hi-hat",    "Ride",
                                               "Cymbals", "Room",  "Overheads", "Drum Stem", "Drum loop"}
                                       .contains(name);
        bool quChuJingYinType = (name == "Tom" && !ghost) || kind.family == "Vocals" || kind.family == "Guitars" ||
                         kind.family == "Bass" || kind.family == "Strings" || kind.family == "Winds" ||
                         kind.family == "Keyboards and synths" || kind.family == "Effects" || percussion;
        auto quChuJingYin = quChuJingYinSettings(type["quChuJingYin"]
                                       .getProperty("preset", kind.family == "Vocals" ? "Vocals"
                                                              : close                 ? "Drum hits"
                                                              : drum                  ? "Percussion"
                                                                                      : "Instruments")
                                       .toString());
        put(quChuJingYin, "enabled", !raw && quChuJingYinType && (double)d["longestGap"] >= .35);
        put(quChuJingYin, "offered", quChuJingYinType);
        propose(t, "quChuJingYin", quChuJingYin, "Active for " + String(activity, 1) + "% of the recording.", type, entry);
        bool dc = std::any_of(t.warnings.begin(), t.warnings.end(),
                              [](const auto &w) { return w.name == "DC" && (!w.selectable || w.checked); });
        propose(t, "dc", props({{"enabled", !raw && dc}, {"offered", dc}}),
                "Channel means: " + juce::JSON::toString(d["dc"], true), type, entry);
        propose(t, "hum", props({{"enabled", checked(t, "Hum")}, {"hz", d["humHz"]}}),
                "Mains " + d["humHz"].toString() + " Hz at " + d["humDb"].toString() + " dB.", type, entry);
        propose(t, "gain",
                props({{"enabled", !raw},
                       {"offered", true},
                       {"measure", raw ? "Off" : "RMS"},
                       {"target", -18.},
                       {"ceiling", raw ? 0. : -6.},
                       {"sameMics", preset.getProperty("sameGain", false)}}),
                "Active RMS " + String(rms, 1) + " dB; true peak " + String((double)d["truePeak"], 1) + " dBTP.",
                type, entry);
        bool vocal=kind.family=="Vocals";
        auto ride=tiaoPingQiSettings(name=="Backing vocals"?"Backing vocals":base=="Gentle"?"Gentle":"Lead vocal");
        put(ride,"enabled",vocal && !raw && base!="Clean only");put(ride,"offered",vocal);
        propose(t,"tiaoPingQi",ride,"Two-stage vocal gain riding.",type,entry);
        planTiaoPingQi(t);
        auto eq = dengHuaQiProposal(t, base, fundamental);
        propose(t, "dengHuaQi", eq,
                "Spectral balance for " + t.classification.label() + ": low " + String((double)eq["autolow"], 1) +
                    " dB, mid " + String((double)eq["automid"], 1) + " dB, high " +
                    String((double)eq["autohigh"], 1) + " dB.",
                type, entry);
        if (session.references.contains(t.name) || !(bool)eq["offered"]) {
            for (auto field : {"value", "proposed"}) {
                auto v = t.plan["dengHuaQi"][field];
                put(v, "enabled", false);
                put(v, "offered", false);
            }
        }
        auto applied = value(t.plan["dengHuaQi"]);
        updateDengHuaQiTrim(applied, d);
        dengHuaQiWarnings(t);
        auto clip = xiaoFengQiProposal(t, base);
        propose(t, "xiaoFengQi", clip,
                "Crest " + String((double)d["crest"], 1) + " dB, true peak " + String((double)d["truePeak"], 1) +
                    " dBTP; proposed shave " + String((double)clip["shave"], 1) + " dB.",
                type, entry);
        auto chain=xiaoGuoQiChuanJieDefaults();auto typeFx=type["xiaoGuoQiChuanJie"];
        overlayProperties(chain,state["xiaoGuoQiChuanJieLibrary"].getProperty(typeFx["preset"].toString(),{}));put(chain,"drum",drum);
        propose(t,"xiaoGuoQiChuanJie",chain,"VST3 effects run after WIDTH and before final level.",type,entry);
        auto op=t.plan["xiaoGuoQiChuanJie"];auto appliedFx=value(op);auto userFx=entry["xiaoGuoQiChuanJie"];
        if(userFx.hasProperty("preset")){
            appliedFx=xiaoGuoQiChuanJieDefaults();overlayProperties(appliedFx,state["xiaoGuoQiChuanJieLibrary"].getProperty(userFx["preset"].toString(),{}));
            put(appliedFx,"drum",drum);overlayProperties(appliedFx,userFx);put(op,"value",appliedFx);
        }
        for(int i=0;i<appliedFx["macros"].size();++i){auto key="macro"+String(i+1);
            if(!appliedFx.hasProperty(key))put(appliedFx,key,appliedFx["macros"][i]["value"]);}
        for (auto stage : processingPath)
            if (stage.bypassed)
                propose(t, stage.key, props({{"enabled", false}}), "Pass-through in M2.", {}, {});

        propose(t, "polarity", props({{"enabled", checked(t, "OUT Ø"_js)}}),
                "Stereo correlation " + String((double)d["correlation"], 3), {}, {});
        propose(t, "mono", props({{"enabled", checked(t, "Fake stereo") || checked(t, "Near mono")}}),
                d["relation"].toString() + "; " + d["channels"].toString() + " channels.", {}, {});
        propose(t, "join", props({{"enabled", checked(t, "L/R pair")}, {"match", checked(t, "L/R level")}}),
                t.partner.isEmpty() ? String("No L/R partner") : t.partner, {}, {});
        propose(t, "edgeFade", props({{"enabled", true}, {"ms", 5}}), "5 ms ramp at a discontinuous file edge.",
                {}, {});
        propose(t, "ultrasonic", props({{"enabled", true}, {"hz", 20000}}),
                "Low-pass transition above 20 kHz.", {}, {});
    }
    if (progress) progress(planned, planned, {});
    planDuiQi(r, session, state, raw);
    for (auto &t : r.tracks) {
        std::erase_if(t.warnings, [](const Warning &w) { return w.name == "Align" || w.name == "Polarity"; });
        auto op = t.plan["duiQi"], proposal = op["proposed"], applied = value(op);
        bool timing = std::abs((double)proposal["ms"]) > .01 || std::abs((double)applied["ms"]) > .01 ||
                      applied["map"].size() > 0;
        if (timing)
            t.warnings.push_back({"Align", "Align", op["reason"].toString(), Warning::amber, false, enabled(op)});
        bool alignedInversion = enabled(op) && (bool)applied["invert"];
        propose(t, "invertTrack", props({{"enabled", alignedInversion}, {"offered", true}}),
                "Invert track polarity", {}, state.getProperty(t.name, {}));
        bool inverted = enabled(t.plan["invertTrack"]);
        if ((bool)proposal["invert"] || (bool)applied["invert"] || inverted)
            t.warnings.push_back({"Polarity", "Invert track polarity", inverted ? t.plan["invertTrack"]["reason"].toString() : op["reason"].toString(),
                                  Warning::amber, false, inverted});
        for (auto &w : t.warnings)
            if (w.name == "DC") w.checked = enabled(t.plan["dc"]);
    }
    auto closeDrum=[](const Track& t) {
        return StringArray{"Kick","Snare","Tom"}.contains(types()[t.classification.type].name) && !t.removed;
    };
    const bool drumBus=state["sessionOptions"]["quLouYin"];
    for (auto& target : r.tracks) {
        std::erase_if(target.warnings,[](const Warning& w){return w.name=="Bleed reduction";});
        if (!closeDrum(target)) continue;
        juce::Array<var> refs;
        double bleedPeak=silenceDb;
        const auto targetKind = types()[target.classification.type].name;
        bool sidechainDrum = targetKind == "Kick" || targetKind == "Snare";
        var sidechain;
        const Track *keyMic = nullptr;
        double keyLevel = -48.;
        for (const auto& mic : r.tracks) {
            if (!closeDrum(mic) || target.name==mic.name || mic.sourceGroup==target.sourceGroup) continue;
            auto& ref=mic.data["waveMax"]; auto& src=target.data["waveMax"];
            if (!ref.size() || !src.size() || mic.data["waveMin"].size()!=ref.size() || target.data["waveMin"].size()!=src.size()) continue;
            auto secondsPerBin=[](const Track& t,int n) {
                return (double)t.data["samples"]/std::max(1.,(double)t.data["rate"])/n;
            };
            double targetBin = std::max(1.e-12, secondsPerBin(target,src.size()));
            double ratio=secondsPerBin(mic,ref.size())/targetBin;
            double shift = (double(mic.plan["timelineStart"]) - double(target.plan["timelineStart"])) / targetBin;
            double refPeak=std::pow(10.,(double)mic.data["samplePeak"]/20.);
            double ownPeak=std::pow(10.,(double)target.data["samplePeak"]/20.);
            std::vector<double> estimates;
            for (int j=0;j<ref.size();++j) {
                auto k=(int64_t)std::floor((j+.5)*ratio + shift);
                if(k<0) continue;
                if(k>=src.size()) break;
                double x=std::max((double)ref[j],-(double)mic.data["waveMin"][j]);
                double y=std::max((double)src[k],-(double)target.data["waveMin"][k]);
                if(x>std::max(.002,refPeak*.22) && y<ownPeak*.50) estimates.push_back(y/x);
            }
            if(estimates.size()<3) continue;
            std::sort(estimates.begin(),estimates.end());
            double spill=estimates[estimates.size()/2];
            // Reject unrelated hits: repeated reference-dominant bins must agree on pickup level.
            if(spill<.015 || spill>.75 || estimates[estimates.size()*3/4]-estimates[estimates.size()/4]>spill*.85) continue;
            auto corrections=object();
            for(auto key:{"dc","mono","polarity","invertTrack","hum","duiQi","timelineStart"}) put(corrections,key,mic.plan[key]);
            refs.add(props({{"name",mic.name},{"corrections",corrections},{"spill",spill},{"pcmHash",mic.data["pcmHash"]}}));
            bleedPeak=std::max(bleedPeak,powerDb(spill*spill*refPeak*refPeak));
            double pickup = powerDb(spill*spill*refPeak*refPeak);
            if (sidechainDrum && types()[mic.classification.type].name == (targetKind == "Kick" ? "Snare" : "Kick") &&
                pickup > keyLevel && pickup > double(target.data.getProperty("gap", -80.)) + 4.) {
                sidechain = refs.getLast();
                keyMic = &mic;
                keyLevel = pickup;
            }
        }
        if (sidechainDrum) {
            auto gate = target.plan["zaoYinMen"];
            auto defaults = gate["proposed"];
            auto type = preset["types"][juce::Identifier(targetKind)]["zaoYinMen"];
            auto version = preset["types"][juce::Identifier(target.classification.label())]["zaoYinMen"];
            auto proposeValue = [&](const char *key, var setting) {
                put(defaults, key, version.getProperty(key, type.getProperty(key, setting)));
            };
            proposeValue("sc", sidechain.isObject() && !raw && base != "Clean only");
            proposeValue("scRange", 18.);
            if (sidechain.isObject()) {
                put(target.plan, "scGuide", sidechain);
                proposeValue("range", (bool)defaults["enabled"] && residualDrumBleed(target, *keyMic, sidechain["spill"]) ? 4. : 0.);
                proposeValue("enabled", !raw && base != "Clean only");
                put(defaults, "offered", true);
            }
            auto applied = defaults.clone();
            overlayProperties(applied, gate["user"]);
            put(applied, "scAvailable", sidechain.isObject());
            if (!sidechain.isObject()) put(applied, "sc", false);
            put(gate, "value", applied);
        }
        // Propose only when repeatable spill peaks exceed -48 dBFS. Never enable a session implicitly.
        bool offered=bleedPeak > -48.;
        propose(target,"quLouYin",props({{"enabled",drumBus && offered && !raw},{"amount",85.},{"offered",offered}}),
                "Bleed reduction",{},state.getProperty(target.name,{}));
        auto v=value(target.plan["quLouYin"]);
        put(v,"references",refs); put(v,"beforeDb",bleedPeak); put(v,"sessionOn",drumBus);
        put(v,"enabled",drumBus && offered && (bool)v["enabled"]);
        if(offered)target.warnings.push_back({"Bleed reduction","Reduce drum bleed",
            String(bleedPeak,1)+" dBFS",Warning::amber,drumBus,(bool)v["enabled"]});
    }
    // A soft hit on the top/inside mic also holds the other mics of that source open.
    std::map<String, std::set<double>> groupHits;
    for (const auto &t : r.tracks) {
        auto guide = t.plan["scGuide"];
        if (!guide.isObject() || microphones[t.sourceGroup] < 2) continue;
        auto mic = std::find_if(r.tracks.begin(), r.tracks.end(), [&](const auto &m) { return m.name == guide["name"].toString(); });
        if (mic == r.tracks.end()) continue;
        auto &levels = t.data["vocalLevels"], &other = mic->data["vocalLevels"];
        double start = t.plan["timelineStart"], keyStart = mic->plan["timelineStart"];
        double spillDb = powerDb(std::pow(double(guide["spill"]), 2));
        double floor = std::max(-75., double(t.data["gap"]) + 6.);
        for (int i = 0; i < levels.size(); ++i) {
            double at = start + i * .02;
            auto j = std::llround((at - keyStart) / .02);
            double keyDb = j >= 0 && j < other.size() ? double(other[int(j)]) : silenceDb;
            if (double(levels[i]) > std::max(floor, keyDb + spillDb + 5.) &&
                (!i || double(levels[i]) > double(levels[i-1]) + 3.))
                groupHits[t.sourceGroup].insert(at);
        }
    }
    for (auto &t : r.tracks)
        if (t.plan.hasProperty("scGuide") && groupHits.count(t.sourceGroup)) {
            juce::Array<var> hits;
            for (double at : groupHits[t.sourceGroup]) hits.add(at);
            put(t.plan, "scGroupHits", hits);
        }
    for(auto& t:r.tracks){
        auto guide=value(t.plan["duiQi"])["guide"].toString();
        if(guide.isEmpty() && types()[t.classification.type].name=="Lead vocal double")
            for(auto& candidate:r.tracks)if(types()[candidate.classification.type].name=="Lead vocal"){guide=candidate.name;break;}
        for(auto& candidate:r.tracks)if(candidate.name==guide && t.name!=guide && types()[candidate.classification.type].family=="Vocals"){
            put(t.plan,"levelGuide",guide);
            auto signature=candidate.data["pcmHash"].toString()+juce::JSON::toString(candidate.plan,true);
            put(t.plan,"levelGuideHash",juce::SHA256(signature.toRawUTF8(),signature.getNumBytesAsUTF8()).toHexString());break;
        }
    }
    for (auto &right : r.tracks)
        if (right.joinedTo.isNotEmpty())
            for (auto &left : r.tracks)
                if (left.name == right.joinedTo) {
                    put(left.plan, "joinTrack", right.name);
                    put(left.plan, "joinPlan", right.plan);
                    put(left.plan, "joinHash", right.data["pcmHash"]);
                    put(left.plan, "joinGain",
                        checked(left, "L/R level")
                            ? std::pow(10., ((double)left.data["rms"] - (double)right.data["rms"]) / 20)
                            : 1.);
                }
    nameOutputs(r, session, state);
    insertCopies(r,state);
}
} // namespace qianzou
