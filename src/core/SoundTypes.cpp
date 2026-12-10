#include "Yamnet.h"
#include <set>
namespace qianzou {
namespace {
struct Cue {
    const char *type;
    const char *labels;
};
const Cue cues[]{
    {"Drum Stem", "Drum kit|Drums"},
    {"Kick", "Bass drum|Kick drum"},
    {"Snare", "Snare drum|Rimshot"},
    {"Hi-hat", "Hi-hat"},
    {"Tom", "Tom-tom drum"},
    {"Ride", "Ride cymbal"},
    {"Cymbals", "Cymbal|Crash cymbal"},
    {"Drum loop", "Drum machine"},
    {"Claps", "Clapping|Hands"},
    {"Shaker", "Maraca|Rattle (instrument)"},
    {"Tambourine", "Tambourine"},
    {"Congas/bongos/cajón", "Bongo drum|Conga|Djembe"},
    {"Percussion (other)", "Percussion|Tabla|Timpani|Steelpan"},
    {"Electric bass", "Bass guitar"},
    {"Double bass", "Double bass"},
    {"Synth bass / 808", "Synth bass"},
    {"Lead vocal", "Singing|Male singing|Female singing|Child singing|Rapping|Vocal music|Humming"},
    {"Backing vocals", "Harmonizing|Vocal harmony"},
    {"Choir (ensemble)", "Choir|Chant"},
    {"Acoustic guitar", "Acoustic guitar|Steel guitar, slide guitar|Flamenco"},
    {"Electric guitar", "Electric guitar|Distortion|Guitar"},
    {"Banjo/mandolin/ukulele", "Banjo|Mandolin|Ukulele"},
    {"Piano", "Piano|Grand piano|Honky-tonk piano"},
    {"Electric piano", "Electric piano"},
    {"Organ", "Organ|Electronic organ|Hammond organ"},
    {"Keyboards (other)", "Keyboard (musical)|Harpsichord|Clavinet"},
    {"Synthesizer (other)", "Synthesizer"},
    {"Vibraphone/marimba/glockenspiel", "Mallet percussion|Marimba, xylophone|Glockenspiel|Vibraphone"},
    {"Strings (section)", "Bowed string instrument|String section|Pizzicato"},
    {"Violin/viola", "Violin, fiddle|Viola"},
    {"Cello", "Cello"},
    {"Harp", "Harp"},
    {"Brass (section)", "Brass instrument|French horn"},
    {"Trumpet", "Trumpet"},
    {"Trombone", "Trombone"},
    {"Saxophone", "Saxophone"},
    {"Flute/clarinet…", "Flute|Clarinet|Woodwind instrument"},
    {"Harmonica", "Harmonica"},
    {"Effects", "Sound effect"},
    {"Click track", "Metronome|Clicking"}};
} // namespace
var heardTypes(const StringArray &classes, std::span<const float> scores) {
    static const auto mapping = [] {
        std::map<String, int> m;
        for (auto cue : cues) {
            auto id = findType(String::fromUTF8(cue.type));
            for (auto label : StringArray::fromTokens(cue.labels, "|", ""))
                m[label.toLowerCase()] = id;
        }
        return m;
    }();
    std::map<int, double> typesHeard;
    double music = 0, kit = 0;
    for (int i = 0; i < classes.size() && i < (int)scores.size(); ++i) {
        double v = scores[i];
        if (!std::isfinite(v) || v <= .06)
            continue;
        auto key = classes[i].toLowerCase();
        if (key == "music" || key == "instrumental music")
            music = std::max(music, v);
        if (key == "drum" || key == "drum kit")
            kit = std::max(kit, v);
        if (auto it = mapping.find(key); it != mapping.end() && it->second >= 0)
            typesHeard[it->second] = std::max(typesHeard[it->second], key == "guitar" ? v * .68 : v);
    }
    std::set<String> families;
    int drums = 0;
    bool vocals = false;
    for (auto [id, v] : typesHeard)
        if (v >= .27) {
            const auto &family = types()[id].family;
            families.insert(family);
            if (family == "Drums and percussion" && types()[id].name != "Drum Stem")
                ++drums;
            vocals |= family == "Vocals";
        }
    if (kit >= .3 || drums >= 2) {
        double p = std::max(kit * (drums == 1 ? .62 : 1.), drums >= 2 ? .72 : 0.);
        auto &score = typesHeard[findType("Drum Stem")];
        score = std::max(p, score);
        if (drums >= 2 && kit > .4)
            score = std::min(.97, .65 + .35 * kit);
    }
    if ((families.size() >= 3 && music >= .5) || (vocals && drums && music >= .65))
        typesHeard[findType("Mix")] = std::min(.98, .65 + .34 * music);
    std::vector<std::pair<int, double>> ordered(typesHeard.begin(), typesHeard.end());
    std::stable_sort(ordered.begin(), ordered.end(), [](auto a, auto b) { return a.second > b.second; });
    juce::Array<var> result;
    for (auto [id, p] : ordered) {
        auto e = object();
        put(e, "type", types()[id].name);
        put(e, "family", types()[id].family);
        put(e, "score", std::clamp(p, 0., 1.));
        result.add(e);
        if (result.size() == 5)
            break;
    }
    return result;
}
String heardDescription(const Track &t) {
    StringArray entries;
    if (auto *a = t.data["heard"].getArray())
        for (auto &e : *a)
            entries.add(e["type"].toString() + " " + String(juce::roundToInt(100. * (double)e["score"])) + "%");
    return entries.isEmpty() ? String{} : "Heard: " + entries.joinIntoString(", ");
}
namespace {
double envelopeMatch(const var &a, const var &b) {
    const int n = a.size();
    if (n < 12 || n != b.size())
        return 0;
    double x = 0, y = 0, xx = 0, yy = 0, xy = 0;
    for (int i = 0; i < n; ++i) {
        double u = std::max(-70., double(a[i])), v = std::max(-70., double(b[i]));
        x += u;
        y += v;
        xx += u * u;
        yy += v * v;
        xy += u * v;
    }
    return (xy - x * y / n) / std::sqrt(std::max(1.e-12, (xx - x * x / n) * (yy - y * y / n)));
}
std::optional<double> brightness(const var &data) {
    auto &spectrum = data["spectrum"];
    double step = data["binHz"], low = 0, high = 0;
    if (step <= 0 || step * spectrum.size() < 6000.)
        return {};
    for (int i = 1; i < spectrum.size(); ++i) {
        double hz = i * step, energy = std::pow(10., double(spectrum[i]) / 10.);
        if (hz >= 60 && hz <= 500)
            low += energy;
        if (hz >= 1800 && hz <= 6000)
            high += energy;
    }
    if (low <= 1.e-12 || high <= 1.e-12)
        return {};
    return powerDb(high / low);
}
void assignMicVersions(Review &review, const var &state) {
    std::map<String, std::vector<Track *>> groups;
    for (auto &t : review.tracks) {
        if (t.removed || !t.data["heard"].size())
            continue;
        auto type = types()[t.classification.type].name;
        if (type != "Kick" && type != "Snare" && type != "Electric bass" && type != "Electric guitar")
            continue;
        auto v = t.classification.version;
        auto words = tokens(t.name);
        if (v == "Sample" || v == "Sub" || v == "Rim" || words.contains("left") || words.contains("right") ||
            words.contains("l") || words.contains("r"))
            continue;
        groups[microphoneGroup(t)].push_back(&t);
    }
    for (auto &[group, tracks] : groups) {
        if (tracks.size() != 2)
            continue;
        auto &a = *tracks[0];
        auto &b = *tracks[1];
        double correlation = envelopeMatch(a.data["vocalLevels"], b.data["vocalLevels"]);
        if (correlation < .88)
            continue;
        auto type = types()[a.classification.type].name;
        // The close kick and snare wires tend to have more upper-band attack.
        // DI/amp brightness is ambiguous; only use the complementary labelled mic.
        String bright = type == "Kick" ? "In" : type == "Snare" ? "Bottom" : "DI";
        String dark = type == "Kick" ? "Out" : type == "Snare" ? "Top" : "Amp";
        auto left = brightness(a.data), right = brightness(b.data);
        bool clear = (type == "Kick" || type == "Snare") && left && right && std::abs(*left - *right) >= 8.;
        auto va = a.classification.version, vb = b.classification.version;
        for (int i = 0; i < 2; ++i) {
            auto &t = *tracks[i];
            if (findType(state.getProperty(t.name, {})["type"].toString()) >= 0)
                continue;
            String other = i == 0 ? vb : va;
            String likely = clear             ? ((i == 0 ? *left > *right : *right > *left) ? bright : dark)
                            : other == bright ? dark
                            : other == dark   ? bright
                                              : String{};
            if (likely.isEmpty())
                continue;
            String reason = "Mic envelope correlation " + String(correlation, 2);
            if (clear)
                reason += ", upper-to-low band difference " + String(std::abs(*left - *right), 1) + " dB";
            if (t.classification.version.isEmpty()) {
                t.classification.version = likely;
                t.classification.reason += " · "_js + reason;
            } else if (clear && t.classification.version != likely) {
                t.heardVersion = likely;
                t.warnings.push_back({"Version", "Review version", reason + " → "_js + likely, Warning::amber});
            }
        }
    }
}
} // namespace
void applySoundTypes(Review &review, const var &state) {
    int drumTracks = 0;
    for (auto &t : review.tracks) {
        auto heard = t.data["heard"];
        if (heard.size() && findType(state.getProperty(t.name, {})["type"].toString()) < 0) {
            auto &c = t.classification;
            auto name = heard[0]["type"].toString();
            int id = findType(name);
            double p = heard[0]["score"];
            if (id >= 0 && types()[c.type].name == "Unclassified" && p >= .22) {
                bool close = heard.size() > 1 && p - (double)heard[1]["score"] < .11;
                c = {id, {}, heardDescription(t), close ? std::min(.70, p) : p};
            } else if (id >= 0 && c.type != id && p >= .82)
                t.warnings.push_back(
                    {"Type", "Review type", c.reason + " · "_js + heardDescription(t), Warning::amber});
        }
        if (!t.removed && types()[t.classification.type].family == "Drums and percussion")
            ++drumTracks;
    }
    for (auto &t : review.tracks) {
        if (!t.data["heard"].size() || findType(state.getProperty(t.name, {})["type"].toString()) >= 0)
            continue;
        auto &c = t.classification;
        auto name = types()[c.type].name;
        if (drumTracks == 1 && types()[c.type].family == "Drums and percussion" && name != "Kick" &&
            name != "Snare" && c.reason.startsWith("Heard:")) {
            c = {findType("Drum Stem"), {}, "Only drum track in the session. " + heardDescription(t), .76};
        } else if (name == "Tom" && c.version.isEmpty()) {
            auto &low = t.data["activeLowSpectrum"];
            double hz = t.data["lowBinHz"], best = -160., freq = 0.;
            for (int i = 1; i < low.size() && i * hz <= 260.; ++i)
                if (i * hz >= 48. && (double)low[i] > best) {
                    best = low[i];
                    freq = i * hz;
                }
            if (freq > 0 && best > -85.) {
                c.version = freq < 110. ? "Floor" : "Rack";
                c.reason += " · Fundamental "_js + String(freq, 0) + " Hz";
            }
        } else if ((name == "Kick" || name == "Snare") && c.version != "Sample" && c.version != "Rim" &&
                   t.data.hasProperty("gap") && (double)t.data["gap"] < -70 && (double)t.data["activity"] < 82 &&
                   (double)t.data["activity"] > 1 && drumTracks > 1) {
            t.warnings.push_back({"Sample?", "Review version",
                                  "Quiet gaps at " + String((double)t.data["gap"], 1) +
                                      " dBFS. Make it Sample or keep the recorded mic.",
                                  Warning::amber});
        }
    }
    assignMicVersions(review, state);
}
} // namespace qianzou
