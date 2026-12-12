#include "gui/Workbench.h"
#include "TestDiagnostics.h"
#include "core/RenderMedia.h"
#include "core/XiaoGuoQiChuanJie.h"
#include "gui/HunYinQiPanel.h"
#include "../tools/SnapshotSession.h"
#include "../tools/StressTiming.h"
#include <iostream>
#if JUCE_MAC || JUCE_LINUX
#include <sys/mman.h>
#endif
#if !JUCE_WINDOWS
#include <sys/resource.h>
#endif

namespace {
thread_local unsigned *callbackAllocations = nullptr;
void *testAllocate(std::size_t size) {
    if (callbackAllocations) ++*callbackAllocations;
    if (auto *p = std::malloc(std::max<size_t>(1, size))) return p;
    throw std::bad_alloc{};
}
}
void *operator new(std::size_t size) { return testAllocate(size); }
void *operator new[](std::size_t size) { return testAllocate(size); }
void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }
void operator delete[](void *p, std::size_t) noexcept { std::free(p); }

namespace qianzou::ui {
namespace {
using fixture::require;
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
        remove(*panel, panel->desk.channels.back().id);
        require(panel->desk.channels[panel->desk.primary].id == id, "removing another track changed selection");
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
        pages->refresh();
        auto refreshing = started.wait_for(std::chrono::seconds(3)) == std::future_status::ready;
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
    run("channel controls", [&] { SnapshotCapture::channelControls(s, style); });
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
        auto bundle = File::getSpecialLocation(File::currentExecutableFile)
                          .getSiblingFile("QianZouProbe_artefacts/Release/VST3/QianZouProbe.vst3");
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
        size_t resident = 0;
        prepareCuHunSection(s.session.source, manifest,
                            [&](auto section) {
                                resident = 0;
                                for (auto &b : section->blocks)
                                    for (auto &stem : b->stems)
                                        for (auto &ch : stem.after)
                                            resident += ch.capacity() * sizeof(double);
                            },
                            {}, {});
        require(resident <= (32u << 20), "rendered section retains the whole song in its block list");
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
