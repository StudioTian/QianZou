#include "core/Ai.h"
#include "core/XiaoGuoQiChuanJie.h"
#include "core/HunYinQi.h"
#include "gui/OriginalPlayer.h"
#include "gui/ReviewModel.h"
#include "../tools/DrumFixture.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <iostream>
#include <memory>
#include <numbers>
#include <numeric>
#include <stdexcept>
#include <utility>
#include <vector>

using namespace qianzou;
namespace qianzou {
struct AuditionPlaybackTest {
    static void run(const std::function<void(bool, String)> &check) {
        for (bool beforeMatched : {true, false}) {
            double expected = beforeMatched ? .4 : .1;
            for (double blend : {0., .5, 1.})
                check(std::abs(auditionSample(.1, .4, blend, .25, beforeMatched) - expected) < 1.e-9,
                      "Listening level stays at the window's reference through the A/B crossfade");
        }
        OriginalPlayer player;
        player.useTimeline();
        player.select({}, 1.);
        player.setRange(.02, .06);
        player.seek(.02);
        player.prepareToPlay(64, 1000.);
        player.timelineRunning = true;
        juce::AudioBuffer<float> output(2, 64);
        auto block = [&](int count) { player.getNextAudioBlock({&output, 0, count}); };
        auto audio = std::make_shared<Audition>();
        audio->rate = 1000.;
        audio->after = {{std::vector<double>(100, .5)}};
        player.install(audio, true, false, true);
        block(55);
        check(player.playing() && std::abs(player.position() - .035) < .00001,
              "loop wraps within an audio callback");
        auto edited = std::make_shared<Audition>(*audio);
        edited->after.front().assign(100, -.5);
        player.install(edited, true, false, false);
        block(15);
        check(player.playing() && std::abs(player.position() - .05) < .00001 &&
                  output.getSample(0, 0) > 0 && output.getSample(0, 14) < -.45,
              "AFTER replacement crossfades while the cursor advances");
        block(32);
        check(!player.playing() && player.position() == .02 && output.getSample(0, 10) == 0.,
              "non-looping stretch stops at its end and returns to anchor");
    }
};
}
size_t peakLiveSampleBuffers(size_t frames, const std::function<void()> &);
int m10Tests(const File &root) {
    int n = 0;
    auto check = [&](bool yes, String what) {
        ++n;
        if (!yes)
            throw std::runtime_error(("M10: " + what).toStdString());
    };
    Settings prefs = Settings::load(root.getChildFile("M10 profile"));
    AuditionPlaybackTest::run(check);
    fixture::CloseDrums drum(prefs, root.getChildFile("Close drums"));
    auto r = review(drum.session, drum.analysis, {}, drum.state);
    auto kick = r.tracks.front();
    auto bleed = value(kick.plan["quLouYin"]);
    check(kick.name == "Kick.wav" && (bool)bleed["enabled"] && bleed["references"].size() == 1,
          "repeatable drum bleed proposed");
    auto inactive = review(drum.session, drum.analysis, {}, object());
    {
        auto t = inactive.tracks.front();
        check(double(drum.analysis["Snare.wav"]["firstNote"]) > .15 && double(drum.analysis["Snare.wav"]["firstNote"]) <= .25,
              "audition onset locates the first snare after leading silence");
        check(t.plan["scGuide"]["name"].toString() == "Snare.wav" && bool(value(t.plan["zaoYinMen"])["sc"]),
              "kick SC measured independently of session bleed reduction");
        t.plan = t.plan.clone();
        auto gate = value(t.plan["zaoYinMen"]);
        check(double(gate["range"]) == 0., "sidechain-only bleed proposes zero normal range");
        put(gate, "enabled", true);
        put(gate, "range", 0.);
        put(gate, "release", 40.);
        put(gate, "scRange", 18.);
        auto sc = prepareAudio(drum.session, t, drum.rate, prefs).audio;
        put(gate, "enabled", false);
        auto bypass = prepareAudio(drum.session, t, drum.rate, prefs).audio;
        auto energy = [&](const Audio &a, double time) {
            auto at = size_t(time * drum.rate);
            return std::inner_product(a[0].begin()+at, a[0].begin()+at+480, a[0].begin()+at, 0.);
        };
        check(energy(sc,.26) < energy(bypass,.26)*.45 && energy(sc,.01) > energy(bypass,.01)*.95,
              "zero normal range ducks the other drum while preserving the kick");
        put(gate, "enabled", true);
        put(gate, "sc", false);
        check(prepareAudio(drum.session, t, drum.rate, prefs).audio == bypass, "SC independent bypass");
        Audio both = drum.snare;
        for (size_t i = 0; i < both[0].size(); ++i) both[0][i] += .2 * drum.kick[0][i];
        auto nearSnare = both;
        applyDrumSidechain(nearSnare, drum.kick, drum.rate, .2, -65., 18., true, 50.);
        check(energy(nearSnare, .015) < .12 * energy(both, .015) &&
                  energy(nearSnare, .27) > .95 * energy(both, .27),
              "snare SC ducks kick pickup and leaves isolated snare hits open");
        auto span = ui::AuditionStretch::drag(1.5, 1.);
        check(span.start == 1 && span.end == 1.5 && !ui::AuditionStretch::drag(1.,1.02).selected(),
              "backward stretch and short-drag removal");
        span.click(.25, 2., {.1,.5,1.});
        check(span.start == .1 && span.end == .5, "outside click selects the part line to line");
        auto at = preview(drum.session, inactive, inactive.tracks.front(), prefs, .1, drum.rate, 1.2);
        auto full = preview(drum.session, inactive, inactive.tracks.front(), prefs, .1, drum.rate, 1.2, true);
        check(at.start == 1.2 && at.after.front().size() == 4800 && full.start == 0. &&
                  std::equal(at.after.front().begin(), at.after.front().end(), full.after.front().begin()+57600),
              "requested listening position matches the seekable AFTER buffer");
        Audition first;
        AuditionStream stream{[] { return 1.2; }, [&](Audition part) { first = std::move(part); }};
        auto remainder = preview(drum.session, inactive, inactive.tracks.front(), prefs, .1, drum.rate,
                                 0., true, {}, &stream);
        check(first.start == at.start && first.after == at.after && remainder.after == full.after,
              "first published audio follows the live cursor and matches the complete render");
        RenderOptions o;
        o.onlyChanged = false;
        o.destination = root.getChildFile("SC jobs");
        auto hashes = [&] {
            auto folder = renderSession(drum.session, inactive, prefs, o).folder;
            StringArray result;
            for (const auto &mic : inactive.tracks)
                result.add(juce::SHA256(folder.getChildFile("Audio/" + mic.output + ".wav")).toHexString());
            return result;
        };
        auto parallel = hashes();
        o.forceSerial = true;
        check(hashes() == parallel, "SC-dependent drum renders match forced serial byte for byte");
    }
    check(!enabled(inactive.tracks.front().plan["quLouYin"]) && !enabled(r.tracks.back().plan["quLouYin"]),
          "session opt-in and clean mic");
    auto x = drum.kick;
    for (size_t i = 0; i < x[0].size(); ++i)
        x[0][i] += drum.spill[0][i];
    auto dry = x;
    applyQuLouYin(x, Audio(1, std::vector<double>(x[0].size())), 100);
    check(x == dry, "silent reference is bit-identical");
    applyQuLouYin(x, drum.spill, 85.);
    double b = 0, a = 0, peak = 0, originalPeak = 0;
    for (size_t i = 0; i < x[0].size(); ++i) {
        if (drum.spill[0][i] != 0) {
            b += dry[0][i] * dry[0][i];
            a += x[0][i] * x[0][i];
        }
        if (drum.kick[0][i] != 0) {
            peak = std::max(peak, std::abs(x[0][i]));
            originalPeak = std::max(originalPeak, std::abs(dry[0][i]));
        }
    }
    check(powerDb(a / b) < -6, "spill reduction " + String(powerDb(a / b), 2) + " dB");
    check(std::abs(powerDb(peak * peak / (originalPeak * originalPeak))) < 1., "transient unchanged");
    auto overlap = drum.kick, simultaneous = drum.spill;
    std::rotate(simultaneous[0].begin(), simultaneous[0].begin() + fixture::CloseDrums::rate / 4,
                simultaneous[0].end());
    for (size_t i = 0; i < overlap[0].size(); ++i)
        overlap[0][i] += simultaneous[0][i];
    applyQuLouYin(overlap, simultaneous, 85.);
    double residual = 0., spillEnergy = 0., hitProjection = 0., hitEnergy = 0.;
    for (size_t i = 0; i < overlap[0].size(); ++i) {
        residual += (overlap[0][i] - drum.kick[0][i]) * simultaneous[0][i];
        spillEnergy += simultaneous[0][i] * simultaneous[0][i];
        hitProjection += overlap[0][i] * drum.kick[0][i];
        hitEnergy += drum.kick[0][i] * drum.kick[0][i];
    }
    check(powerDb(std::pow(residual / spillEnergy, 2)) < -6 &&
              std::abs(powerDb(std::pow(hitProjection / hitEnergy, 2))) < 1.,
          "simultaneous hits retain target while reducing the reference");
    auto pair = kick;
    pair.plan = object();
    put(pair.plan, "quLouYin", kick.plan["quLouYin"]);
    auto right = pair.plan.clone();
    put(pair.plan, "joinTrack", kick.name);
    put(pair.plan, "joinPlan", right);
    auto joined = prepareAudio(drum.session, pair, fixture::CloseDrums::rate, prefs).audio;
    check(joined.size() == 2 && joined[0] == joined[1],
          "both channels of the stereo pair follow their microphone's bleed reduction plan");
    auto peakForGuides = [&](int count) {
        auto multiple = pair;
        multiple.plan = right.clone();
        auto controls = value(multiple.plan["quLouYin"]);
        auto guide = controls["references"][0].clone();
        put(guide, "spill", double(guide["spill"]) / std::sqrt(count));
        juce::Array<var> guides;
        guides.insertMultiple(0, guide, count);
        put(controls, "references", guides);
        Audio reduced;
        auto live = peakLiveSampleBuffers(drum.snare.front().size(), [&] {
            reduced = prepareAudio(drum.session, multiple, fixture::CloseDrums::rate, prefs).audio;
        });
        double guideError = 0;
        for (size_t i = 0; i < joined[0].size(); ++i)
            guideError = std::max(guideError, std::abs(joined[0][i] - reduced.at(0).at(i)));
        check(guideError < 1.e-10, "multiple spill guides preserve summed spectral power");
        return live;
    };
    auto peak2 = peakForGuides(2);
    auto peak8 = peakForGuides(8);
    check(peak2 > 0 && peak8 == peak2,
          "multi-guide storage grew with guide count: 2 guides=" + String(peak2) + ", 8 guides=" + String(peak8));
    auto copyState = drum.state.clone();
    auto copyId = addCopy(copyState, r, kick, false, false);
    auto options = copyState["sessionOptions"];
    put(options, "quLouYin", false);
    auto copies = review(drum.session, drum.analysis, {}, copyState);
    auto copy =
        std::find_if(copies.tracks.begin(), copies.tracks.end(), [&](auto &t) { return t.name == copyId; });
    check(copy != copies.tracks.end() && !enabled(copy->plan["quLouYin"]),
          "session bypass also bypasses a saved copy");
    auto slot = baoHeQiSlot();
    auto low = slot["A"];
    put(low, "drive", 0.);
    int sr = fixture::CloseDrums::rate;
    Audio sine(1, std::vector<double>(sr));
    for (int i = 0; i < sr; ++i)
        sine[0][i] = .16 * std::sin(2 * std::numbers::pi * 300 * i / sr);
    auto quiet = sine;
    applyBaoHeQi(quiet, sr, slot);
    auto harmonic = [&](const Audio &y, int hz) {
        double cs = 0, sn = 0;
        for (int i = sr / 4; i < 3 * sr / 4; ++i) {
            double phase = 2 * std::numbers::pi * hz * i / sr;
            cs += y[0][i] * std::cos(phase);
            sn += y[0][i] * std::sin(phase);
        }
        return cs * cs + sn * sn;
    };
    put(low, "drive", 20.);
    auto loud = sine;
    applyBaoHeQi(loud, sr, slot);
    check(harmonic(loud, 900) / harmonic(loud, 300) > 10 * harmonic(quiet, 900) / harmonic(quiet, 300),
          "third harmonic rises with drive");
    put(low, "mix", 0.);
    auto null = sine;
    applyBaoHeQi(null, sr, slot);
    check(null == sine, "zero mix null");
    put(low, "mix", 100.);
    put(slot, "bank", "B");
    auto second = slot["B"];
    put(second, "character", "Firm");
    auto matched = sine;
    applyBaoHeQi(matched, sr, slot);
    check(std::abs(measure(loud, sr).integrated - measure(matched, sr).integrated) < .5, "A/B integrated match");
    double blend = 0., worst = 0.;
    for (int i = 0; i < sr / 20; ++i) {
        auto next = auditionBlend(blend, i < sr / 40, sr);
        worst = std::max(worst, std::abs((next - blend) * (loud[0][i] - matched[0][i])));
        blend = next;
    }
    check(worst < .005 && blend == 0., "A/B switch discontinuity below -46 dBFS");
    auto chain = xiaoGuoQiChuanJieDefaults();
    put(chain, "enabled", true);
    put(chain, "plugins", juce::Array<var>{slot});
    check(storeXiaoGuoQiChuanJie(prefs, "Parallel sat", chain) &&
              juce::JSON::toString(chain) == juce::JSON::toString(readXiaoGuoQiChuanJie(prefs, "Parallel sat")),
          "both banks and selector persist");
    auto entry = object();
    put(entry, "xiaoGuoQiChuanJie", chain);
    put(drum.state, kick.name, entry);
    r = review(drum.session, drum.analysis, {}, drum.state);
    kick = r.tracks.front();
    auto hear = preview(drum.session, r, kick, prefs, 12, sr);
    auto stems = renderMixGroup(drum.session, r, kick, prefs, sr, {});
    check(stems.size() == 1 && stems.front().after == hear.after, "Bleed reduction and Saturation preview equals Mixer");
    RenderOptions render;
    render.destination = root.getChildFile("Drum render");
    render.rate = sr;
    render.bits = 32;
    render.quChuJingYinMode = "Audio";
    render.reaper = render.dawProject = render.drumMidi = false;
    auto folder = renderSession(drum.session, r, prefs, render).folder;
    double rate = 0;
    auto wav = readAudio(folder.getChildFile("Audio/" + kick.output + ".wav"), rate);
    check(wav.size() == hear.after.size() && wav[0].size() == hear.after[0].size(), "render length");
    double delta = 0.;
    for (size_t i = 0; i < wav[0].size(); ++i)
        delta = std::max(delta, std::abs(wav[0][i] - hear.after[0][i]));
    check(delta < 1e-6, "render matches preview at float precision");
    using namespace ai;
    Config config;
    String error, key = "private-test-token-123";
    auto facts = ai::facts(r, drum.session, drum.state, {}, Task::command);
    check(!build(config, Task::command, facts, "edit", error) && error == "AI is disabled",
          "no request built when disabled");
    config.enabled = true;
    {
        auto review = r;
        auto &t = review.tracks.front();
        t.data = t.data.clone();
        t.plan = t.plan.clone();
        put(t.data, "rms", -19.970921556479126);
        put(t.data, "activity", 87.6789);
        put(t.data, "correlation", 0.312345);
        put(t.data, "octaves", juce::Array<var>{-33.4567, -62.1234});
        auto zaoYinMen = value(t.plan["zaoYinMen"]);
        put(zaoYinMen, "threshold", -40.1748);
        put(zaoYinMen, "hold", 35.8765);
        auto context = ai::facts(review, drum.session, drum.state, {t.name}, Task::command);
        auto req = build(config, Task::command, context, "Compare these levels", error);
        check(req.has_value(), "build precision fixture");
        auto payload = juce::JSON::fromString(req->body)["messages"][0]["content"].toString();
        auto row = juce::JSON::fromString(payload)["facts"]["tracks"][0];
        auto levels = row["measurements"], settings = row["settings"];
        check((double)levels["rms"] == -20.0 && (double)levels["activity"] == 87.7 &&
              (double)levels["correlation"] == .31 && (double)settings["zaoYinMen.threshold"] == -40.2 &&
              (int)settings["zaoYinMen.hold"] == 36 && settings["zaoYinMen.enabled"].isBool(),
              "wire measurements and settings use their display precision and JSON types");
        check(!payload.contains("19.9709") && !payload.contains("40.1748") &&
              !payload.contains("0.3100") && !payload.contains("40.2000"),
              "wire JSON contains no hidden fractional digits");
        check(ungrounded("RMS -20.0 dB, activity 87.7%, correlation 0.31 and 35.8765 ms", context) ==
                  StringArray{"35.8765"}, "ground drafts against the numbers sent");
        auto pairFacts = ai::facts(review, drum.session, drum.state, {}, Task::pair);
        auto pairLevels = pairFacts["tracks"][0]["measurements"];
        check((double)pairLevels["octaves"][0] == -33.5 && (double)pairLevels["octaves"][1] == -62.1 &&
              pairLevels["pcmHash"] == t.data["pcmHash"] && (double)t.data["rms"] == -19.970921556479126,
              "round octave levels while preserving fingerprints and original analysis");
    }
    for (auto p : {Provider::anthropic, Provider::openai, Provider::gemini}) {
        config.provider = p;
        config.model = p == Provider::anthropic ? "claude-opus-5-5" : "test-model";
        auto req = build(config, Task::command, facts, "edit", error);
        check(req.has_value(), "provider builds");
        auto body = juce::JSON::fromString(req->body);
        check(!req->body.contains(key) && !req->body.contains("waveMin") && !req->body.contains("signature") &&
                  !req->body.contains(prefs.home.getFullPathName()),
              "payload excludes key, audio and paths");
        if (p == Provider::anthropic)
            check(body["output_config"]["format"]["type"].toString() == "json_schema" &&
                      body["output_config"]["effort"].toString() == "low" && (int)body["max_tokens"] == 4000 &&
                      !body.hasProperty("thinking") && !body.hasProperty("temperature") &&
                      !body.hasProperty("top_k") && !body.hasProperty("top_p") &&
                      req->endpoint.endsWith("/v1/messages"),
                  "Anthropic wire contract");
        if (p == Provider::openai)
            check(body["response_format"]["type"].toString() == "json_schema" && body["messages"].size() == 2,
                  "OpenAI JSON schema");
        if (p == Provider::gemini)
            check(body["generationConfig"]["responseMimeType"].toString() == "application/json" &&
                      req->endpoint.endsWith("test-model:generateContent"),
                  "Gemini JSON mode");
        int calls = 0;
        auto fake = [&](const Request &outbound, const String &headers) {
            ++calls;
            check(headers.contains(key) && outbound.body == req->body,
                  "authorization separate from exact preview");
            if (p == Provider::anthropic)
                check(headers.contains("anthropic-version: 2026-10-21") && headers.contains("x-api-key: "),
                      "Anthropic headers");
            if (p == Provider::openai)
                check(headers.contains("Authorization: Bearer "), "OpenAI header");
            if (p == Provider::gemini)
                check(headers.contains("x-goog-api-key: "), "Gemini header");
            String result =
                p == Provider::anthropic
                    ? R"({"stop_reason":"end_turn","content":[{"type":"text","text":"{\"operations\":[]}"}]})"
                : p == Provider::openai
                    ? R"({"choices":[{"finish_reason":"stop","message":{"content":"{\"operations\":[]}"}}]})"
                    : R"({"candidates":[{"finishReason":"STOP","content":{"parts":[{"text":"{\"operations\":[]}"}]}}]})";
            return Reply{200, result};
        };
        check(send(config, *req, key, false, fake).error.isNotEmpty() && calls == 0, "consent required");
        auto rerouted = *req;
        rerouted.endpoint = "https://invalid.example/";
        check(send(config, rerouted, key, true, fake).error.isNotEmpty() && calls == 0,
              "credentials bound to the chosen provider");
        auto leaked = build(config, Task::command, facts, key, error);
        check(leaked && send(config, *leaked, key, true, fake).error.isNotEmpty() && calls == 0,
              "user-supplied credential excluded from payload");
        check(send(config, *req, key, true, fake).data["operations"].isArray() && calls == 1, "valid response");
        for (int status : {0, 401, 429, 500, 200}) {
            auto reply =
                send(config, *req, key, true, [&](auto &, auto &) { return Reply{status, key + " malformed"}; });
            check(reply.error.isNotEmpty() && !reply.error.contains(key) && reply.data.isVoid(),
                  "sanitised failure");
        }
        if (p == Provider::anthropic)
            for (auto stop : {"refusal", "max_tokens"}) {
                auto reply = send(config, *req, key, true, [&](auto &, auto &) {
                    return Reply{200, "{\"stop_reason\":\"" + String(stop) + "\"}"};
                });
                check(reply.error == (String(stop) == "refusal" ? "Provider declined this request"
                                                                : "Provider output limit reached"),
                      "stop reason");
            }
        if (p != Provider::anthropic) {
            config.model.clear();
            check(!build(config, Task::track, facts, {}, error), "model required");
        }
    }
    config.provider = Provider::anthropic;
    config.model = "claude-opus-5-5";
    auto withNotes = drum.state.clone(), notes = object();
    put(notes, "message", "Studio memo");
    put(withNotes, "notes", notes);
    for (auto task : {Task::track, Task::pair, Task::summary, Task::email}) {
        StringArray names;
        if (task == Task::track)
            names.add(kick.name);
        auto context = ai::facts(r, drum.session, withNotes, names, task);
        check(!context.hasProperty("notes") && !context["tracks"][0].hasProperty("settings"),
              "task-specific privacy scope");
        check(context["tracks"].size() == (task == Task::track ? 1 : 2) &&
                  context["tracks"][0]["measurements"].hasProperty("pcmHash") == (task == Task::pair),
              "limited selection and pair fingerprints");
        auto req = build(config, task, context, "", error);
        auto response = [&](const String &content) {
            return send(config, *req, key, true, [&](auto &, auto &) {
                auto p = object(), e = object();
                put(p, "type", "text");
                put(p, "text", content);
                put(e, "stop_reason", "end_turn");
                put(e, "content", juce::Array<var>{p});
                return Reply{200, juce::JSON::toString(e, true)};
            });
        };
        auto reply = response(task == Task::pair
                                  ? R"({"same_source":false,"confidence":0.73,"reason":"Different attacks."})"
                                  : R"({"text":"Review the snare."})");
        check(reply.error.isEmpty() && (task == Task::pair ? reply.data["reason"] : reply.data["text"]).isString(),
              "read-only or editable text result");
        check(response(task == Task::pair ? R"({"same_source":"true","confidence":15,"reason":"Guess"})"
                                          : R"({"text":42})")
                  .error.isNotEmpty(),
              "invalid advice or text rejected");
    }
    auto proposals = juce::JSON::fromString(
        R"({"operations":[{"track":"Kick.wav","parameter":"hpf.hz","value":4000},{"track":"Snare.wav","parameter":"zaoYinMen.range","value":10},{"track":"Kick.wav","parameter":"other","value":4},{"track":"Gone","parameter":"hpf.hz","value":30}]})");
    auto changes = validate(proposals, r);
    check(changes.size() == 4 && changes[0].value == 1200 && !changes[2].valid && !changes[3].valid,
          "clamp and drop with reasons");
    check(changes[0].label == "HPF" && changes[0].unit == " Hz" &&
              changes[0].current == (double)value(kick.plan["hpf"])["hz"] &&
              changes[0].reason == "Clamped to range" && changes[1].label == "Gate range" &&
              changes[1].unit == " dB" && changes[1].current == (double)value(r.tracks.back().plan["zaoYinMen"])["range"],
          "confirmation carries the effective setting and units for each track");
    changes[1].checked = false;
    auto base = object(), next = applyChecked(base, r, changes);
    check((int)next["Kick.wav"]["hpf"]["hz"] == 1200 && !next.hasProperty("Snare.wav"),
          "only checked entries applied");
    changes[1].checked = true;
    next = applyChecked(base, r, changes);
    EditHistory history;
    history.record(base, next);
    int calls = 0;
    check(history.undo([&](auto &expected, auto &restored) {
        ++calls;
        return expected.hasProperty("Snare.wav") && !restored.hasProperty("Kick.wav") &&
               !restored.hasProperty("Snare.wav");
    }) && history.empty() &&
              calls == 1,
          "single undo for the batch");
    auto grounded = juce::JSON::fromString(R"({"rms":-18.5,"tracks":2})");
    SessionKeys temporary;
    temporary.store(Provider::openai, key);
    check(temporary.read(Provider::openai) == key && temporary.read(Provider::gemini).isEmpty()
          && SessionKeys{}.read(Provider::openai).isEmpty(), "in-memory keys isolated by provider and session");
    temporary.store(Provider::openai, {});
    check(temporary.read(Provider::openai).isEmpty(), "clear session-only key");
    if (sessionOnlyKeys())
        check(storeKey(Provider::openai, key) && readKey(Provider::openai) == key && storeKey(Provider::openai, {}),
              "session-only backend stores and clears keys");
    check(ungrounded("2 tracks, -18.5 dB and 57 Hz", grounded) == StringArray{"57"}, "numbers grounded in facts");
    check(savePreferences(prefs, config) && !prefs.home.getChildFile("ai.json").loadFileAsString().contains(key),
          "profile contains no credential");
    std::cout << "Bleed reduction, Saturation and offline AI: " << n << " checks passed; spill " << powerDb(a / b)
              << " dB, transient " << powerDb(peak * peak / (originalPeak * originalPeak)) << " dB\n";
    return n;
}
