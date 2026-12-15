#include "gui/Workbench.h"
#include "TestDiagnostics.h"
#include "core/RenderMedia.h"
#include "core/HunYinQiReaders.h"
#include "core/XiaoGuoQiChuanJie.h"
#include "gui/HunYinQiPanel.h"
#include "../tools/SnapshotSession.h"
#include "../tools/StressTiming.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <new>
#include <sstream>
#include <vector>
#if JUCE_MAC || JUCE_LINUX
#include <sys/mman.h>
#endif
#if JUCE_WINDOWS
#include <malloc.h>
#else
#include <sys/resource.h>
#endif

namespace {
thread_local unsigned *callbackAllocations = nullptr;
struct SampleBuffers {
    size_t bytes;
    std::array<void *, 32> live{};
    size_t count = 0, peak = 0;
};
thread_local SampleBuffers *sampleBuffers = nullptr;
void testFree(void *p, [[maybe_unused]] bool aligned = false) noexcept {
    if (auto *b = sampleBuffers) {
        auto end = b->live.begin() + b->count;
        auto it = std::find(b->live.begin(), end, p);
        if (it != end) *it = b->live[--b->count];
    }
#if JUCE_WINDOWS
    if (aligned) {
        _aligned_free(p);
        return;
    }
#endif
    std::free(p);
}
void *testAllocate(std::size_t size, std::size_t alignment = 0) noexcept {
    if (callbackAllocations) ++*callbackAllocations;
    auto bytes = std::max<size_t>(1, size);
    void *p = nullptr;
    if (alignment == 0) {
        p = std::malloc(bytes);
    } else {
#if JUCE_WINDOWS
        p = _aligned_malloc(bytes, alignment);
#else
        if (posix_memalign(&p, std::max(alignment, sizeof(void *)), bytes) != 0) return nullptr;
#endif
    }
    // MSVC adds alignment padding to large allocations on x86 and x64.
    if (p && sampleBuffers && size >= sampleBuffers->bytes && size - sampleBuffers->bytes <= 64) {
        auto &b = *sampleBuffers;
        if (b.count == b.live.size()) {
            testFree(p, alignment != 0);
            return nullptr;
        }
        b.live[b.count++] = p;
        b.peak = std::max(b.count, b.peak);
    }
    return p;
}
void *requireAllocation(void *p) {
    if (!p) throw std::bad_alloc{};
    return p;
}
}
size_t peakLiveSampleBuffers(size_t frames, const std::function<void()> &run) {
    SampleBuffers buffers{frames * sizeof(double)};
    juce::ScopedValueSetter scope(sampleBuffers, &buffers);
    run();
    return buffers.peak;
}
void *operator new(std::size_t size) { return requireAllocation(testAllocate(size)); }
void *operator new[](std::size_t size) { return requireAllocation(testAllocate(size)); }
void *operator new(std::size_t size, const std::nothrow_t &) noexcept { return testAllocate(size); }
void *operator new[](std::size_t size, const std::nothrow_t &) noexcept { return testAllocate(size); }
void operator delete(void *p) noexcept { testFree(p); }
void operator delete[](void *p) noexcept { testFree(p); }
void operator delete(void *p, std::size_t) noexcept { testFree(p); }
void operator delete[](void *p, std::size_t) noexcept { testFree(p); }
void operator delete(void *p, const std::nothrow_t &) noexcept { testFree(p); }
void operator delete[](void *p, const std::nothrow_t &) noexcept { testFree(p); }

