#include "RenderMedia.h"
#include "Locale.h"
#include "SessionLibrary.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <numbers>
#include <numeric>
#include <optional>
namespace qianzou {
namespace {
using Signal = std::vector<double>;
constexpr double tau = 2 * std::numbers::pi;
Signal downmix(const File &f, int rate, const Cancel &cancel) {
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(f));
    if (!r)
        throw std::runtime_error(("Cannot read " + f.getFileName()).toStdString());
    int nc = std::min(2, (int)r->numChannels);
    double step = r->sampleRate / rate;
    Signal out((size_t)std::ceil(r->lengthInSamples / step));
    juce::AudioBuffer<float> data(nc, 4096);
    size_t bin = 0;
    double sum = 0;
    int count = 0;
    for (juce::int64 pos = 0; pos < r->lengthInSamples; pos += 4096) {
        if (cancel && cancel())
            throw std::runtime_error("Cancelled");
        int n = (int)std::min<juce::int64>(4096, r->lengthInSamples - pos);
        if (!r->read(&data, 0, n, pos, true, true))
            throw std::runtime_error("Reference analysis read failed");
        for (int i = 0; i < n; ++i) {
            size_t j = (size_t)((pos + i) / step);
            if (j != bin) {
                out[bin] = sum / std::max(1, count);
                sum = 0;
                count = 0;
                bin = j;
            }
            for (int c = 0; c < nc; ++c)
                sum += data.getSample(c, i) / nc;
            ++count;
        }
    }
    if (count && bin < out.size())
        out[bin] = sum / count;
    return out;
}
Signal accents(const Signal &a, int hop) {
    Signal f;
    double prev = 0;
    for (size_t i = 0; i < a.size(); i += hop) {
        size_t end = std::min(a.size(), i + hop);
        double s = std::inner_product(a.begin() + i, a.begin() + end, a.begin() + i, 0.);
        double rms = std::sqrt(s / (end - i));
        f.push_back(std::max(0., rms - prev) + .12 * rms);
        prev = rms;
    }
    return f;
}
double corr(const Signal &a, const Signal &b, int start, int end, int offset) {
    start = std::max(start, -offset);
    end = std::min({end, (int)a.size(), (int)b.size() - offset});
    if (end - start < 8)
        return 0;
    double x = 0, y = 0, xx = 0, yy = 0, xy = 0;
    for (int i = start; i < end; ++i) {
        auto l = a[i], r = b[i + offset];
        x += l;
        y += r;
        xx += l * l;
        yy += r * r;
        xy += l * r;
    }
    double n = end - start;
    return (xy - x * y / n) / std::sqrt(std::max(1.e-20, (xx - x * x / n) * (yy - y * y / n)));
}
} // namespace
bool relatedTempo(double measured, double use) {
    if (measured <= 0 || use <= 0)
        return false;
    for (double m : {.5, 1., 2.})
        if (std::abs(measured * m - use) <= std::max(.65, .009 * use))
            return true;
    return false;
}
bool clickAvailable(const var &m) {
    return (bool)m["measuredFixed"] && relatedTempo(m["measuredBpm"], m["bpm"]) && !m["changes"].size();
}
BeatGrid renderGrid(const var &m) {
    auto grid = beatGrid(m, true);
    if (!(bool)m["measuredFixed"] && (double)m["measuredBpm"] > 0 && m["changes"].size() == 0)
        grid.bpm = m["measuredBpm"];
    return grid;
}
size_t leadFrames(const var &m, int rate, bool snap) {
    if (!snap || m["changes"].size() || (double)m.getProperty("measuredBpm", m["bpm"]) <= 0)
        return 0;
    return (size_t)std::llround(renderGrid(m).leadIn() * rate);
}
std::vector<int64_t> beatFrames(const var &m, int rate, size_t length, size_t lead, bool snap) {
    std::vector<int64_t> ticks;
    if (!clickAvailable(m))
        return ticks;
    auto g = renderGrid(m);
    double period = 60. / g.bpm, origin = snap ? 0. : std::fmod(g.downbeat, period);
    for (int64_t beat = 0;; ++beat) {
        auto at = std::llround((origin + beat * period) * rate);
        if (at >= (int64_t)length)
            break;
        ticks.push_back(at);
    }
    return ticks;
}
Audio tickAudio(size_t n, int rate, const std::vector<int64_t> &frames, bool spike) {
    Audio a(1, Signal(n));
    int width = std::max(1, (int)(rate * (spike ? .004 : .018)));
    for (auto at : frames)
        if (at >= 0)
            for (int j = 0; j < width && at + j < (int64_t)n; ++j) {
                double t = j / (double)rate;
                a[0][at + j] = spike ? .45 * std::exp(-6. * j / width)
                                     : .26 * std::cos(tau * 1390 * t) * std::exp(-6. * j / width);
            }
    return a;
}
std::vector<DrumHit> drumHits(const Audio &a, double sr, const String &type) {
    if (a.empty() || a.front().empty())
        return {};
    auto n = a.front().size();
    size_t hop = std::max(1, juce::roundToInt(.002 * sr));
    Signal peak((n + hop - 1) / hop);
    for (auto &ch : a)
        for (size_t i = 0; i < n; ++i)
            peak[i / hop] = std::max(peak[i / hop], std::abs(ch[i]));
    double max = *std::max_element(peak.begin(), peak.end());
    if (max < 1.e-5)
        return {};
    double floor = std::max(1.e-5, max * .019), slow = 0;
    std::vector<std::pair<int64_t, double>> hits;
    bool armed = true;
    int last = -1000;
    for (int j = 0; j < (int)peak.size(); ++j) {
        double p = peak[j];
        if (p < floor || p < .52 * slow)
            armed = true;
        if (j - last > 17 && p > floor && (armed || p > 2.8 * slow) && p > 1.65 * slow) {
            double hit = 0;
            for (int k = j; k < std::min(j + 15, (int)peak.size()); ++k)
                hit = std::max(hit, peak[k]);
            size_t begin = j ? (j - 1) * hop : 0, end = std::min(n, (j + 1) * hop);
            double threshold = std::max({max * .0015, hit * .012, slow * 1.12});
            size_t i = begin;
            for (; i < end; ++i) {
                double x = 0;
                for (auto &ch : a)
                    x = std::max(x, std::abs(ch[i]));
                if (x > threshold)
                    break;
            }
            hits.emplace_back(i == end ? j * hop : i, hit);
            armed = false;
            last = j;
        }
        slow = .88 * slow + .12 * p;
    }
    std::vector<DrumHit> notes;
    for (auto [at, pk] : hits) {
        bool weak = pk < max * .13;
        if (weak && type == "Tom")
            continue;
        notes.push_back({at, std::clamp(juce::roundToInt(127 * std::sqrt(pk / max)), 1, 127), weak});
    }
    return notes;
}
int drumNote(const String &type, int tomIndex) {
    static constexpr int toms[]{50, 48, 47, 45, 43, 41};
    return type == "Kick" ? 35 : type == "Snare" ? 38 : toms[std::clamp(tomIndex, 0, 5)];
}
void writeDrumMidi(const File &file, const std::vector<DrumHit> &hits, int note, double rate, size_t lead,
                   const BeatGrid &grid) {
    // 9600 PPQ preserves sub-millisecond attacks even at a slow session tempo.
    constexpr int ppq = 9600;
    double bpm = grid.bpm > 0 ? grid.bpm : 120.;
    std::map<double, double> changes{{0, bpm}};
    for (auto [bar, tempo] : grid.changes)
        changes[std::max(0., grid.atBar(bar - 1) + lead / rate)] = tempo;
    auto tick = [&](double seconds) {
        double beats = 0, prior = 0, speed = bpm;
        for (auto [t, next] : changes) {
            if (t > seconds)
                break;
            beats += (t - prior) * speed / 60;
            prior = t;
            speed = next;
        }
        return std::round(ppq * (beats + (seconds - prior) * speed / 60));
    };
    juce::MidiMessageSequence seq;
    auto add = [&](juce::MidiMessage m, double t) {
        m.setTimeStamp(tick(t));
        seq.addEvent(m);
    };
    for (auto [t, next] : changes)
        add(juce::MidiMessage::tempoMetaEvent(juce::roundToInt(60000000. / next)), t);
    add(juce::MidiMessage::timeSignatureMetaEvent(grid.numerator, grid.denominator), 0);
    for (auto h : hits) {
        double t = (lead + h.frame) / rate;
        add(juce::MidiMessage::noteOn(10, note, (juce::uint8)h.velocity), t);
        add(juce::MidiMessage::noteOff(10, note), t + .025);
    }
    juce::MidiFile midi;
    midi.setTicksPerQuarterNote(ppq);
    midi.addTrack(seq);
    auto stream = file.createOutputStream();
    if (!stream || !midi.writeTo(*stream, 0))
        throw std::runtime_error("Cannot write drum MIDI");
    stream->flush();
    if (stream->getStatus().failed())
        throw std::runtime_error("Incomplete MIDI output");
}
String RefTiming::description() const {
    if (timestamped) return displayMessage("BWF time reference {0} s", {String(-offset, 6)});
    return agreed ? "Reference aligned " + String(-offset * 1000, 1) + " ms (" + String(agreed) + "/" +
                        String(tested) + " sections agree)"
                  : "No consistent reference match; original timing.";
}
RefTiming compareReference(const Signal &sum, const Signal &ref, double sr) {
    RefTiming out;
    int hop = std::max(1, juce::roundToInt(sr * .01));
    auto a = accents(sum, hop), b = accents(ref, hop);
    int n = std::min((int)a.size(), (int)b.size());
    if (n < 24)
        return out;
    int width = std::min(n / 2, 240), radius = std::min(3000, (int)std::max(a.size(), b.size()) / 2);
    std::vector<double> offsets;
    for (int k = 0; k < 7; ++k) {
        int start = (int)((a.size() - width) * k / 6), end = start + width;
        int best = 0;
        double score = 0;
        for (int lag = std::max(-radius, -start); lag <= std::min(radius, (int)b.size() - end); ++lag) {
            double c = corr(a, b, start, end, lag);
            if (c > score) {
                score = c;
                best = lag;
            }
        }
        ++out.tested;
        if (score < .33)
            continue;
        int mid = best * hop, refined = mid;
        double fine = 0;
        int first = start * hop, last = std::min((end - 1) * hop, first + (int)sr);
        for (int lag = mid - 2 * hop; lag <= mid + 2 * hop; ++lag) {
            double c = std::abs(corr(sum, ref, first, last, lag));
            if (c > fine) {
                fine = c;
                refined = lag;
            }
        }
        offsets.push_back((fine > .23 ? refined : mid) / sr);
    }
    for (auto pos : offsets) {
        Signal cluster;
        for (auto v : offsets)
            if (std::abs(v - pos) < .024)
                cluster.push_back(v);
        if ((int)cluster.size() > out.agreed) {
            std::sort(cluster.begin(), cluster.end());
            out.offset = cluster[cluster.size() / 2];
            out.agreed = (int)cluster.size();
        }
    }
    if (out.agreed < 3) {
        out.offset = 0;
        out.agreed = 0;
    }
    return out;
}
RefTiming referenceTiming(const Session &s, const Review &r, const Settings &prefs, const File &file,
                          const Cancel &cancel) {
    if (!file.existsAsFile())
        return {};
    String key =
        "REF-1|" + fileId(file) + String(file.getSize()) + String(file.getLastModificationTime().toMilliseconds());
    std::vector<std::pair<File, double>> tracks;
    std::optional<long double> origin;
    for (auto &t : r.tracks) {
        auto f = s.trackRoot.getChildFile(t.sourceName());
        if (t.plan.hasProperty("timelineStart") && t.data.hasProperty("timeReference")) {
            if (f == file) return {-double(t.plan["timelineStart"]), 0, 0, true};
            origin = (long double)(juce::int64)t.data["timeReference"] / double(t.data["rate"]) -
                     double(t.plan["timelineStart"]);
        }
        if (t.parent.isEmpty() && t.enabled && !t.removed && f != file && !s.references.contains(t.name) &&
            types()[t.classification.type].name != "Mix") {
            double start = t.plan["timelineStart"];
            tracks.emplace_back(f, start);
            if (start) key += "|" + String(start, 12);
            key += "|" + fileId(f) + "|" + String(f.getSize()) + "|" +
                   String(f.getLastModificationTime().toMilliseconds());
        }
    }
    if (origin) {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (reader) {
            auto stamp = reader->metadataValues.getValue(juce::WavAudioFormat::bwavTimeReference, {});
            if (stamp.isNotEmpty()) return {double(*origin - (long double)stamp.getLargeIntValue() / reader->sampleRate), 0, 0, true};
        }
    }
    auto cache = prefs.cache.getChildFile("reference").getChildFile(fileId(s.source))
                     .getChildFile(juce::SHA256(key.toRawUTF8(), key.getNumBytesAsUTF8()).toHexString() + ".json");
    auto old = juce::JSON::parse(cache);
    if (old.hasProperty("offset"))
        return {(double)old["offset"], (int)old["agreed"], (int)old["tested"]};
    Signal sum;
    for (auto &[f, start] : tracks) {
        auto a = downmix(f, 4000, cancel);
        size_t offset = size_t(std::llround(start * 4000));
        if (offset + a.size() > sum.size())
            sum.resize(offset + a.size());
        for (size_t i = 0; i < a.size(); ++i)
            sum[offset + i] += a[i];
    }
    auto m = compareReference(sum, downmix(file, 4000, cancel), 4000);
    auto result = object();
    put(result, "offset", m.offset);
    put(result, "agreed", m.agreed);
    put(result, "tested", m.tested);
    saveJson(cache, result);
    return m;
}
Audio alignedReference(const File &f, int rate, size_t length, double offset) {
    double sr = 0;
    auto a = readAudio(f, sr);
    a = resample(a, sr, rate);
    auto samples = std::llround(offset * rate);
    for (auto &ch : a) {
        if (samples >= 0)
            ch.erase(ch.begin(), ch.begin() + std::min<size_t>(samples, ch.size()));
        else
            ch.insert(ch.begin(), std::min<size_t>(-samples, length), 0.);
        ch.resize(length);
    }
    return a;
}
int cuHunRowBreak(const std::vector<HunYinQiChannel> &channels) {
    int n = (int)channels.size(), best = n;
    if (n <= 10)
        return n;
    int first = n, last = -1;
    for (int i = 0; i < n; ++i)
        if (channels[i].family == "Drums and percussion") {
            first = std::min(first, i);
            last = i;
        }
    for (int i = 1; i < n; ++i)
        if ((i <= first || i > last) && channels[i - 1].family != channels[i].family &&
            std::abs(n - 2 * i) < std::abs(n - 2 * best))
            best = i;
    return best;
}
File renderedFolder(const Session &s, const var &state) {
    auto belongs = [&](const File &folder) {
        auto report = juce::JSON::parse(folder.getChildFile("Report/report.json"));
        auto alternative = report.getProperty("alternative", "Original").toString();
        return report["sessionId"].toString() == fileId(s.source) &&
               alternative == (s.alternative.isEmpty() ? String("Original") : s.alternative);
    };
    auto last = state["lastRenderFolder"].toString();
    if (File::isAbsolutePath(last)) {
        auto folder = File(last);
        if (belongs(folder)) return folder;
    }
    String dest = state["sessionOptions"]["render"]["destination"].toString();
    if (!File::isAbsolutePath(dest))
        return {};
    auto root = File(dest).getChildFile(renderTitle(s));
    return belongs(root) ? root : File{};
}
} // namespace qianzou