void *operator new(std::size_t size, std::align_val_t alignment) {
    return requireAllocation(testAllocate(size, size_t(alignment)));
}
void *operator new[](std::size_t size, std::align_val_t alignment) {
    return requireAllocation(testAllocate(size, size_t(alignment)));
}
void *operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept {
    return testAllocate(size, size_t(alignment));
}
void *operator new[](std::size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept {
    return testAllocate(size, size_t(alignment));
}
void operator delete(void *p, std::align_val_t) noexcept { testFree(p, true); }
void operator delete[](void *p, std::align_val_t) noexcept { testFree(p, true); }
void operator delete(void *p, std::size_t, std::align_val_t) noexcept { testFree(p, true); }
void operator delete[](void *p, std::size_t, std::align_val_t) noexcept { testFree(p, true); }
void operator delete(void *p, std::align_val_t, const std::nothrow_t &) noexcept { testFree(p, true); }
void operator delete[](void *p, std::align_val_t, const std::nothrow_t &) noexcept { testFree(p, true); }

namespace qianzou::ui {
namespace {
using fixture::require;
juce::Thread::Priority currentPriority() {
    struct Access : juce::Thread { using Thread::getPriority; };
    auto readPriority = &Access::getPriority;
    return (juce::Thread::getCurrentThread()->*readPriority)();
}
struct TinySession {
    Session session;
    Review review;
    Settings prefs;
    std::map<String, var> data;
    var state = object();
    TinySession(const File &root, int count, int frames = 8192) : prefs(Settings::load(root.getChildFile("profile"))) {
        session.source = session.trackRoot = root.getChildFile("tracks");
        require(session.source.createDirectory().wasOk(), "fixture directory");
        for (int i = 0; i < count; ++i) {
            auto name = "Lane " + String(i) + ".wav";
            auto file = session.source.getChildFile(name);
            std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
            juce::WavAudioFormat format;
            auto writer = format.createWriterFor(
                stream,
                juce::AudioFormatWriterOptions{}.withSampleRate(16000).withNumChannels(1).withBitsPerSample(24));
            require(writer != nullptr, "fixture writer");
            juce::AudioBuffer<float> audio(1, frames);
            for (int j = 0; j < audio.getNumSamples(); ++j)
                audio.setSample(0, j, float(.1 * std::cos((i + 1) * j * .01)));
            require(writer->writeFromAudioSampleBuffer(audio, 0, frames), "fixture write");
            writer.reset();
            auto m = object();
            put(m, "rate", 16000);
            put(m, "samples", frames);
            put(m, "channels", 1);
            put(m, "rms", -20.);
            put(m, "pcmHash", juce::SHA256(file).toHexString());
            put(m, "size", file.getSize());
            put(m, "mtime", file.getLastModificationTime().toMilliseconds());
            data[name] = m;
            session.tracks.add(name);
            auto entry = object();
            put(entry, "enabled", true);
            put(entry, "hunYinQi", true);
            put(state, name, entry);
        }
        review = qianzou::review(session, data, {}, state);
    }
};
void highPass(Track &track) {
    track.plan = track.plan.clone();
    auto op = value(track.plan["hpf"]);
    put(op, "enabled", true);
    put(op, "phase", "Min");
    put(op, "hz", 1200.);
}
struct LowerFileLimit {
#if !JUCE_WINDOWS
    rlimit saved{};
    LowerFileLimit() {
        require(!getrlimit(RLIMIT_NOFILE, &saved), "read fd limit");
        auto limit = saved;
        limit.rlim_cur = std::min<rlim_t>(32, limit.rlim_cur);
        require(!setrlimit(RLIMIT_NOFILE, &limit), "lower fd limit");
    }
    ~LowerFileLimit() { setrlimit(RLIMIT_NOFILE, &saved); }
#endif
};
juce::int64 bytes(const File &dir) {
    juce::int64 sum = 0;
    for (auto &f : dir.findChildFiles(File::findFiles, true))
        sum += f.getSize();
    return sum;
}
}

class SnapshotCapture {
  public:
    static void publicationLock(TinySession &s, Style &style) {
        HunYinQiPanel panel({style, s.session, s.review, s.prefs, s.state});
        panel.stopTimer();
        panel.needsProposal = false;
        panel.launched = panel.generation;
        std::promise<void> locked, finished;
        auto held = locked.get_future();
        auto worker = std::async(std::launch::async, [&] {
            std::lock_guard guard(panel.jobs->updatesMutex);
            locked.set_value();
            return finished.get_future().wait_for(std::chrono::seconds(3)) == std::future_status::ready;
        });
        held.get();
        auto start = juce::Time::getMillisecondCounterHiRes();
        panel.timerCallback();
        finished.set_value();
        auto independent = worker.get();
        if (!independent)
            std::cerr << "Mixer timer waited " << juce::Time::getMillisecondCounterHiRes() - start
                      << " ms for the publisher\n";
        require(independent, "the message thread waited for a worker-held publication lock");
    }
    static void supersededPublication() {
        HunYinQiPanel::Jobs jobs;
        jobs.generation = 2;
        std::promise<void> retiring, resume;
        auto started = retiring.get_future();
        jobs.publish(2, {new HunYinQiSection, [&, gate = resume.get_future().share()](auto *section) {
                             retiring.set_value();
                             gate.wait_for(std::chrono::seconds(3));
                             delete section;
                         }});
        auto latest = std::make_shared<HunYinQiSection>();
        auto worker = std::async(std::launch::async, [&] { jobs.publish(2, latest); });
        auto held = started.wait_for(std::chrono::seconds(3)) == std::future_status::ready;
        std::shared_ptr<const HunYinQiSection> received;
        auto available = jobs.take(2, received);
        resume.set_value();
        worker.get();
        require(held && available && received == latest, "retiring the old snapshot hid the new one");
        jobs.publish(2, latest);
        jobs.publish(1, std::make_shared<HunYinQiSection>());
        require(!jobs.take(1, received) && jobs.take(2, received) && received == latest && !jobs.take(2, received),
                "a superseded generation replaced or replayed a valid snapshot");
    }
    static void partialPublications(TinySession &s, Style &style) {
        HunYinQiPanel panel({style, s.session, s.review, s.prefs, s.state});
        panel.stopTimer();
        panel.needsProposal = false;
        panel.launched = panel.generation;
        auto first = std::make_shared<HunYinQiSection>();
        first->preparingAfter = true;
        first->rate = 48000;
        first->ready = 1024;
        first->stretch = {0., double(first->ready) / first->rate};
        auto id = panel.desk.channels.front().id;
        first->pages = MixerPages::stream(1024, first->ready, [id](size_t, size_t n) {
            auto b = std::make_shared<HunYinQiBlock>();
            b->frames = n;
            b->stems.push_back({id, Audio(1, std::vector<double>(n, .1)), {}, {}});
            return b;
        });
        first->blocks = {first->pages->firstBlock()};
        auto post = [&](auto sec) {
            panel.jobs->publish(panel.launched, std::move(sec));
            panel.timerCallback();
        };
        post(first);
        auto scene = panel.player.newest;
        require(scene != nullptr, "first playable snapshot did not install a scene");
        auto progress = std::make_shared<HunYinQiSection>(*first);
        progress->processed.insert(id);
        post(progress);
        require(panel.section == progress && panel.player.newest == scene,
                "an AFTER progress notification rebuilt the playback scene");
        panel.monitor.after = false;
        panel.sync(false);
        auto routing = panel.player.newest->routing;
        panel.player.prepareToPlay(512, first->rate);
        panel.player.seek(0);
        panel.player.running = true;
        juce::AudioBuffer<float> bus(2, 512);
        panel.player.getNextAudioBlock({&bus, 0, 512});
        auto dry = bus.getSample(0, 511);
        auto matched = std::make_shared<HunYinQiSection>(*progress);
        matched->matches[id] = 2.;
        matched->matchesByRoute = {2.};
        post(matched);
        panel.player.getNextAudioBlock({&bus, 0, 512});
        require(panel.player.newest->routing == routing && dry > 0 && bus.getSample(0, 511) == 2 * dry,
                "a progress notification changed routing or lost BEFORE gain matching");
    }
    static void strips(TinySession &s, Style &style, bool meters = false) {
        auto r = s.review;
        while (r.tracks.size() < 500) {
            auto t = r.tracks.front();
            t.name = "Strip " + String((int)r.tracks.size());
            r.tracks.push_back(std::move(t));
        }
        auto panel = std::make_unique<HunYinQiPanel>(EditorContext{style, s.session, r, s.prefs, s.state});
        panel->setSize(1150, 720);
        if (meters) {
            auto sec = std::make_shared<HunYinQiSection>();
            sec->rate = 16000;
            auto b = std::make_shared<HunYinQiBlock>();
            sec->blocks = {b};
            for (auto &c : panel->desk.channels)
                b->stems.push_back({c.id, {}, {}, {}});
            panel->player.update(sec, panel->desk, -3, {});
            panel->player.tick(.04, 300);
            require(panel->player.bars.size() < 32, "timer publishes offscreen channel meters");
            return;
        }
        require(panel->strips.size() < 32, "500 channels created more strips than fit in the viewport");
        panel->timerCallback();
    }
    static void scaling(TinySession &s) {
        auto cost = [&](int n) {
            HunYinQiDesk desk(s.review, {});
            desk.channels.clear();
            auto sec = std::make_shared<HunYinQiSection>();
            sec->rate = 48000;
            auto block = std::make_shared<HunYinQiBlock>();
            sec->blocks = {block};
            for (int i = 0; i < n; ++i) {
                auto &channel = desk.channels.emplace_back();
                channel.id = "Microphone " + String(i);
                block->stems.push_back({channel.id, {}, {}, {}});
            }
            std::reverse(block->stems.begin(), block->stems.end());
            auto player = std::make_unique<HunYinQiPlayer>();
            player->update(sec, desk, -3, {});
            std::array<double, 5> measurements{};
            for (auto &ms : measurements) {
                auto now = juce::Time::getMillisecondCounterHiRes();
                for (int j = 0; j < 3; ++j)
                    player->update(sec, desk, -3, {});
                ms = juce::Time::getMillisecondCounterHiRes() - now;
            }
            std::sort(measurements.begin(), measurements.end());
            return measurements[2];
        };
        double small = cost(256), large = cost(1024);
        require(large < small * 10., "4x routes required over 10x scene update time");
    }
    static void warningsAndSave(TinySession &s, Style &style) {
        auto path = stateFile(s.prefs, s.session);
        auto expected = s.state.clone();
        auto id = s.session.tracks[0];
        {
            Workbench w(style, s.prefs);
            w.opened.session = s.session;
            w.opened.data = s.data;
            w.opened.state = s.state.clone();
            w.opened.result = s.review;
            w.analysed = true;
            auto *warning = warningOf(*w.track(id), "Bleed/Noise");
            require(warning, "missing fixture warning");
            WarningRow row{id, {}, *warning};
            w.toggleWarning(row, true);
            require(warningOf(*w.track(id), "Bleed/Noise")->checked, "stale warning checkbox");
            auto e = expected.getProperty(id, {});
            put(e, "fix_Bleed/Noise", true);
            for (int j = 0; j < 12; ++j) {
                w.changeSwitch(id, number, j % 2 == 0);
                require(w.track(id)->enabled == (j % 2 == 0), "stale include checkbox during burst");
            }
            put(e, "enabled", false);
            w.save(id, {{"hidden", true}});
            put(e, "hidden", true);
            require(w.track(id)->hidden, "hidden track visible after click");
            require(!w.planning.valid(), "replan burst started before debounce expired");
            auto base = w.opened.state.clone();
            auto edited = base.clone();
            auto conflict = edited.getProperty(id, {});
            put(conflict, "handName", "First edit");
            w.save(id, {{"handName", "Second edit"}});
            require(!w.commitDraft(base, edited), "conflicting editor decision was overwritten");
            put(e, "handName", "Second edit");
        }
        auto want = path.getSiblingFile("expected-state.json");
        require(saveState(want, expected) && want.hasIdenticalContentTo(path),
                "saved changes differ from legacy state");
    }
    static void coalescing(TinySession &s, Style &style) {
        Workbench w(style, s.prefs);
        w.opened.session = s.session;
        w.opened.data = s.data;
        w.opened.result = s.review;
        w.opened.state = s.state.clone();
        w.analysed = true;
        auto id = s.session.tracks[0];
        for (int i = 0; i < 12; ++i)
            w.changeSwitch(id, hunYinQi, (i & 1) != 0);
        require(!w.planning.valid() && w.replanPending, "one replan launched for the first click in a burst");
        auto deadline = juce::Time::getMillisecondCounterHiRes() + 20000;
        do {
            w.pollProcessing();
            if (!w.planning.valid() && !w.replanPending) break;
            juce::Thread::sleep(2);
        } while (juce::Time::getMillisecondCounterHiRes() < deadline);
        require(!w.planning.valid() && !w.replanPending && w.planningRevision == w.revision &&
                    w.track(id)->hunYinQi,
                "last edit failed to reconcile");
    }
    static void controls(TinySession &s, Style &style) {
        Workbench w(style, s.prefs);
        w.opened.session = s.session;
        w.opened.data = s.data;
        w.opened.state = s.state.clone();
        w.opened.result = s.review;
        w.analysed = true;
        auto id = s.session.tracks[0];
        w.changeSwitch(id, hunYinQi, false);
        require(!w.track(id)->hunYinQi, "Mixer switch still shows its old value");
        auto change = object();
        put(change, "enabled", false);
        w.editOperation(id, "hpf", change);
        require(!enabled(w.track(id)->plan["hpf"]), "HPF switch still shows its old value");
        w.save(id, {{"removed", true}});
        require(w.track(id)->removed, "removed row is still visible");
        require(!w.planning.valid(), "burst started a replan inside the edit handler");
    }
    static void mixerControls(TinySession &s, Style &style) {
        auto panel = std::make_unique<HunYinQiPanel>(EditorContext{style, s.session, s.review, s.prefs, s.state});
        auto &t = panel->review.tracks.front();
        auto controls = value(t.plan["hpf"]).clone();
        bool on = !enabled(t.plan["hpf"]);
        put(controls, "enabled", on);
        panel->modify(t.name, "hpf", controls);
        require(enabled(t.plan["hpf"]) == on, "Mixer card kept stale plan until the background review");
    }
    static void channelControls(TinySession &s, Style &style) {
        auto panel = std::make_unique<HunYinQiPanel>(EditorContext{style, s.session, s.review, s.prefs, s.state});
        auto section = std::make_shared<HunYinQiSection>();
        auto block = std::make_shared<HunYinQiBlock>();
        for (auto &channel : panel->desk.channels) block->stems.push_back({channel.id, {}, {}, {}});
        std::reverse(block->stems.begin(), block->stems.end());
        section->rate = 48000;
        section->stretch = {0, 1};
        section->blocks = {block};
        panel->section = section;
        panel->sync(false);
        panel->select(0, {}, false);
        auto before = panel->player.newest;
        panel->before.onClick();
        require(!panel->player.newest->controls.after && before->channels.size() > 1 &&
                    panel->player.newest->channels == before->channels, "monitor click replaced a route page");
        panel->curveSolo.onClick();
        require(panel->desk.channels[0].solo && panel->curveSolo.getToggleState() &&
                    panel->player.newest->routing == before->routing,
                "solo rebuilt the route table or failed to update the control");
        panel->pan(0, .5);
        panel->moveFader(0, 3., true);
        panel->listen(0, false);
        auto after = panel->player.newest;
        auto k = size_t(after->routing->routeAtStrip[0]);
        auto page = k / after->pageSize, offset = k % after->pageSize;
        require(page > 0 && before->channels[page] != after->channels[page] &&
                    before->channels[0] == after->channels[0] && !after->hasSolo &&
                    (*after->channels[page])[offset].fader == 0. && (*before->channels[page])[offset].fader > 0.,
                "single-strip edits changed other route pages or mutated an active scene");
        require(panel->pendingDesk && sameDecision(panel->stateForSave()["hunYinQi"], panel->desk.save()),
                "incremental controls lost persisted desk settings");
        auto &copy = panel->desk.channels[0];
        copy.copy = true;
        panel->moveFader(0, 1., true);
        auto saved = panel->desk.save();
        panel->listen(0, true);
        require(!copy.mute && sameDecision(panel->stateForSave()["hunYinQi"], saved),
                "temporary solo changed the saved copy mute");
        panel->moveFader(0, -1., true);
        require(sameDecision(panel->stateForSave()["hunYinQi"], panel->desk.save()),
                "a subsequent persisted edit failed to capture the current mute");
    }
    static void savedStretchOverview(const File &root, Style &style) {
        TinySession s(root.getChildFile("saved-overview"), 2, 6 * 16000);
        auto state = s.state.clone();
        auto saved = object();
        put(saved, "start", .125);
        put(saved, "length", 4.);
        put(state, "hunYinQi", saved);
        HunYinQiPanel panel({style, s.session, s.review, s.prefs, state});
        panel.stopTimer();
        const auto stretch = panel.desk.stretch;
        require(!panel.overviewWork.valid(), "saved stretch started a full-song scan before playback preparation");
        panel.timerCallback();
        panel.preparation.get();
        panel.timerCallback();
        require(panel.section && panel.overviewWork.valid(), "saved stretch never scheduled its song overview");
        panel.overviewWork.wait();
        panel.timerCallback();
        require(panel.desk.overview == songOverview(s.session, s.review) &&
                    panel.desk.stretch.start == stretch.start && panel.desk.stretch.length == stretch.length,
                "the signed overview changed the recalled stretch");
    }
    static void idleRepaint(TinySession &s, Style &style) {
        struct PaintCount final : juce::CachedComponentImage {
            int requests = 0;
            void paint(Graphics &) override {}
            bool invalidateAll() override { ++requests; return false; }
            bool invalidate(const Rectangle<int> &) override { return invalidateAll(); }
            void releaseResources() override {}
        };
        HunYinQiPanel panel({style, s.session, s.review, s.prefs, s.state});
        panel.stopTimer();
        panel.needsProposal = false;
        panel.desk.overview = panel.overviewWork.get();
        panel.launched = panel.generation;
        panel.initial = false;
        panel.setSize(1150, 720);
        panel.setVisible(true);
        auto *paint = new PaintCount;
        panel.setCachedComponentImage(paint);
        panel.timerCallback();
        require(paint->requests > 0, "panel repaint probe is inactive");
        paint->requests = 0;
        panel.timerCallback();
        require(!paint->requests, "unchanged mixer tick requested a repaint");
    }
    static void silentTail(const File &root) {
        constexpr int rate = 16000, boundary = 2 * rate;
        TinySession s(root.getChildFile("silent-fx-tail"), 1, boundary);
        auto chain = xiaoGuoQiChuanJieDefaults();
        put(chain, "enabled", true);
        put(chain, "tail", 3.);
        auto slot = baoHeQiSlot();
        put(slot, "os", 1);
        put(chain, "plugins", juce::Array<var>{slot});
        auto op = object();
        put(op, "value", chain);
        put(s.review.tracks.front().plan, "xiaoGuoQiChuanJie", op);
        HunYinQiDesk desk(s.review, {});
        desk.channels.front().db = 0;
        auto section = prepareSection(s.session, s.review, desk, s.prefs, rate, {0, 3});
        auto meta = s.prefs.cache.getChildFile("hunYinQi").findChildFiles(File::findFiles, false, "*.json");
        require(meta.size() == 1, "expected a single FX spool");
        auto spool = juce::JSON::parse(meta[0]);
        require(int(spool["stored"]) == boundary && int(spool["frames"]) > boundary,
                "FX fixture needs a silent tail starting on the second block, stored=" + spool["stored"].toString());
        HunYinQiPlayer player;
        player.update(section, desk, 0, {});
        player.prepareToPlay(16, rate);
        HunYinQiPlayer::Frame frame;
        HunYinQiPlayer::RenderTrace trace;
        require(player.render(*player.newest, (boundary - 1.) / rate, &frame, 1, false, &trace) == 1 &&
                    trace.laneVisits > 0 && frame.master.l != 0., "processed route was silent before its stored end");
        trace.laneVisits = 0;
        require(player.render(*player.newest, 2., &frame, 1, false, &trace) == 1 &&
                    trace.laneVisits == 0 && frame.master.l == 0., "visited a processed lane past its stored end");
    }
    static void checkProgressiveOutput(const HunYinQiDesk &desk, std::shared_ptr<const HunYinQiBlock> block) {
        auto section = std::make_shared<HunYinQiSection>();
        section->rate = 16000;
        section->ready = block->frames;
        section->stretch = {0, block->frames / 16000.};
        section->blocks = {block};
        HunYinQiPlayer player;
        player.update(section, desk, 0., {});
        player.prepareToPlay(64, 16000);
        player.running = true;
        juce::AudioBuffer<float> bus(2, 64);
        player.getNextAudioBlock({&bus, 0, 64});
        for (int i = 0; i < 64; ++i)
            require(bus.getSample(0, i) == float(block->stems[0].after[0][i]) &&
                        bus.getSample(1, i) == float(block->stems[1].before[0][i]),
                    "progressive playback did not play wet left and dry right");
    }
    static void boundary(TinySession &s) {
        HunYinQiDesk desk(s.review, {});
        desk.channels.resize(1);
        desk.channels[0].db = desk.channels[0].pan = 0.;
        auto section = std::make_shared<HunYinQiSection>();
        section->rate = 16000;
        section->ready = 8;
        section->stretch = {0, 8. / 16000};
        section->pages = MixerPages::stream(4, 8, [id = desk.channels[0].id](size_t pos, size_t n) {
            auto block = std::make_shared<HunYinQiBlock>();
            block->frames = n;
            Audio ramp(1, std::vector<double>(n));
            for (size_t i = 0; i < n; ++i) ramp[0][i] = (pos + i) / 16.;
            block->stems.push_back({id, {}, std::move(ramp), {}});
            return block;
        });
        section->blocks = {section->pages->firstBlock()};
        HunYinQiPlayer player;
        player.update(section, desk, 0, {});
        player.prepareToPlay(16, 32000);
        player.running = true;
        juce::AudioBuffer<float> bus(2, 16);
        player.getNextAudioBlock({&bus, 0, 16});
        require(bus.getSample(0, 6) == 3.f / 16 && bus.getSample(0, 7) == 3.5f / 16 &&
                    bus.getSample(0, 8) == 4.f / 16, "resampling held the last sample at a page boundary");
        HunYinQiPlayer::RenderTrace trace;
        juce::ScopedValueSetter tracing(player.renderTrace, &trace);
        player.seek(0);
        player.getNextAudioBlock({&bus, 0, 16});
        require(trace.acquired == 3 && trace.pageChanges == 2 && trace.routeVisits == 2 &&
                    trace.wetRouteVisits == 2 && trace.laneVisits == 2 && bus.getSample(0, 7) == 3.5f / 16,
                "startup trace lost a page or counted interpolation lookahead as another rendered route");
    }
    static void devices(TinySession &s) {
        struct Headless final : juce::AudioDeviceManager {
            void createAudioDeviceTypes(juce::OwnedArray<juce::AudioIODeviceType> &) override {}
        };
        int managers = 0;
        auto factory = [&] { ++managers; return std::make_unique<Headless>(); };
        OriginalPlayer original(factory);
        HunYinQiPlayer mixer(factory);
        require(!managers, "constructing players created an audio device manager");
        require(original.toggle().failed() && mixer.play().failed() && !managers, "empty playback created a device manager");
        auto file = s.session.trackRoot.getChildFile(s.session.tracks[0]);
        require(original.select(file).wasOk(), "load audition");
        auto block = std::make_shared<HunYinQiBlock>();
        auto audio = readAudio(file, block->rate);
        block->frames = audio.front().size();
        block->stems.push_back({s.session.tracks[0], {}, std::move(audio), {}});
        auto section = std::make_shared<HunYinQiSection>();
        section->rate = int(block->rate);
        section->ready = block->frames;
        section->stretch = {0, block->frames / block->rate};
        section->blocks = {block};
        mixer.update(section, HunYinQiDesk(s.review, {}), 0., {});
        require(!managers, "loading audio created a device manager");
        original.toggle();
        require(managers == 1, "first original audition must create one device manager");
        mixer.play();
        require(managers == 2, "first mixer play must create one device manager");
    }
    static void claimOrder(TinySession &s, Style &style) {
        HunYinQiPanel panel({style, s.session, s.review, s.prefs, s.state});
        panel.stopTimer();
        panel.setSize(1000, 720);
        int solo = int(panel.desk.channels.size()) - 1, selected = solo - 1, background = solo - 2;
        require(!panel.strips.empty() && !panel.strips.contains(background), "expected an offscreen background channel");
        int visible = panel.strips.begin()->first;
        panel.desk.channels[solo].solo = true;
        panel.desk.primary = selected;
        panel.sync(false);
        auto desk = panel.desk;
        auto &ch = panel.desk.channels;
        desk.channels = {ch[background], ch[visible], ch[selected], ch[solo]};
        StringArray claims;
        auto prefs = s.prefs;
        prefs.cache = prefs.home.getChildFile("claim-order-cache");
        prepareSection(s.session, s.review, desk, prefs, 16000, {0, .016}, {}, {}, {}, {}, false,
            [&] { return *panel.jobs->preferred.load(); }, 2, 1024ull << 20,
            [&](const String &id, uint64_t) { claims.add(id); });
        require(claims == StringArray{ch[solo].id, ch[selected].id, ch[visible].id, ch[background].id},
                "group claims did not follow solo, selection, viewport and background order");
    }
    static void pendingExport(const File &root, Style &style) {
        TinySession song(root.getChildFile("pending-export"), 1);
        highPass(song.review.tracks.front());
        song.prefs.mixBits = 32;
        HunYinQiPanel panel({style, song.session, song.review, song.prefs, song.state});
        panel.stopTimer();
        panel.desk.stretch = {0, .512};
        panel.desk.channels[0].db = 0.;
        panel.output = root;
        auto complete = prepareSection(song.session, song.review, panel.desk, song.prefs, 16000, panel.desk.stretch,
            [&](auto part) {
                if (panel.section) return;
                require(part->preparingAfter && part->processed.empty(), "expected the dry startup publication");
                panel.section = part;
                panel.published = panel.generation;
                panel.chooseExport(false, "WAV");
                panel.summing.wait();
                panel.workTick();
                require(panel.writing.valid(), "pending export did not start writing");
                panel.writing.wait();
                panel.workTick();
            }, {}, {}, {}, true);
        double rate = 0;
        auto exported = readAudio(panel.lastFile, rate);
        auto wet = mixSection(*complete, panel.desk, song.prefs.panLaw);
        auto dry = mixSection(*complete, panel.desk, song.prefs.panLaw, false);
        require(rate == 16000 && exported.size() == wet.size() && wet != dry, "export fixture lacks a wet/dry difference");
        for (size_t c = 0; c < wet.size(); ++c) {
            require(exported[c].size() == wet[c].size(), "pending export length changed");
            for (size_t i = 0; i < wet[c].size(); ++i)
                require(std::abs(exported[c][i] - wet[c][i]) < 1.e-7, "exported dry samples while AFTER was pending");
        }
    }
    static void menus(TinySession &s, Style &style) {
        Workbench w(style, s.prefs);
        w.opened.session = s.session;
        w.opened.data = s.data;
        w.opened.state = s.state.clone();
        auto id = s.session.tracks[0];
        auto copy = addCopy(w.opened.state, s.review, s.review.tracks.front(), true, true);
        w.opened.result = qianzou::review(s.session, s.data, {}, w.opened.state);
        w.analysed = true;
        w.rebuild(id);
        auto invoke = [&](const String &track, const String &text) {
            auto menu = w.makeTrackMenu(track);
            juce::PopupMenu::MenuItemIterator it(menu, false);
            while (it.next())
                if (it.getItem().text == text && it.getItem().action) {
                    it.getItem().action();
                    return;
                }
            throw std::runtime_error("Missing track menu command");
        };
        invoke(copy, "Remove this copy");
        require(w.track(copy)->removed, "removed copy still present after context menu action");
        invoke(id, "Hide track");
        require(w.track(id)->hidden && w.table.at(0)->name != id, "hidden row remained in table");
        invoke(id, "Remove track");
        require(w.track(id)->removed, "removed track still present after context menu action");
    }
    static void removeFocus(TinySession &s, Style &style) {
        auto panel = std::make_unique<HunYinQiPanel>(EditorContext{style, s.session, s.review, s.prefs, s.state});
        panel->select(3, {}, false);
        auto id = panel->desk.channels[3].id;
        auto remove = []<class Panel>(Panel &p, String other) {
            if constexpr (requires { p.setRemoved(other, true); })
                p.setRemoved(other, true);
            else {
                p.write(other, "removed", true);
                p.refreshReview();
            }
        };
        const auto *overview = panel->desk.overview.data();
        auto temporaryOverviews = peakLiveSampleBuffers(panel->desk.overview.size(), [&] {
            remove(*panel, panel->desk.channels.back().id);
        });
        require(panel->desk.channels[panel->desk.primary].id == id, "removing another track changed selection");
        require(temporaryOverviews == 0 && panel->desk.overview.data() == overview,
                "removing a track rebuilt the retained song overview");
    }
    static void playbackDuringRefresh(TinySession &s) {
        struct Gate {
            std::promise<void> reading, allowRead, retiring, allowRetire;
            std::atomic<int> visits{0};
        };
        auto gate = std::make_shared<Gate>();
        auto read = gate->reading.get_future(), retire = gate->retiring.get_future();
        HunYinQiDesk desk(s.review, {});
        auto sec = std::make_shared<HunYinQiSection>();
        sec->rate = 48000;
        sec->ready = 8192;
        sec->stretch = {0., double(sec->ready) / sec->rate};
        sec->pages = MixerPages::stream(1024, sec->ready,
            [id = desk.channels.front().id, gate, read = gate->allowRead.get_future().share(),
             retire = gate->allowRetire.get_future().share()](size_t pos, size_t n) {
                int visit = pos == 1024 ? ++gate->visits : 0;
                if (visit == 2) {
                    gate->reading.set_value();
                    read.wait_for(std::chrono::seconds(10));
                }
                auto b = std::shared_ptr<HunYinQiBlock>(new HunYinQiBlock, [visit, gate, retire](auto *old) {
                    if (visit == 1) {
                        gate->retiring.set_value();
                        retire.wait_for(std::chrono::seconds(10));
                    }
                    delete old;
                });
                b->frames = n;
                b->stems.push_back({id, Audio(1, std::vector<double>(n, .25)), {}, {}});
                if (visit == 2) b->stems.front().after = Audio(1, std::vector<double>(n, .5));
                return b;
            });
        sec->blocks = {sec->pages->firstBlock()};
        auto player = std::make_unique<HunYinQiPlayer>();
        player->prepareToPlay(256, sec->rate);
        player->update(sec, desk, -3, {});
        player->seek(1024. / sec->rate);
        player->running = true;
        juce::AudioBuffer<float> bus(2, 256);
        auto advanced = [&](size_t frame, std::promise<void> &resume) {
            auto callback = std::async(std::launch::async, [&] { player->getNextAudioBlock({&bus, 0, 256}); });
            auto onTime = callback.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
            resume.set_value();
            callback.get();
            return onTime && std::llround(player->position() * sec->rate) == int64_t(frame) &&
                   bus.getMagnitude(0, 256) > 0;
        };
        sec->pages->refresh();
        auto reading = read.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
        auto dry = advanced(1280, gate->allowRead);
        auto dryPeak = bus.getMagnitude(0, 256);
        auto retiring = retire.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
        auto refreshed = advanced(1536, gate->allowRetire) && bus.getMagnitude(0, 256) == 2 * dryPeak;
        require(reading && dry, "the slow read interrupted playback of resident audio");
        require(retiring && refreshed, "retiring a resident page interrupted the audio callback");
    }
    static void startupWithoutReader(TinySession &s) {
        constexpr int rate = 48000, page = 3584;
        HunYinQiDesk desk(s.review, {});
        auto id = desk.channels.front().id;
        auto sec = std::make_shared<HunYinQiSection>();
        sec->rate = rate;
        sec->ready = 4 * rate;
        sec->stretch = {0., 4.};
        std::promise<void> resume;
        auto owner = std::this_thread::get_id();
        auto read = [owner, id, gate = resume.get_future().share()](size_t, size_t n) {
            if (std::this_thread::get_id() != owner) gate.wait();
            auto b = std::make_shared<HunYinQiBlock>();
            b->rate = rate;
            b->frames = n;
            b->stems.push_back({id, Audio(1, std::vector<double>(n, .25)), {}, {}});
            return b;
        };
        sec->pages = MixerPages::stream(page, sec->ready, read, {}, 2 * rate);
        sec->blocks = {sec->pages->firstBlock()};
        auto player = std::make_unique<HunYinQiPlayer>();
        player->prepareToPlay(512, rate);
        player->update(sec, desk, -3., {});
        player->running = true;
        sec->pages->refresh();
        juce::AudioBuffer<float> bus(2, 512);
        bool continuous = true;
        for (int at = 0; at < 2 * rate; at += 512) {
            auto n = std::min(512, 2 * rate - at);
            player->getNextAudioBlock({&bus, 0, n});
            continuous &= std::llround(player->position() * rate) == at + n && bus.getMagnitude(0, n) > 0;
        }
        resume.set_value();
        require(continuous, "startup lost audio while the page reader was blocked");
    }
    static void steadySpoolReadAhead(const File &root) {
        constexpr int rate = 16000;
        TinySession song(root.getChildFile("steady-read-ahead"), 1, 16 * rate);
        HunYinQiDesk desk(song.review, {});
        auto sec = prepareSection(song.session, song.review, desk, song.prefs, rate, {0, 16},
                                  {}, {}, {}, {}, true);
        auto &pages = *sec->pages;
        auto resident = [&](size_t page, bool seek) {
            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            do {
                int pin = -1;
                auto *block = pages.acquire(page, pin, seek);
                bool wet = block && !block->stems.front().after.empty();
                pages.release(pin);
                if (wet) return true;
                juce::Thread::sleep(1);
            } while (!pages.failed() && std::chrono::steady_clock::now() < deadline);
            return false;
        };
        require(resident(3, false), "initial processed pages never became ready");
        require(resident(8, true) && resident(11, false), "steady playback window never became ready");
        auto expected = pages.offline.stem(0, 12 * rate, rate, true);
        auto files = song.prefs.cache.getChildFile("hunYinQi").findChildFiles(File::findFiles, false, "*.pcm");
        require(files.size() == 1, "expected one processed file");
        auto delayed = files[0].withFileExtension("offline");
        require(files[0].moveFileTo(delayed), "could not suspend processed file access");
        auto restore = juce::ScopeGuard{[&] { delayed.moveFileTo(files[0]); }};

        require(resident(9, true) && resident(12, false),
                "steady playback reopened the processed file between adjacent pages");
        int pin = -1;
        auto *next = pages.acquire(12, pin, false);
        bool exact = next && next->stems.front().after == expected;
        pages.release(pin);
        require(exact, "prefetched processed samples changed across a page boundary");
        auto player = std::make_unique<HunYinQiPlayer>();
        player->prepareToPlay(256, rate);
        MonitorSettings monitor;
        monitor.after = true;
        player->update(sec, desk, -3., monitor);
        player->seek(9.);
        player->running = true;
        juce::AudioBuffer<float> bus(2, 256);
        for (int at = 9 * rate; at < 12 * rate;) {
            if (at == 9 * rate + 256) {
                desk.channels.front().pan = .5;
                player->update(sec, desk, -3., monitor);
            }
            int n = std::min(256, 12 * rate - at);
            player->getNextAudioBlock({&bus, 0, n});
            at += n;
            require(std::llround(player->position() * rate) == at && bus.getMagnitude(0, n) > 0,
                    "steady playback lost a callback during a control edit");
        }
    }
    static void readAheadDuringRefresh() {
        struct SlowRead {
            std::promise<void> reading, resume;
            std::atomic<unsigned> reads{0};
            std::atomic<bool> timedOut{false};
        };
        auto slow = std::make_shared<SlowRead>();
        auto started = slow->reading.get_future();
        auto pages = MixerPages::stream(64, 2048, [slow, gate = slow->resume.get_future().share()](size_t pos, size_t n) {
            if (!pos && ++slow->reads == 2) {
                slow->reading.set_value();
                slow->timedOut = gate.wait_for(std::chrono::seconds(10)) != std::future_status::ready;
            }
            auto b = std::make_shared<HunYinQiBlock>();
            b->frames = n;
            b->start = pos / 48000.;
            return b;
        });
        size_t missing = 0;
        int slot = -1;
        while (missing < 32 && pages->acquire(missing, slot, false)) {
            pages->release(slot);
            ++missing;
        }
        auto resident = pages->read(1);
        auto *playback = pages->acquire(1, slot, false);
        pages->release(slot);
        require(resident.get() == playback, "offline read duplicated a resident playback page");
        pages->refresh();
        auto refreshing = started.wait_for(std::chrono::seconds(3)) == std::future_status::ready;
        auto revised = pages->read(1);
        pages->acquire(1, slot);
        pages->release(slot);
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        bool loaded = false;
        do {
            auto *next = pages->acquire(missing, slot, false);
            loaded = next && next->start == (64 * missing) / 48000.;
            pages->release(slot);
            if (!loaded) juce::Thread::sleep(1);
        } while (!loaded && std::chrono::steady_clock::now() < deadline);
        slow->resume.set_value();
        require(revised != resident, "offline read reused a playback page from before the refresh");
        require(refreshing && loaded && !slow->timedOut, "a slow processed-page refresh starved playback read-ahead");
    }
#if JUCE_MAC || JUCE_LINUX
    static void playbackPageResidency(bool refreshing = false) {
        size_t bytes = juce::SystemStats::getPageSize(), frames = 6 * bytes / sizeof(double);
        auto reads = std::make_shared<std::atomic<int>>(0);
        auto entered = std::make_shared<std::promise<void>>();
        auto started = entered->get_future();
        std::promise<void> resume;
        auto pages = MixerPages::stream(frames, frames * (refreshing ? 4 : 8),
                                        [reads, entered, gate = resume.get_future().share(), refreshing](size_t pos, size_t n) {
            if (++*reads == 5 && refreshing && !pos) {
                entered->set_value();
                gate.wait();
            }
            auto b = std::make_shared<HunYinQiBlock>();
            b->frames = n;
            Audio lane(1, std::vector<double>(n));
            b->stems.push_back({"lane", lane, lane, {}});
            b->reference = lane;
            return b;
        });
        auto release = juce::ScopeGuard{[&] { resume.set_value(); }};
        if (refreshing) {
            pages->refresh();
            require(started.wait_for(std::chrono::seconds(3)) == std::future_status::ready,
                    "processed-page refresh never reached the slow reader");
            int slot = -1;
            pages->acquire(1, slot);
            pages->release(slot);
        }
        std::vector<void *> cold;
        for (size_t i = refreshing ? 1 : 0; i < 4; ++i) {
            int slot = -1;
            auto *b = pages->acquire(i, slot, false);
            require(b, "missing primed playback page");
            for (auto *lane : {&b->reference, &b->stems.front().before, &b->stems.front().after}) {
                auto address = reinterpret_cast<uintptr_t>(lane->front().data());
                auto *interior = reinterpret_cast<void *>((address / bytes + 2) * bytes);
                cold.push_back(interior);
            }
            pages->release(slot);
        }
        auto resident = [&](void *address) {
#if JUCE_MAC
            char state = 0;
            return mincore(address, bytes, &state) == 0 && (state & MINCORE_REFERENCED);
#else
            unsigned char state = 0;
            return mincore(address, bytes, &state) == 0 && (state & 1);
#endif
        };
        for (int idle = 0; idle < 2; ++idle) {
            for (auto *address : cold)
                require(madvise(address, bytes, MADV_DONTNEED) == 0, "could not cool playback samples");
            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            while (!std::all_of(cold.begin(), cold.end(), resident) && std::chrono::steady_clock::now() < deadline)
                juce::Thread::sleep(5);
            require(std::all_of(cold.begin(), cold.end(), resident) && *reads == (refreshing ? 5 : 4),
                    refreshing ? "busy processed-page reader left upcoming playback samples cold"
                               : "idle preview left VM pages cold for the first audio callback");
        }
    }
#endif
    static void player(TinySession &s, bool ownership) {
        HunYinQiDesk desk(s.review, {});
        auto p = std::make_unique<HunYinQiPlayer>();
        bool audioThread = false, freedOnAudio = false;
        auto make = [&] {
            auto sec = std::shared_ptr<HunYinQiSection>(new HunYinQiSection, [&](auto *x) {
                if (audioThread) freedOnAudio = true;
                delete x;
            });
            sec->rate = 16000;
            sec->stretch = {0, 1};
            sec->ready = 1024;
            auto b = std::make_shared<HunYinQiBlock>();
            b->frames = 1024;
            b->rate = 16000;
            b->stems.push_back({desk.channels.front().id, {}, Audio(1, std::vector<double>(1024, .2)), {}});
            sec->blocks.push_back(b);
            return sec;
        };
        juce::AudioBuffer<float> bus(2, 512);
        p->prepareToPlay(512, 16000);
        auto call = [&] {
            unsigned allocations = 0;
            audioThread = true;
            callbackAllocations = &allocations;
            p->getNextAudioBlock({&bus, 0, 512});
            callbackAllocations = nullptr;
            audioThread = false;
            require(!allocations, "audio callback performed heap allocations");
        };
        p->update(make(), desk, -3, {});
        p->seek(0);
        p->running = true;
        call();
        if (ownership) {
            p->update(make(), desk, -3, {});
            p->seek(0);
            call();
            p->update(make(), desk, -3, {});
            p->seek(0);
            call();
            p->tick(.02, 300);
            p.reset();
            require(!freedOnAudio, "section destructor ran in the audio callback");
        } else {
            auto sec = make();
            sec->ready = 0;
            p->update(sec, desk, -3, {});
            p->seek(0);
            call();
            sec = make();
            sec->ready = 40000;
            sec->stretch.length = 3;
            p->update(sec, desk, -3, {});
            p->seek(2.1);
            call();
            require(bus.getMagnitude(0, 512) == 0, "missing page played stale samples");
            p.reset();
        }
    }
};

int mixerStressChecks(const File &root, String only) {
    juce::ScopedJuceInitialiser_GUI gui;
    Style style;
    style.apply(false);
    TinySession s(root.getChildFile("mixer-regression"), 40);
    int count = 0;
    auto run = [&](const char *name, auto fn) {
        if (only.isNotEmpty() && only != name) return;
        testDiagnostics::begin(name);
        fn();
        ++count;
    };
    run("mixer stack footprint", [] {
        require(sizeof(HunYinQiPanel) < 128 * 1024, "Mixer panel exceeds the test stack budget");
    });
    run("allocation probe overloads", [] {
        constexpr size_t bytes = 4096;
        constexpr std::align_val_t alignment{128};
        SampleBuffers buffers{bytes};
        unsigned calls = 0;
        bool aligned;
        {
            juce::ScopedValueSetter trackBuffers(sampleBuffers, &buffers);
            juce::ScopedValueSetter trackCalls(callbackAllocations, &calls);
            auto *plain = ::operator new(bytes, std::nothrow);
            auto *array = ::operator new[](bytes, std::nothrow);
            auto *overAligned = ::operator new(bytes, alignment);
            auto *overAlignedArray = ::operator new[](bytes, alignment, std::nothrow);
            aligned = reinterpret_cast<uintptr_t>(overAligned) % size_t(alignment) == 0 &&
                      reinterpret_cast<uintptr_t>(overAlignedArray) % size_t(alignment) == 0;
            ::operator delete(plain);
            ::operator delete[](array, std::nothrow);
            ::operator delete(overAligned, alignment);
            ::operator delete[](overAlignedArray, alignment, std::nothrow);
        }
        require(aligned && calls == 4 && buffers.peak == 4 && buffers.count == 0,
                "nothrow and over-aligned allocations must pair and update both probes");
    });
    run("channel controls", [&] { SnapshotCapture::channelControls(s, style); });
    run("idle repaint", [&] { SnapshotCapture::idleRepaint(s, style); });
    run("saved stretch overview", [&] { SnapshotCapture::savedStretchOverview(root, style); });
    run("page reader policy", [] {
        using Priority = juce::Thread::Priority;
        for (auto priority : {Priority::high, Priority::normal}) {
            using Reading = std::tuple<juce::ThreadPool *, int, Priority>;
            auto observed = std::make_shared<std::array<std::promise<Reading>, 2>>();
            const size_t first = priority == Priority::high ? 4 : 0;
            auto pages = MixerPages::stream(1, 8, [observed, first, caller = std::this_thread::get_id()](size_t pos, size_t n) {
                if (std::this_thread::get_id() != caller && pos >= first && pos - first < 2) {
                    auto *pool = MixerReadThreads::forRoutes(64, 3);
                    auto &result = observed->at(pos - first);
                    if (pool) {
                        std::promise<Priority> actual;
                        pool->addJob([&] { actual.set_value(currentPriority()); });
                        result.set_value({pool, pool->getNumThreads(), actual.get_future().get()});
                    } else {
                        result.set_value({nullptr, 0, Priority::normal});
                    }
                }
                auto block = std::make_shared<HunYinQiBlock>();
                block->frames = n;
                return block;
            });
            if (priority == Priority::normal) {
                pages->refresh();
            } else {
                int slot;
                pages->acquire(first, slot);
                pages->release(slot);
            }
            auto [pool, helpers, actual] = observed->front().get_future().get();
            auto [next, nextHelpers, nextPriority] = observed->back().get_future().get();
            require(pool && helpers == (priority == Priority::high ? 3 : 1) && nextHelpers == helpers,
                    "incorrect file reader count on a three-CPU host");
            require(actual == priority && nextPriority == priority, "file reader has the wrong priority");
            require(pool == next, "next page replaced the reader pool");
        }
    });
    run("joined read budget", [&] {
        TinySession joined(root.getChildFile("joined-read-budget"), 64, 256);
        for (size_t i = 0; i < joined.review.tracks.size(); ++i)
            put(joined.review.tracks[i].plan, "joinTrack", joined.session.tracks[(i + 1) % 64]);
        HunYinQiDesk desk(joined.review, {});
        auto section = prepareSection(joined.session, joined.review, desk, joined.prefs, 16000, {0, .016});
        require(desk.channels.size() == 64 && section->readBytesPerSource > 0 &&
                    3 * desk.channels.size() * section->readBytesPerSource <= (64u << 20),
                "joined sources and wet spools exceed the section read budget");
    });
    run("startup ceilings", [] {
        constexpr size_t page = 8, pageBytes = page * sizeof(double);
        auto primed = [&](size_t requested, size_t budget) {
            auto reads = std::make_shared<size_t>(0);
            auto pages = MixerPages::stream(page, 128 * page, [reads, owner = std::this_thread::get_id()](size_t, size_t n) {
                if (std::this_thread::get_id() == owner) ++*reads;
                auto block = std::make_shared<HunYinQiBlock>();
                block->frames = n;
                block->reference = Audio(1, std::vector<double>(n));
                return block;
            }, {}, requested, budget);
            return *reads;
        };
        require(primed(9 * page + 1, 100 * pageBytes) == 10 && primed(100 * page, 100 * pageBytes) == 64 &&
                    primed(100 * page, 6 * pageBytes) == 6, "startup ignored its frame, page or byte limit");
    });
    run("source window opens", [&] {
        juce::WavAudioFormat wav;
        juce::AiffAudioFormat aiff;
        for (auto *format : std::array<juce::AudioFormat *, 2>{&wav, &aiff}) {
            auto name = "Adjacent" + format->getFileExtensions()[0];
            auto file = root.getChildFile(name);
            std::unique_ptr<juce::OutputStream> out = file.createOutputStream();
            auto writer = format->createWriterFor(out, juce::AudioFormatWriterOptions{}.withSampleRate(16000)
                                                       .withNumChannels(1).withBitsPerSample(24));
            juce::AudioBuffer<float> audio(1, 80000);
            std::fill_n(audio.getWritePointer(0), 80000, .125f);
            require(writer && writer->writeFromAudioSampleBuffer(audio, 0, 80000), "write adjacent-page fixture");
            writer.reset();
            auto row = object(), manifest = object();
            put(row, "original", name);
            put(row, "path", name);
            put(manifest, "outputs", juce::Array<var>{row});
            put(manifest, "lengthSamples", 80000);
            put(manifest, "rate", 16000);
            int opens = 0, blocks = 0;
            const std::function<void(int)> opened = [&](int delta) { if (delta > 0) ++opens; };
            juce::ScopedValueSetter scope(MixerReadThreads::streamObserver, &opened);
            prepareCuHunSection(root, manifest, [&](auto section) {
                auto &lane = section->blocks.back()->stems.front().after.front();
                require(lane.front() == .125 && lane.back() == .125, "adjacent-page samples changed");
                ++blocks;
            }, {}, {});
            // One header validation and one buffered data open for both blocks.
            require(blocks == 2 && opens == 2, "reopened adjacent pages of " + name);
        }
    });
    run("DSP and reference pool", [&] {
        TinySession song(root.getChildFile("pool-sharing"), 3);
        HunYinQiDesk desk(song.review, {});
        desk.reference = song.session.trackRoot.getChildFile(song.session.tracks[0]).getFullPathName();
        std::mutex mutex;
        std::set<std::thread::id> workers;
        auto record = [&] {
            auto *thread = juce::Thread::getCurrentThread();
            require(thread && thread->getThreadName() == "Mixer DSP" && juce::ThreadPoolJob::getCurrentThreadPoolJob() &&
                        currentPriority() == juce::Thread::Priority::low, "work escaped the low-priority DSP pool");
            std::lock_guard lock(mutex);
            workers.insert(std::this_thread::get_id());
        };
        bool reference = false;
        std::atomic<int> processed{0};
        auto section = prepareSection(song.session, song.review, desk, song.prefs, 16000, {0, .512},
            [&](auto part) {
                if (!reference && part->referenceInfo.isNotEmpty()) {
                    reference = true;
                    record();
                }
            }, {}, {}, [&](int n) { processed += n; record(); }, true, {}, 3);
        require(reference && processed == 3 && section->dspWorkers == 2 && workers.size() <= 2,
                "three CPUs must share two workers between DSP and reference alignment");
        require(section->pages->requestedStartupFrames == 2u * section->rate, "Mixer did not request two startup seconds");
    });
    run("wet playback before reference scan", [&] {
        TinySession song(root.getChildFile("reference-startup"), 2);
        HunYinQiDesk desk(song.review, {});
        desk.reference = song.session.trackRoot.getChildFile(song.session.tracks[0]).getFullPathName();
        bool wetBeforeReference = false;
        auto section = prepareSection(song.session, song.review, desk, song.prefs, 16000, {0, .512},
            [&](auto part) {
                wetBeforeReference |= !part->processed.empty() && part->referenceInfo.isEmpty();
            }, {}, {}, {}, true, {}, 2);
        require(wetBeforeReference && section->referenceInfo.isNotEmpty(),
                "reference alignment held the only DSP worker ahead of the first wet route");
    });
    run("silent tail visits", [&] { SnapshotCapture::silentTail(root); });
    run("interpolated boundary", [&] { SnapshotCapture::boundary(s); });
    run("lazy devices", [&] { SnapshotCapture::devices(s); });
    run("group claim order", [&] { SnapshotCapture::claimOrder(s, style); });
    run("pending wet export", [&] { SnapshotCapture::pendingExport(root, style); });
    run("progressive wet routes", [&] {
        TinySession song(root.getChildFile("two-wet-routes"), 2);
        for (auto &t : song.review.tracks) highPass(t);
        HunYinQiDesk desk(song.review, {});
        desk.channels[0].db = desk.channels[1].db = 0.;
        desk.channels[0].pan = -1.;
        desk.channels[1].pan = 1.;
        auto firstId = desk.channels[0].id, secondId = desk.channels[1].id;
        std::shared_ptr<const HunYinQiSection> published;
        int attempts = 0;
        Audio firstHeard, secondHeard;
        // With one DSP worker the second claim waits here until the first publication has been read.
        auto priority = [&] {
            if (++attempts == 2) {
                require(published->preparingAfter && published->processed == std::set<String>{firstId},
                        "first wet group was not published before the second claim");
                auto page = published->pages->read(0);
                auto &first = page->stems[0], &second = page->stems[1];
                require(first.id == firstId && !first.after.empty() && first.after != first.before &&
                            second.id == secondId && second.after.empty() && !second.before.empty(),
                        "progressive page did not combine a wet route and a dry route");
                firstHeard = first.after;
                secondHeard = second.before;
                SnapshotCapture::checkProgressiveOutput(desk, page);
            }
            return StringArray{firstId, secondId};
        };
        auto done = prepareSection(song.session, song.review, desk, song.prefs, 16000, {0, .512},
                                   [&](auto part) { published = part; }, {}, {}, {}, true, priority, 2);
        auto page = done->pages->read(0);
        require(!firstHeard.empty() && firstHeard == page->stems[0].after && secondHeard == page->stems[1].before &&
                    secondHeard != page->stems[1].after, "progressive routes disagreed with the completed render");
    });
    run("concurrent group budget", [&] {
        TinySession song(root.getChildFile("two-budgeted-groups"), 2);
        HunYinQiDesk desk(song.review, {});
        constexpr uint64_t budget = 8192 * 40;
        std::promise<void> competing;
        auto attempted = competing.get_future().share();
        int decisions = 0, claims = 0;
        uint64_t peak = 0;
        auto priority = [&] {
            if (++decisions == 2) competing.set_value();
            return StringArray{};
        };
        prepareSection(song.session, song.review, desk, song.prefs, 16000, {0, .016}, {}, {}, {},
            [&](int) { attempted.wait(); }, false, priority, 3, budget,
            [&](const String &, uint64_t reserved) { ++claims; peak = std::max(peak, reserved); });
        require(claims == 2 && peak == budget, "two individually admissible groups exceeded the shared memory budget");
    });
    run("DSP lanes under a single group reservation", [&] {
        TinySession song(root.getChildFile("shared-dsp-workers"), 2);
        HunYinQiDesk desk(song.review, {});
        std::promise<void> both;
        auto ready = both.get_future().share();
        std::atomic<int> groups{0};
        bool helped = false;
        constexpr uint64_t budget = 8192 * 40;
        uint64_t highWater = 0;
        prepareSection(song.session, song.review, desk, song.prefs, 16000, {0, .016}, {}, {}, {},
            [&](int) {
                if (++groups != 1) return;
                auto chain = xiaoGuoQiChuanJieDefaults();
                auto slot = baoHeQiSlot();
                put(slot, "bank", "B");
                put(chain, "enabled", true);
                put(chain, "plugins", juce::Array<var>{slot});
                Audio audio(1, std::vector<double>(4096, .1));
                auto owner = std::this_thread::get_id();
                int ownerPolls = 0;
                processBuiltinRack(audio, 16000, chain, [&] {
                    if (std::this_thread::get_id() != owner) {
                        if (!helped) { helped = true; both.set_value(); }
                    } else if (++ownerPolls > 1) {
                        ready.wait_for(std::chrono::seconds(2));
                    }
                    return false;
                });
            }, false, {}, 3, budget,
            [&](const String &, uint64_t reserved) { highWater = std::max(highWater, reserved); });
        require(groups == 2 && highWater == budget && helped,
                "a worker waiting for group memory could not run an independent DSP lane");
    });
    run("stress diagnostics", [] {
        std::ostringstream output;
        Limits limits{output};
        limits.maximum("peak_bytes", 120, 80);
        limits.minimum("rendered_frames", 4, 8);
        require(!limits.passed && output.str() == "FAIL peak_bytes=120 limit<=80\nFAIL rendered_frames=4 limit>=8\n",
                "stress reporter lost a violation, its bound, or its failing status");
    });
    run("shared runner timing", [] {
        StressTiming local, ci{true};
        require(!local.within(310., 12., 250., 1000.) && ci.within(310., 12., 250., 1000.) &&
                    !ci.within(310., 260., 250., 1000.) && !ci.within(1100., 12., 250., 1000.),
                "shared runner must bound UI work and wall time, local timing must stay strict");
        require(!local.within(1.1, .1, 1. / 1.5, 3.) && ci.within(1.1, .1, 1. / 1.5, 3.) &&
                    !ci.within(1.1, .8, 1. / 1.5, 3.) && !ci.within(4., .1, 1. / 1.5, 3.),
                "audio callback CPU overruns or prolonged stalls escaped the timing gate");
    });
    run("callback deadlines", [] {
        auto failures = [](const CallbackTiming &blocks, bool shared) {
            StringArray result;
            blocks.check(StressTiming{shared}, [&](const char *name, double value, double limit) {
                if (value > limit) result.add(name);
            });
            return result;
        };
        CallbackTiming blocks;
        for (int i = 0; i < 32; ++i) blocks.record({1., 1., 10.}, 0.);
        blocks.record({9., 9., 10.}, 0.);
        require(failures(blocks, true).isEmpty() && failures(blocks, false).contains("worst_wall_ratio"),
                "local callback headroom or shared-runner isolated spike rule changed");
        for (int i = 0; i < 16; ++i) blocks.record({9., 9., 10.}, 0.);
        require(failures(blocks, true).contains("worst_16_block_cpu_ratio"), "sustained CPU load escaped the CI gate");
        blocks.record({31., 11., 10.}, 0.);
        auto report = failures(blocks, true);
        require(report.contains("worst_wall_ratio") && report.contains("worst_cpu_ratio") &&
                    report.contains("worst_16_block_cpu_ratio"), "callback diagnostics lost a failed threshold");
        CallbackTiming coarse;
        for (int i = 0; i < 32; ++i) coarse.record({i == 0 ? 13. : 1., i % 16 == 0 ? 15.625 : 0., 10.}, 15.625);
        require(failures(coarse, true).isEmpty(), "one Windows accounting tick was charged to a single callback");
    });
    run("callback control summary", [] {
        std::vector<ControlSummary::Sample> samples{{12., .51}, {9., .5}, {6., 1.}};
        samples.insert(samples.end(), 47, {4., 0.});
        samples.insert(samples.end(), 50, {2., 0.});
        const ControlSummary summary(samples);
        require(summary.medianMs == 3. && summary.ratio(summary.p99Ms) == 3. && summary.ratio(summary.maxMs) == 4.,
                "control median or nearest-rank p99 changed");
        require(summary.heavyBlocks == 2 && summary.heavyWithSlowControl == 1,
                "control correlation must count paired samples strictly above both thresholds");
        const ControlSummary coarse({{0., 1.}, {0., 1.}, {15.625, 1.}});
        require(coarse.medianMs == 0. && std::isnan(coarse.ratio(coarse.maxMs)),
                "a zero thread-clock median cannot normalize control durations");
    });
    run("effect tail storage", [&] {
        auto chain = xiaoGuoQiChuanJieDefaults();
        put(chain, "enabled", true);
        put(chain, "tail", .1);
        put(chain, "plugins", juce::Array<var>{baoHeQiSlot()});
        Audio audio(2, std::vector<double>(16000, .01));
        processBuiltinRack(audio, 16000, chain, {});
        require(audio[0].size() == 17600 && audio[0].capacity() < 20000,
                "short effect tail doubles resident lane storage");
    });
    run("hosted effect storage", [&] {
        auto bundle = fixture::vst3Bundle("QianZouProbe");
        auto scan = scanVst(bundle, s.prefs);
        require(scan["entries"].size() > 0, "cannot load probe");
        auto chain = xiaoGuoQiChuanJieDefaults();
        put(chain, "enabled", true);
        put(chain, "tail", 0.);
        put(chain, "plugins", juce::Array<var>{scan["entries"][0]});
        Audio audio(2, std::vector<double>(16384, .01));
        auto firstLane = audio[0].data();
        auto result = processXiaoGuoQiChuanJie(audio, 48000, chain);
        require(result.notice.isEmpty() && audio[0].data() == firstLane,
                "host allocated another complete take without a tail");
    });
    run("track menus", [&] { SnapshotCapture::menus(s, style); });
    run("remove focus", [&] { SnapshotCapture::removeFocus(s, style); });
    run("clip overview", [&] {
        auto r = s.review;
        auto state = s.state.clone();
        for (auto &t : r.tracks) {
            auto entry = state.getProperty(t.name, {});
            auto op = quChuJingYinSettings("Drum hits");
            put(op, "enabled", true);
            put(entry, "quChuJingYin", op);
        }
        r = qianzou::review(s.session, s.data, {}, state);
        auto prefs = s.prefs;
        prefs.cache = root.getChildFile("clip-cache");
        auto section = prepareSection(s.session, r, HunYinQiDesk(r, {}), prefs, 16000, {0, .512});
        auto count = []<class Section>(const Section &sec) {
            auto &first = sec.blocks.front()->stems.front();
            if constexpr (requires { sec.clipsFor(first.id); })
                return sec.clipsFor(first.id).size();
            else
                return first.clips.size();
        };
        require(count(*section) > 0,
                "processed strip-silence clips missing from first playable section's overview");
    });
    run("rendered descriptors", [&] {
        auto manifest = object();
        put(manifest, "rate", 16000);
        put(manifest, "lengthSamples", 8192);
        juce::Array<var> rows;
        for (int i = 0; i < 160; ++i) {
            auto row = object();
            put(row, "original", String(i));
            put(row, "path", s.session.tracks[i % 40]);
            rows.add(row);
        }
        put(manifest, "outputs", rows);
        LowerFileLimit limit;
        size_t complete = 0;
        prepareCuHunSection(s.session.source, manifest, [&](auto sec) { complete = sec->ready; }, {}, {});
        require(complete == 8192, "incomplete rendered section");
    });
    run("open track streams", [&] {
        auto manifest = object();
        juce::Array<var> rows;
        for (auto &name : s.session.tracks) {
            auto row = object();
            put(row, "original", name);
            put(row, "path", name);
            rows.add(row);
        }
        put(manifest, "outputs", rows);
        put(manifest, "lengthSamples", 8192);
        put(manifest, "rate", 16000);
        int opens = 0, live = 0, peak = 0;
        const std::function<void(int)> opened = [&](int delta) {
            if (delta > 0) ++opens;
            live += delta;
            peak = std::max(peak, live);
        };
        juce::ScopedValueSetter scope(MixerReadThreads::streamObserver, &opened);
        prepareCuHunSection(s.session.source, manifest, {}, {}, {});
        require(rows.size() == 40 && opens >= 2 * rows.size() && live == 0, "incomplete rendered stream count");
        require(peak < 32, "rendered playback retained 32 or more track streams");
        opens = peak = 0;
        songOverview(s.session, s.review, {});
        require(opens >= 2 * rows.size() && live == 0, "incomplete overview stream count");
        require(peak < 32, "song overview retained 32 or more track streams");
    });
    run("single rendered clip", [&] {
        auto canonical = clipListData({{0., .5, .005, .01}});
        require(canonical.size() == 1 && canonical[0].size() == 4, "single exported clip lost its row");
        for (const char *shape : {"[0,0.5,0.005,0.01]", "[[0,0.5,0.005,0.01]]"}) {
            auto manifest = juce::JSON::parse(String(R"({"rate":16000,"lengthSamples":8192,"outputs":[{"original":"Lane 0.wav","path":"Lane 0.wav","stripped":true,"clips":)") + shape + "}]}");
            bool heard = false;
            prepareCuHunSection(s.session.source, manifest, [&](auto part) {
                auto &clips = part->clipsFor("Lane 0.wav");
                auto &audio = part->blocks.front()->stems.front().after.front();
                heard = clips.size() == 1 && clips.front().end == .5 && clips.front().fadeIn == .005 &&
                        clips.front().fadeOut == .01 && audio[1600] != 0 && audio.back() == 0;
            }, {}, {});
            require(heard, "rendered single-clip manifest changed its playback or fades");
        }
    });
    run("malformed rendered clip", [&] {
        auto manifest = object(), row = object();
        put(manifest, "rate", 16000);
        put(manifest, "lengthSamples", 8192);
        put(row, "original", s.session.tracks[0]);
        put(row, "path", s.session.tracks[0]);
        put(manifest, "outputs", juce::Array<var>{row});
        for (const char *shape : {"[false]", "[[0,0.5,false,0.01]]", "false"}) {
            put(row, "clips", juce::JSON::fromString(shape));
            bool rejected = false;
            try {
                prepareCuHunSection(s.session.source, manifest, {}, {}, {});
            } catch (const std::exception &e) {
                rejected = String(e.what()).startsWith("Invalid rendered clip");
            }
            require(rejected, String("missing invalid rendered clip diagnostic for ") + shape);
        }
    });
    run("overview descriptors", [&] {
        LowerFileLimit limit;
        auto peaks = songOverview(s.session, s.review, {});
        require(peaks.size() == 1024 && *std::max_element(peaks.begin(), peaks.end()) > 0.,
                "song overview did not finish under its file limit");
    });
    run("custom rendered reference", [&] {
        auto prefs = s.prefs;
        prefs.cache = root.getChildFile("custom-reference-cache");
        auto manifest = object();
        put(manifest, "rate", 16000);
        put(manifest, "lengthSamples", 8192);
        juce::Array<var> rows;
        for (int i = 0; i < 1024; ++i) {
            auto row = object();
            put(row, "original", String(i));
            put(row, "path", s.session.tracks[i % 40]);
            rows.add(row);
        }
        put(manifest, "outputs", rows);
        bool first = true;
        auto chosen = s.session.source.getChildFile(s.session.tracks[0]);
        prepareCuHunSection(
            s.session.source, manifest,
            [&](auto section) {
                if (first)
                    require(!prefs.cache.getChildFile("reference").isDirectory() &&
                                !section->blocks.front()->stems.front().after.empty(),
                            "custom reference analysis ran before first rendered audio");
                first = false;
            },
            {}, {}, chosen.getFullPathName(), &prefs);
        require(!first && prefs.cache.getChildFile("reference").isDirectory(), "reference was never analysed");
    });
    run("resident windows", [&] {
        auto file = s.session.source.getChildFile("long.wav");
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        juce::WavAudioFormat format;
        auto writer = format.createWriterFor(
            stream,
            juce::AudioFormatWriterOptions{}.withSampleRate(16000).withNumChannels(1).withBitsPerSample(24));
        juce::AudioBuffer<float> chunk(1, 8192);
        chunk.clear();
        for (int i = 0; i < 16; ++i)
            require(writer->writeFromAudioSampleBuffer(chunk, 0, 8192), "long fixture write");
        writer.reset();
        auto manifest = object();
        put(manifest, "rate", 16000);
        put(manifest, "lengthSamples", 131072);
        juce::Array<var> rows;
        for (int i = 0; i < 128; ++i) {
            auto row = object();
            put(row, "original", String(i));
            put(row, "path", "long.wav");
            rows.add(row);
        }
        put(manifest, "outputs", rows);
        size_t resident = 0, primedBytes = 0;
        prepareCuHunSection(s.session.source, manifest,
                            [&](auto section) {
                                resident = 0;
                                require(section->pages && section->pages->requestedStartupFrames == 2u * section->rate,
                                        "rendered playback did not request two startup seconds");
                                for (auto &b : section->blocks)
                                    for (auto &stem : b->stems)
                                        for (auto &ch : stem.after)
                                            resident += ch.capacity() * sizeof(double);
                                if (primedBytes == 0) {
                                    for (size_t i = 0; i * section->pages->pageFrames < section->ready; ++i) {
                                        int pin;
                                        auto *page = section->pages->acquire(i, pin, false);
                                        if (!page) break;
                                        for (const auto &stem : page->stems)
                                            for (const auto &ch : stem.after) primedBytes += ch.capacity() * sizeof(double);
                                        section->pages->release(pin);
                                    }
                                }
                            },
                            {}, {});
        require(resident <= (32u << 20), "rendered section retains the whole song in its block list");
        require(primedBytes == 128u * 2 * 16000 * sizeof(double),
                "rendered playback must prime two seconds of samples for the 128 mono routes");
    });
    run("dry first", [&] {
        HunYinQiDesk desk(s.review, {});
        bool dry = false, first = true;
        prepareSection(s.session, s.review, desk, s.prefs, 16000, {0, .512}, [&](auto sec) {
            if (first) {
                first = false;
                dry = bytes(s.prefs.cache.getChildFile("hunYinQi")) == 0 &&
                      sec->blocks.front()->stems.size() == desk.channels.size() &&
                      sec->blocks.front()->stems[0].before[0][0] > .08;
            }
        });
        require(dry, "BEFORE first published after writing processed spools");
    });
    run("stereo width cache", [&] {
        auto r = s.review;
        for (auto &t : r.tracks) {
            t.plan = t.plan.clone();
            auto width = kuanDuDefaults(true);
            put(width, "amount", 100.);
            auto op = object();
            put(op, "value", width);
            put(t.plan, "kuanDu", op);
        }
        HunYinQiDesk desk(r, {});
        desk.channels.front().solo = true;
        desk.channels.front().pan = desk.channels.front().db = 0.;
        auto prefs = s.prefs;
        prefs.cache = root.getChildFile("width-cache");
        auto section = prepareSection(s.session, r, desk, prefs, 16000, {0, .512});
        auto bus = mixSection(*section, desk, 0.);
        auto expected = renderMixGroup(s.session, r, r.tracks.front(), prefs, 16000, {}).front().after;
        require(expected.size() == 2 && bus[0].size() == expected[0].size(), "missing stereo width result");
        for (int c = 0; c < 2; ++c)
            for (size_t i = 0; i < bus[c].size(); ++i)
                require(std::abs(bus[c][i] - expected[c][i]) < 1.e-7, "width cache changed a channel's polarity");
        require(bytes(prefs.cache.getChildFile("hunYinQi")) < 1.5 * bytes(s.session.source),
                "width cache stored both copies of an antisymmetric signal");
    });
    run("cache bytes", [&] {
        HunYinQiDesk desk(s.review, {});
        prepareSection(s.session, s.review, desk, s.prefs, 16000, {0, .512});
        require(bytes(s.prefs.cache.getChildFile("hunYinQi")) <= bytes(s.session.source) * 1.5,
                "cache includes duplicate audio");
    });
    run("unchanged channels", [&] {
        auto prefs = s.prefs;
        prefs.cache = root.getChildFile("warm-cache");
        auto r = s.review;
        HunYinQiDesk desk(r, {});
        auto first = prepareSection(s.session, r, desk, prefs, 16000, {0, .512});
        auto &t = r.tracks.back();
        t.plan = t.plan.clone();
        auto op = value(t.plan["hpf"]);
        put(op, "enabled", !enabled(t.plan["hpf"]));
        bool published = false;
        prepareSection(s.session, r, desk, prefs, 16000, {0, .512}, [&](auto sec) {
            if (published) return;
            published = true;
            for (auto &stem : sec->blocks.front()->stems)
                require(stem.after.empty() == (stem.id == t.name),
                        "unchanged AFTER routes discarded on single-channel edit");
        });
        require(published, "missing updated section");
    });
    run("budget", [&] {
        auto r = s.review;
        r.tracks.resize(1);
        r.tracks[0].data = r.tracks[0].data.clone();
        put(r.tracks[0].data, "samples", juce::int64(1) << 39);
        HunYinQiDesk desk(r, {});
        bool waited = false, rejected = false;
        auto prefs = s.prefs;
        prefs.cache = root.getChildFile("budget-cache");
        try {
            prepareSection(
                s.session, r, desk, prefs, 16000, {0, .1}, {}, [&] { return waited; }, [&](bool w) { waited = w; });
        } catch (const std::exception &) {
            rejected = true;
        }
        require(!waited && rejected, "memory budget entered an unbounded wait or accepted the oversized group");
    });
    run("music inputs", [&] {
        auto session = s.session;
        session.tracks = StringArray{s.session.tracks[0]};
        auto r = qianzou::review(session, s.data, {}, s.state);
        analyseMusic(session, r, s.prefs, s.state, {});
        auto previous = session.musicalAnalysis;
        auto next = s.state.clone();
        auto entry = next.getProperty(session.tracks[0], {});
        put(entry, "hpf", object());
        analyseMusic(session, r, s.prefs, next, {});
        require(previous.getDynamicObject() == session.musicalAnalysis.getDynamicObject(),
                "unchanged analysis inputs recalculated music");
        put(entry, "enabled", false);
        r = qianzou::review(session, s.data, {}, next);
        analyseMusic(session, r, s.prefs, next, {});
        require(previous.getDynamicObject() != session.musicalAnalysis.getDynamicObject(),
                "inclusion change used stale music");
    });
    run("resampled dry tail", [&] {
        auto r = s.review;
        r.tracks.resize(1);
        HunYinQiDesk desk(r, {});
        auto prefs = s.prefs;
        prefs.cache = root.getChildFile("resample-cache");
        auto sec = prepareSection(s.session, r, desk, prefs, 48000, {.5, .05});
        double sr = 0;
        auto expected = resample(readAudio(s.session.trackRoot.getChildFile(r.tracks[0].name), sr), 16000, 48000);
        auto &actual = sec->blocks[0]->stems[0].before[0];
        for (size_t i = 0; i < actual.size(); ++i) {
            size_t at = 24000 + i;
            double wanted = at < expected[0].size() ? expected[0][at] : 0.;
            require(std::abs(actual[i] - wanted) < 1.e-7, "dry resampling changes at the source boundary");
        }
    });
    run("cache eviction", [&] {
        auto prefs = s.prefs;
        prefs.cache = root.getChildFile("eviction");
        auto dir = prefs.cache.getChildFile("hunYinQi");
        require(dir.createDirectory().wasOk(), "cache fixture");
        auto old = dir.getChildFile(String::repeatedString("f", 64) + ".pcm");
        auto stream = old.createOutputStream();
        require(stream && stream->writeRepeatedByte(0, 2u << 20), "idle spool");
        stream.reset();
        auto stale = dir.getChildFile("mixer-window_temp1234");
        require(stale.replaceWithText("stale"), "stale window");
        stale.setLastModificationTime(juce::Time::getCurrentTime() - juce::RelativeTime::days(3));
        HunYinQiDesk desk(s.review, {});
        prepareSection(s.session, s.review, desk, prefs, 16000, {0, .512});
        require(!old.exists() && !stale.exists(), "obsolete cache outlived the session budget");
    });
    run("cache eviction order", [&] {
        auto prefs = s.prefs;
        prefs.cache = root.getChildFile("eviction-order");
        auto dir = prefs.cache.getChildFile("hunYinQi");
        auto now = juce::Time::getCurrentTime();
        auto makeIdle = [&](String digit, int days) {
            auto file = dir.getChildFile(String::repeatedString(digit, 64) + ".pcm");
            auto stream = file.createOutputStream();
            require(stream && stream->writeRepeatedByte(0, 512 << 10), "write idle spool");
            stream.reset();
            require(file.withFileExtension("json").replaceWithText("{}") &&
                        file.setLastModificationTime(now - juce::RelativeTime::days(days)), "date idle spool");
            return file;
        };
        HunYinQiDesk desk(s.review, {});
        desk.channels.resize(1);
        File leased, oldestIdle, newestIdle;
        prepareSection(s.session, s.review, desk, prefs, 16000, {0, .512}, [&](auto) {
            auto spools = dir.findChildFiles(File::findFiles, false, "*.pcm");
            require(spools.size() == 1, "expected one processed spool");
            leased = spools[0];
            require(leased.setLastModificationTime(now - juce::RelativeTime::days(3)), "date leased spool");
            // The idle pair fills the 1 MiB budget before counting the live spool.
            newestIdle = makeIdle("a", 1);
            oldestIdle = makeIdle("f", 2);
        });
        require(leased.existsAsFile() && leased.withFileExtension("json").existsAsFile(), "evicted leased spool");
        require(!oldestIdle.exists() && !oldestIdle.withFileExtension("json").exists(), "kept oldest idle spool");
        require(newestIdle.existsAsFile() && newestIdle.withFileExtension("json").existsAsFile(),
                "evicted newer idle spool");
    });
    run("coalesced replans", [&] { SnapshotCapture::coalescing(s, style); });
    run("scene scaling", [&] { SnapshotCapture::scaling(s); });
    run("warning and save", [&] { SnapshotCapture::warningsAndSave(s, style); });
    run("visible meters", [&] { SnapshotCapture::strips(s, style, true); });
    run("strip count", [&] { SnapshotCapture::strips(s, style); });
    run("workbench edits", [&] { SnapshotCapture::controls(s, style); });
    run("mixer edits", [&] { SnapshotCapture::mixerControls(s, style); });
    run("scene release", [&] { SnapshotCapture::player(s, true); });
    run("playback during refresh", [&] { SnapshotCapture::playbackDuringRefresh(s); });
    run("publication lock", [&] { SnapshotCapture::publicationLock(s, style); });
    run("superseded publication", [] { SnapshotCapture::supersededPublication(); });
    run("partial publications", [&] { SnapshotCapture::partialPublications(s, style); });
    run("startup without reader", [&] { SnapshotCapture::startupWithoutReader(s); });
    run("steady spool read-ahead", [&] { SnapshotCapture::steadySpoolReadAhead(root); });
    run("read-ahead during refresh", [] { SnapshotCapture::readAheadDuringRefresh(); });
#if JUCE_MAC || JUCE_LINUX
    run("idle playback pages", [] { SnapshotCapture::playbackPageResidency(); });
    run("playback residency during refresh", [] { SnapshotCapture::playbackPageResidency(true); });
#endif
    run("edge blocks", [&] { SnapshotCapture::player(s, false); });
    require(count > 0, "Unknown Mixer case: " + only);
    return count;
}
}
