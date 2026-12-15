#include "SnapshotSession.h"
#include "StressTiming.h"
#include "core/RenderMedia.h"
#include "core/TiaoPingQi.h"
#include "core/XiaoGuoQiChuanJie.h"
#include "gui/ConsoleApp.h"
#include "gui/Workbench.h"
#include "gui/HunYinQiPanel.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <ctime>
#include <iostream>
#include <numeric>
#include <thread>
#include <utility>
#include <vector>
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <avrt.h>
#else
#include <dirent.h>
#include <sys/resource.h>
#endif
#if JUCE_MAC
#include <mach/mach.h>
#include <sys/sysctl.h>
#endif

namespace qianzou::ui {
namespace {
using fixture::require;
constexpr int rate = 48000, quantum = 512;
double now() { return juce::Time::getMillisecondCounterHiRes(); }
double threadMs() {
#if JUCE_WINDOWS
    FILETIME created, exited, kernel, user;
    if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user))
        throw std::runtime_error("Cannot measure thread CPU time");
    auto ticks = [](FILETIME time) { return (uint64_t(time.dwHighDateTime) << 32) | time.dwLowDateTime; };
    return double(ticks(kernel) + ticks(user)) * .0001;
#else
    timespec time{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time)) throw std::runtime_error("Cannot measure thread CPU time");
    return time.tv_sec * 1000. + time.tv_nsec * .000001;
#endif
}

void runControl(int iterations, volatile std::uint32_t &state) {
    auto x = state;
    for (int i = 0; i < iterations; ++i) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
    }
    state = x;
}

int calibrateControl() {
    constexpr int trialIterations = 65536;
    constexpr double periodMs = 1000. * quantum / rate;
    // Aim near 2% during preparation because the same loop can take longer during paced playback.
    constexpr double targetMs = .022 * periodMs;
    volatile std::uint32_t state = 1;
    std::array<double, 7> trials;
    for (auto &ms : trials) {
        const auto at = now();
        runControl(trialIterations, state);
        ms = now() - at;
    }
    std::sort(trials.begin(), trials.end());
    const auto median = trials[trials.size() / 2];
    const auto iterations = median > 0 ? int(std::clamp(trialIterations * targetMs / median, 1., 1.e7))
                                       : trialIterations;
    std::cout << "callback_control iterations=" << iterations << " period_ms=" << periodMs << std::endl;
    return iterations;
}

double processSeconds() {
#if JUCE_WINDOWS
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        throw std::runtime_error("Cannot measure process CPU time");
    auto ticks = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return double(ticks(kernel) + ticks(user)) * 1.e-7;
#else
    timespec t{};
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t)) throw std::runtime_error("Cannot measure process CPU time");
    return t.tv_sec + t.tv_nsec * 1.e-9;
#endif
}

volatile std::sig_atomic_t interrupted = 0;
void onSignal(int) { interrupted = 1; }
void checkSignal() { require(!interrupted, "Interrupted"); }
uint64_t fileBytes(const File &dir, const String &pattern = "*") {
    uint64_t total = 0;
    for (const auto &file : dir.findChildFiles(File::findFiles, true, pattern))
        total += uint64_t(std::max<juce::int64>(0, file.getSize()));
    return total;
}
int descriptors() {
#if JUCE_WINDOWS
    DWORD count = 0;
    return GetProcessHandleCount(GetCurrentProcess(), &count) ? int(count) : -1;
#else
#if JUCE_MAC
    auto *dir = opendir("/dev/fd");
#else
    auto *dir = opendir("/proc/self/fd");
#endif
    if (!dir) return -1;
    int count = -1; // Exclude this directory's descriptor.
    while (auto *entry = readdir(dir))
        if (entry->d_name[0] != '.') ++count;
    closedir(dir);
    return count;
#endif
}

uint64_t peakBytes() {
#if JUCE_WINDOWS
    PROCESS_MEMORY_COUNTERS counters{};
    return GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) ? counters.PeakWorkingSetSize : 0;
#else
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage)) return 0;
#if JUCE_MAC
    return usage.ru_maxrss;
#else
    return uint64_t(usage.ru_maxrss) * 1024;
#endif
#endif
}

#if JUCE_MAC
void printHostFacts() {
    char model[256]{};
    size_t bytes = sizeof(model);
    std::cout << "host hw.model="
              << (sysctlbyname("hw.model", model, &bytes, nullptr, 0) == 0 ? model : "unavailable");
    for (auto key : {"hw.ncpu", "hw.perflevel0.logicalcpu", "kern.hv_vmm_present"}) {
        int value = 0;
        bytes = sizeof(value);
        std::cout << ' ' << key << '=';
        if (sysctlbyname(key, &value, &bytes, nullptr, 0) == 0) std::cout << value;
        else std::cout << "unavailable";
    }
    std::cout << std::endl;
}

struct TaskEvents {
    int64_t faults = -1, pageins = -1, decompressions = -1, compressedBytes = -1;
    static TaskEvents sample() {
        TaskEvents result;
        task_events_info_data_t events{};
        mach_msg_type_number_t count = TASK_EVENTS_INFO_COUNT;
        if (task_info(mach_task_self(), TASK_EVENTS_INFO, reinterpret_cast<task_info_t>(&events), &count) == KERN_SUCCESS) {
            result.faults = events.faults;
            result.pageins = events.pageins;
        }
#ifdef TASK_VM_INFO_REV5_COUNT
        task_vm_info_data_t vm{};
        count = TASK_VM_INFO_REV5_COUNT;
        if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&vm), &count) == KERN_SUCCESS) {
            result.compressedBytes = vm.compressed;
            if (count >= TASK_VM_INFO_REV5_COUNT) result.decompressions = vm.decompressions;
        }
#endif
        return result;
    }

    void printSince(const TaskEvents &before) const {
        auto delta = [](int64_t a, int64_t b) { return a >= 0 && b >= a ? b - a : -1; };
        std::cout << " task_faults=" << delta(before.faults, faults)
                  << " task_pageins=" << delta(before.pageins, pageins)
                  << " task_decompressions=" << delta(before.decompressions, decompressions)
                  << " task_compressed_bytes=" << compressedBytes;
    }
};
#endif

struct RenderCounts {
    size_t routeVisits = 0, wetRouteVisits = 0, lanes = 0;
    int acquired = 0, pageChanges = 0;
    bool switched = false;
    bool operator==(const RenderCounts &) const = default;
};

struct TimedBlock {
    double work = 0, cpuMs = 0, wallMs = 0, controlWallMs = 0, controlCpuMs = 0;
    size_t frame = 0, advanced = 0, pageFrames = 0, routes = 0;
    RenderCounts counts;
#if JUCE_MAC
    TaskEvents before, after;
#endif
};

void reportControls(const std::vector<TimedBlock> &blocks, const String &scene, bool early) {
    if (blocks.empty()) return;
    const auto stage = early ? "startup" : "playback";
    auto summary = [&](double TimedBlock::*clock) {
        std::vector<ControlSummary::Sample> samples;
        samples.reserve(blocks.size());
        for (const auto &b : blocks) samples.push_back({b.*clock, b.work});
        return ControlSummary(std::move(samples));
    };
    const auto wall = summary(&TimedBlock::controlWallMs), cpu = summary(&TimedBlock::controlCpuMs);
    std::cout << "control scene=" << scene << " stage=" << stage << " blocks=" << blocks.size()
              << " wall_median_ms=" << wall.medianMs << " wall_p99_x=" << wall.ratio(wall.p99Ms)
              << " wall_max_x=" << wall.ratio(wall.maxMs) << " cpu_median_ms=" << cpu.medianMs
              << " cpu_p99_x=" << cpu.ratio(cpu.p99Ms) << " cpu_max_x=" << cpu.ratio(cpu.maxMs)
              << " gated_gt0.5=" << wall.heavyBlocks << " adjacent_wall_gt2x=" << wall.heavyWithSlowControl
              << " adjacent_cpu_gt2x=";
    if (cpu.medianMs > 0.) std::cout << cpu.heavyWithSlowControl;
    else std::cout << "unavailable";
    std::cout << '\n';

    std::vector<size_t> order(blocks.size());
    std::iota(order.begin(), order.end(), size_t{0});
    const auto top = std::min<size_t>(8, blocks.size());
    std::partial_sort(order.begin(), order.begin() + top, order.end(), [&](auto i, auto j) {
        if (blocks[i].work == blocks[j].work) return i < j;
        return blocks[i].work > blocks[j].work;
    });
    for (size_t rank = 0; rank < top; ++rank) {
        const auto i = order[rank];
        const auto &b = blocks[i];
        std::cout << scene << ' ' << stage << "_block=" << i << " work_ratio=" << b.work << " cpu_ms=" << b.cpuMs
                  << " wall_ms=" << b.wallMs << " control_wall_x=" << wall.ratio(b.controlWallMs)
                  << " control_cpu_x=" << cpu.ratio(b.controlCpuMs)
                  << " work_diff_prev=" << (i ? int(b.counts != blocks[i - 1].counts) : -1)
                  << " work_diff_next=" << (i + 1 < blocks.size() ? int(b.counts != blocks[i + 1].counts) : -1)
                  << " frame=" << b.frame << " advanced=" << b.advanced << " scene_switched=" << b.counts.switched
                  << " routes=" << b.routes << " route_visits=" << b.counts.routeVisits
                  << " wet_route_visits=" << b.counts.wetRouteVisits << " lane_visits=" << b.counts.lanes
                  << " pages_acquired=" << b.counts.acquired << " page_changes=" << b.counts.pageChanges;
        if (b.pageFrames && b.advanced)
            std::cout << " first_page=" << b.frame / b.pageFrames << " last_page=" << (b.frame + b.advanced - 1) / b.pageFrames
                      << " frame_in_page=" << b.frame % b.pageFrames;
#if JUCE_MAC
        if (early) b.after.printSince(b.before);
#endif
        std::cout << '\n';
    }
}

struct Resources {
    std::atomic<bool> stop{false}, sampleError{false};
    std::atomic<int> maximum{0};
    File root;
    std::atomic<uint64_t> peakCache{0};
    const int initial = descriptors();
    explicit Resources(File directory) : root(std::move(directory)) {}
    String counts() const {
#if JUCE_WINDOWS
        return " max_fds=n/a max_process_handles=" + String(maximum.load()) + " initial_process_handles=" + String(initial);
#else
        return " max_fds=" + String(maximum.load());
#endif
    }
    void sampleDisk() {
        uint64_t bytes = 0;
        for (auto &path : root.findChildFiles(File::findFilesAndDirectories, false)) {
            if (path.getFileName() == "Session")
                bytes += fileBytes(path.getChildFile("Report"));
            else
                bytes += path.isDirectory() ? fileBytes(path) : uint64_t(path.getSize());
        }
        auto old = peakCache.load();
        while (bytes > old && !peakCache.compare_exchange_weak(old, bytes)) {
        }
    }
    std::thread sampler{[this] {
        unsigned tick = 0;
        while (!stop) {
            if (tick++ % 25 == 0) sampleDisk();
            int count = descriptors();
            if (count < 0) sampleError = true;
            maximum = std::max(maximum.load(), count);
            juce::Thread::sleep(10);
        }
    }};
    ~Resources() {
        stop = true;
        sampler.join();
    }
};

var fields(std::initializer_list<std::pair<const char *, var>> pairs) {
    auto result = object();
    for (auto &[key, v] : pairs)
        put(result, key, v);
    return result;
}

class CallbackClock {
  public:
    void wait(size_t frame) {
        auto deadline = origin + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(frame / double(rate)));
#if JUCE_WINDOWS
        if (timer) {
            LARGE_INTEGER due;
            due.QuadPart = -std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - Clock::now()).count() / 100;
            if (due.QuadPart >= 0) return;
            if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) &&
                WaitForSingleObject(timer, INFINITE) == WAIT_OBJECT_0) return;
        }
#endif
        std::this_thread::sleep_until(deadline);
    }
#if JUCE_WINDOWS
    ~CallbackClock() { if (timer) CloseHandle(timer); }
#endif
  private:
    using Clock = std::chrono::steady_clock;
    Clock::time_point origin = Clock::now();
#if JUCE_WINDOWS && defined(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION)
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                          TIMER_MODIFY_STATE | SYNCHRONIZE);
#elif JUCE_WINDOWS
    HANDLE timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
#endif
};

class OfflineAudioThread final : public juce::Thread {
  public:
    explicit OfflineAudioThread(std::function<void()> callback)
        : Thread("Mixer offline device"), work(std::move(callback)) {}
    std::future<void> begin() {
        auto complete = work.get_future();
#if JUCE_WINDOWS
        if (!startThread(Priority::highest)) throw std::runtime_error("Cannot start offline audio thread");
#else
        const auto period = 1000. * quantum / rate;
        auto options = RealtimeOptions{}.withPeriodMs(period).withProcessingTimeMs(period / 3)
                                        .withMaximumProcessingTimeMs(period * 2 / 3);
        if (!startRealtimeThread(options) && !startThread(Priority::highest))
            throw std::runtime_error("Cannot start offline audio thread");
#endif
        return complete;
    }
    ~OfflineAudioThread() override { waitForThreadToExit(-1); }

  private:
    std::packaged_task<void()> work;
    void run() override {
#if JUCE_WINDOWS
        DWORD task = 0;
        auto handle = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
        if (handle) AvSetMmThreadPriority(handle, AVRT_PRIORITY_NORMAL);
        std::cout << "offline_audio_priority=" << (handle ? "MMCSS Pro Audio" : "highest") << std::endl;
        work();
        if (handle) AvRevertMmThreadCharacteristics(handle);
#else
        std::cout << "offline_audio_priority=" << (isRealtime() ? "realtime" : "highest") << std::endl;
        work();
#endif
    }
};

var writeWave(const File &path, int track, int seconds, int channels) {
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream = path.createOutputStream();
    require(stream != nullptr, "Cannot create stress stem");
    auto writer = wav.createWriterFor(
        stream,
        juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(channels).withBitsPerSample(24));
    require(writer != nullptr, "Cannot initialise WAV");
    auto stem = fixture::stems[track % std::size(fixture::stems)];
    stem.hz *= 1. + .0007 * track;
    juce::Random noise(941 + track);
    juce::AudioBuffer<float> beat(channels, rate);
    for (int i = 0; i < rate; ++i) {
        double t = double(i) / rate;
        double x = fixture::sample(stem, t, noise.nextDouble() * 2 - 1);
        x += .006 * std::sin(2 * std::numbers::pi * 60 * t);
        beat.setSample(0, i, float(x));
        if (channels == 2)
            beat.setSample(1, i, float(.78 * x + .08 * std::sin(2 * std::numbers::pi * stem.hz * t)));
    }
    for (int s = 0; s < seconds; ++s) {
        checkSignal();
        require(writer->writeFromAudioSampleBuffer(beat, 0, rate), "Cannot write stress WAV");
    }
    require(writer->flush(), "Stress WAV flush failed");
    constexpr int bins = 2000;
    std::array<juce::Range<float>, bins> peaks;
    for (int i = 0; i < bins; ++i) {
        peaks[i] = beat.findMinMax(0, i * (rate / bins), rate / bins);
        if (channels == 2) peaks[i] = peaks[i].getUnionWith(beat.findMinMax(1, i * (rate / bins), rate / bins));
    }
    juce::Array<var> low, high;
    for (int i = 0; i < bins; ++i) {
        auto start = int(int64_t(i) * seconds % bins);
        auto range = peaks[start];
        for (int j = 1; j < std::min(seconds, bins); ++j)
            range = range.getUnionWith(peaks[(start + j) % bins]);
        low.add(range.getStart());
        high.add(range.getEnd());
    }
    return fields({{"waveMin", low}, {"waveMax", high}});
}

struct Fixture {
    Session session;
    Review review;
    std::map<String, var> analysis;
    Settings settings;
    var state = object();
    Fixture(File root, int count, int seconds) : settings(Settings::load(root.getChildFile("profile"))) {
        session.source = session.trackRoot = root.getChildFile("Session");
        require(session.source.createDirectory().wasOk(), "Cannot create session");
        auto bundle = fixture::vst3Bundle("QianZouProbe");
        auto scan = scanVst(bundle, settings);
        require(scan["entries"].size() > 0, "QianZouProbe scan failed: " + scan["error"].toString());
        auto probe = scan["entries"][0].clone();
        put(probe, "os", 4);
        auto saturation = baoHeQiSlot();
        put(saturation, "os", 4);
        auto bank = saturation["A"];
        put(bank, "drive", 30.);
        put(bank, "tone", 12.);
        put(bank, "output", 12.);
        auto alternate = bank.clone();
        put(alternate, "character", "Firm");
        put(saturation, "B", alternate);
        put(saturation, "bank", "B");
        auto chain = xiaoGuoQiChuanJieDefaults();
        put(chain, "enabled", true);
        put(chain, "gainIn", 24.);
        put(chain, "tail", 20.);
        put(chain, "inputMode", "By hits");
        auto mapping = fields({{"slot", 0}, {"param", "$gain"}, {"min", 0.}, {"max", 24.}});
        put(chain, "macros", juce::Array<var>{fields({{"value", 1.}, {"maps", juce::Array<var>{mapping}}})});
        put(chain, "plugins", juce::Array<var>{saturation});
        put(chain, "bands",
            juce::Array<var>{fields({{"slot", 0}, {"hz", 1700.}, {"db", 24.}, {"q", 12.}, {"match", true}})});
        auto withProbe = chain.clone();
        put(withProbe, "plugins", juce::Array<var>{saturation, probe});
        auto entry = fields({{"enabled", true}, {"hunYinQi", true}, {"type", "Electric guitar"}});
        for (auto key :
             {"hpf", "lpf", "dc", "hum", "zaoYinMen", "quChuJingYin", "gain", "dengHuaQi", "xiaoFengQi", "duiQi"})
            put(entry, key, fields({{"enabled", true}}));
        for (auto key : {"hpf", "lpf"}) {
            auto op = entry[key];
            put(op, "slope", 48);
            put(op, "phase", "Zero");
            put(op, "hz", String(key) == "hpf" ? 50. : 18000.);
        }
        auto eq = entry["dengHuaQi"];
        for (auto key : {"low", "mid", "high"})
            put(eq, key, 15.);
        for (auto key : {"gongZhenYiZhi", "quChiYin", "quPenMai"})
            put(eq, key, true);
        put(eq, "gongZhenYiZhiDb", 24.);
        put(eq, "quChiYinDb", 12.);
        put(eq, "quPenMaiDb", 24.);
        put(eq, "voice", true);
        put(eq, "tone", 150.);
        put(eq, "fix", 150.);
        auto leveler = tiaoPingQiSettings("Firm");
        put(leveler, "enabled", true);
        put(leveler, "range", 24.);
        put(leveler, "breaths", 18.);
        put(leveler, "wordUp", 100.);
        put(leveler, "wordDown", 100.);
        put(entry, "tiaoPingQi", leveler);
        auto gate = entry["zaoYinMen"];
        put(gate, "range", 90.);
        put(gate, "hold", 1500.);
        put(gate, "release", 2000.);
        put(gate, "lookahead", 50.);
        put(gate, "threshold", -52.);
        put(gate, "attack", 100.);
        put(gate, "hysteresis", 18.);
        put(gate, "ratio", 100.);
        put(gate, "detectHP", 3000.);
        put(gate, "detectLP", 22000.);
        auto clip = entry["xiaoFengQi"];
        put(clip, "shave", 10.);
        put(clip, "peakMatch", true);
        auto gain = entry["gain"];
        put(gain, "measure", "LUFS");
        put(gain, "target", 0.);
        put(gain, "ceiling", 0.);
        put(gain, "sameMics", true);
        auto hum = entry["hum"];
        put(hum, "hz", 60);
        juce::Array<var> rows;
        for (int i = 0; i < count; ++i) {
            auto name = "Take " + String(i + 1) + ".wav";
            auto file = session.source.getChildFile(name);
            int channels = 1 + i % 2;
            auto waveform = writeWave(file, i, seconds, channels);
            session.tracks.add(name);
            auto overrides = entry.clone();
            put(overrides, "xiaoGuoQiChuanJie", i == 0 ? withProbe : chain);
            put(state, name, overrides);
            auto event = fields({{"start", .1}, {"end", .22}, {"strength", 24.}, {"hz", 6800.}});
            auto pop = event.clone();
            put(pop, "hz", 73.);
            analysis[name] = fields({{"rate", rate},
                                     {"channels", channels},
                                     {"samples", (juce::int64)rate * seconds},
                                     {"pcmHash", juce::SHA256(file).toHexString()},
                                     {"size", file.getSize()},
                                     {"mtime", file.getLastModificationTime().toMilliseconds()},
                                     {"activity", 90.},
                                     {"rms", -20.},
                                     {"humHz", 60},
                                     {"humDb", -45.},
                                     {"resonances", juce::Array<var>{fields({{"hz", 1300.}, {"db", 12.}})}},
                                     {"sibilants", juce::Array<var>{event}},
                                     {"plosives", juce::Array<var>{pop}}});
            overlayProperties(analysis[name], waveform);
            rows.add(
                fields({{"original", name},
                        {"path", name},
                        {"output", name},
                        {"channels", channels},
                        {"rms", -20.},
                        {"stripped", true},
                        {"clips", clipListData({{0., double(seconds), .005, .005}})},
                        {"levelEnvelope", juce::Array<var>{juce::Array<var>{0., -1.}, juce::Array<var>{1., 2.}}}}));
        }
        session.references.add("Reference.wav");
        writeWave(session.source.getChildFile(session.references[0]), 12, seconds, 2);
        auto manifest = fields({{"rate", rate},
                                {"lengthSamples", (juce::int64)rate * seconds},
                                {"outputs", rows},
                                {"referencePath", session.references[0]}});
        require(saveJson(session.source.getChildFile("Report/report.json"), manifest),
                "Cannot create rendered manifest");
        put(state, "hunYinQi", fields({{"start", 0.}, {"length", double(seconds)}}));
        review = qianzou::review(session, analysis, {}, state);
        auto id = addCopy(state, review, review.tracks.front(), true, true);
        auto copy = state.getProperty(id, {});
        put(copy, "kuanDu",
            fields({{"enabled", true},
                    {"mode", "Chorus"},
                    {"voices", 3},
                    {"depth", 8.},
                    {"delay", 45.},
                    {"rate", 2.},
                    {"amount", 100.},
                    {"low", 1000.},
                    {"high", 20000.}}));
        put(copy, "xiaoGuoQiChuanJie", chain);
        put(state, id, copy);
        applyPlans(review, session, state);
        for (size_t i = 0; i < review.tracks.size(); ++i) {
            auto &track = review.tracks[i];
            auto enable = [&](String key, var controls) {
                put(controls, "enabled", true);
                put(track.plan, key, fields({{"value", controls}, {"proposed", controls.clone()}}));
            };
            auto align = fields({{"ms", 100.}, {"phaseHz", 110.}, {"invert", true}, {"offered", true}});
            if (i % 16 == 3) {
                put(align, "vocal", true);
                put(align, "amount", 100.);
                put(align, "tolerance", 160.);
                put(align, "map", juce::Array<var>{juce::Array<var>{.12, .16}, juce::Array<var>{.3, .31}});
            }
            enable("duiQi", align);
            enable("kuanDu", copy["kuanDu"].clone());
            if (count > 1) {
                auto ref = session.tracks[track.sourceName() == session.tracks[0] ? 1 : 0];
                juce::Array<var> guides{fields({{"name", ref}, {"spill", .5}})};
                if (i == 0 && count >= 4) guides.add(fields({{"name", session.tracks[3]}, {"spill", .25}}));
                enable("quLouYin",
                       fields({{"amount", 100.}, {"sessionOn", true}, {"offered", true}, {"references", guides}}));
            }
            if (i == 0 && count >= 3) {
                put(track.plan, "joinTrack", session.tracks[2]);
                put(track.plan, "joinGain", .95);
            }
            if (int(track.data["channels"]) == 2) {
                enable("polarity", object());
                if (i % 4 == 1) enable("mono", object());
            }
            for (auto key : {"dc", "hum", "hpf", "lpf", "zaoYinMen", "quChuJingYin", "tiaoPingQi", "dengHuaQi",
                             "xiaoFengQi", "gain", "duiQi", "xiaoGuoQiChuanJie"})
                require(enabled(track.plan[key]), "Inactive stress operation: " + track.name + " / " + key);
            require(count == 1 || enabled(track.plan["quLouYin"]), "Inactive bleed reduction");
            require(enabled(track.plan["kuanDu"]), "Inactive width processing");
        }
    }
};
}

class MixerStress final : private juce::Timer {
  public:
    MixerStress(Fixture &f, Style &s, bool rendered, StressTiming limits)
        : fixture(f), style(s), rough(rendered), timing(limits) {}
    void begin() {
        if (!rough) {
            owner = std::make_unique<Workbench>(style, fixture.settings);
            owner->opened.session = fixture.session;
            owner->opened.result = fixture.review;
            owner->opened.state = fixture.state.clone();
            owner->opened.data = fixture.analysis;
            owner->analysed = true;
            owner->setSize(1280, 800);
            owner->rebuild(fixture.session.tracks[0]);
        }
        processStart = processSeconds();
        start = lastTick = lastProgress = lastReport = now();
        lastCpu = threadMs();
        auto context = owner
                           ? owner->editorContext()
                           : EditorContext{style, fixture.session, fixture.review, fixture.settings, fixture.state};
        context.rendered = fixture.session.source;
        panel = std::make_unique<HunYinQiPanel>(std::move(context), rough ? Page::cuHun : Page::hunYinQi);
        panel->setLookAndFeel(&style);
        panel->setSize(1280, 800);
        if (!rough) panel->desk.stretch = {0., panel->desk.duration};
        openMs = now() - start;
        observe(openMs, threadMs() - lastCpu, "construct");
        startTimer(10);
    }
    static juce::Button &powerButton(juce::Component &panel, const String &key) {
        for (auto *child : panel.getChildren())
            if (child->getName() == key)
                if (auto *button = dynamic_cast<juce::Button *>(child->getChildComponent(0))) return *button;
        throw std::runtime_error(("Missing processing control " + key).toStdString());
    }
    static juce::Button *buttonNamed(juce::Component &parent, const String &name) {
        for (auto *child : parent.getChildren()) {
            if (auto *b = dynamic_cast<juce::Button *>(child); b && b->getButtonText() == name) return b;
            if (auto *b = buttonNamed(*child, name)) return b;
        }
        return nullptr;
    }
    void workbenchActions() {
        auto &f = fixture;
        Workbench w(style, f.settings);
        w.opened.session = f.session;
        w.opened.result = f.review;
        w.opened.state = f.state.clone();
        w.opened.data = f.analysis;
        w.analysed = true;
        w.setSize(1280, 800);
        const auto id = f.session.tracks[0];
        w.rebuild(id);
        {
            auto editor = makeXiaoGuoQiChuanJieEditor(w.editorContext(), Page::xiaoGuoQiChuanJie);
            auto *bypass = buttonNamed(*editor, "Bypass");
            require(bypass && bypass->onClick, "Missing FX editor bypass");
            auto prior = bypass->getToggleState();
            for (auto on : {!prior, prior})
                action("editor.bypass", [&] { bypass->onClick(); }, [&] { return bypass->getToggleState() == on; });
        }
        auto menu = [&](const String &track, const String &title) {
            auto choices = w.makeTrackMenu(track);
            juce::PopupMenu::MenuItemIterator item(choices, false);
            while (item.next())
                if (item.getItem().text == title && item.getItem().action) {
                    item.getItem().action();
                    return;
                }
            throw std::runtime_error(("Missing command " + title).toStdString());
        };
        auto absent = [&](const String &track) {
            for (int i = 0; auto *row = w.table.at(i); ++i)
                if (row->name == track) return false;
            return true;
        };
        auto expected = w.opened.state.clone();
        auto entry = expected.getProperty(id, {});
        auto op = [&](String name, bool on) {
            auto controls = copyObject(w.opened.state.getProperty(id, {})[juce::Identifier(name)]);
            put(controls, "enabled", on);
            action(
                "workbench." + name, [&] { (on ? w.table.operation : w.inspector.edit)(id, name, controls); },
                [&] {
                    return enabled(w.track(id)->plan[juce::Identifier(name)]) == on &&
                           powerButton(w.inspector, name).getToggleState() == on;
                });
            for (auto &t : w.opened.result.tracks)
                if (t.name == id || (name == "hpf" && t.sourceGroup == w.track(id)->sourceGroup &&
                                     types()[w.track(id)->classification.type].name != "Kick")) {
                    auto other = expected.getProperty(t.name, {});
                    put(other, name, controls);
                }
        };
        for (auto key : {"xiaoGuoQiChuanJie", "hpf", "zaoYinMen", "dengHuaQi"}) {
            op(key, false);
            op(key, true);
        }
        for (int i = 0; i < 8; ++i)
            op("xiaoGuoQiChuanJie", (i % 2) == 1);
        auto *warning = warningOf(*w.track(id), "Hum");
        require(warning != nullptr, "Missing selectable hum warning");
        WarningRow row{id, {}, *warning};
        action(
            "workbench.warning", [&] { w.toggleWarning(row, false); },
            [&] { return !warningOf(*w.track(id), "Hum")->checked; });
        put(entry, "fix_Hum", false);
        action(
            "workbench.include", [&] { w.table.change(id, number, false); }, [&] { return !w.track(id)->enabled; });
        put(entry, "enabled", false);
        action(
            "workbench.mixer", [&] { w.table.change(id, hunYinQi, false); },
            [&] { return !w.track(id)->hunYinQi; });
        put(entry, "hunYinQi", false);
        action(
            "workbench.hide", [&] { menu(id, "Hide track"); }, [&] { return w.track(id)->hidden && absent(id); });
        put(entry, "hidden", true);
        auto copy = std::find_if(w.opened.result.tracks.begin(), w.opened.result.tracks.end(),
                                 [](auto &t) { return t.fxCopy; });
        require(copy != w.opened.result.tracks.end(), "Missing FX copy");
        auto copyId = copy->name;
        for (auto key : StringArray{copyId, id}) {
            action(
                key == id ? "workbench.remove_track" : "workbench.remove_copy",
                [&] { menu(key, key == id ? "Remove track" : "Remove this copy"); },
                [&] { return w.track(key)->removed && absent(key); });
            auto other = expected.getProperty(key, {});
            put(other, "removed", true);
        }
        require(!w.planning.valid() && w.replanPending, "Burst queued a full replan inside an action");
        w.saves.flush();
        auto comparison = f.settings.home.getChildFile("expected.json");
        require(saveState(comparison, expected) &&
                    comparison.hasIdenticalContentTo(stateFile(f.settings, f.session)),
                "Final saved Workbench decisions differ from the edits");
        comparison.deleteFile();
    }
    void action(const String &name, const std::function<void()> &perform,
                const std::function<bool()> &visible) {
#if JUCE_MAC
        const bool reportMemory = name == "mixer.remove";
        auto before = reportMemory ? TaskEvents::sample() : TaskEvents{};
#endif
        auto cpu = threadMs();
        auto t = now();
        perform();
        auto elapsed = now() - t;
        bool applied = visible();
        auto reflected = now() - t;
        auto work = threadMs() - cpu;
#if JUCE_MAC
        auto after = reportMemory ? TaskEvents::sample() : TaskEvents{};
#endif
        std::cout << "action=" << name << " handler_ms=" << elapsed << " visible_ms=" << reflected
                  << " cpu_ms=" << work;
#if JUCE_MAC
        if (reportMemory) after.printSince(before);
#endif
        std::cout << std::endl;
        observeAction(name, reflected, work);
        require(applied, "Action did not update the visible model synchronously: " + name);
    }
    std::function<void()> done;
    String finish() {
        for (auto *job : {&earlyAudio, &audio, &savedState}) {
            if (!job->valid()) continue;
            try { job->get(); }
            catch (const std::exception &e) { error += (error.isEmpty() ? String{} : "\n") + e.what(); }
        }
        device.reset();
        earlyDevice.reset();
        preparationTickMs = panel->longestPreparationTickMs;
        publicationMs = panel->longestPublicationMs;
        auto at = now();
        auto cpu = threadMs();
        panel.reset();
        owner.reset();
        closeMs = now() - at;
        observe(closeMs, threadMs() - cpu, "close");
        return error;
    }
    double processStart = 0, preparationCpuPercent = 0;
    double first = 0, firstAfter = 0, full = 0, stall = 0, openMs = 0, closeMs = 0,
           renderSeconds = 0, preparationTickMs = 0, publicationMs = 0;
    const char *stallStage = "open";
    size_t underruns = 0, earlyUnderruns = 0;
    CallbackTiming startup, playback;
    std::vector<TimedBlock> startupBlocks, playbackBlocks;
    Limits limits;
    double stallCpu = 0, maxMessageCpu = 0, controlMs = 0, controlCpuMs = 0, previewMs = 0, paintMs = 0;
    double slowCpuGap = 0;
    const char *slowControl = "";

  private:
    Fixture &fixture;
    Style &style;
    bool rough, edited = false, matching = false;
    StressTiming timing;
    double lastCpu = 0;
    enum class EditStep { controls, preview, paint } editStep = EditStep::controls;
    int edits = 0;
    unsigned editGeneration = 0;
    int lastChannels = 0;
    size_t lastReady = 0;
    double start = 0, lastTick = 0, lastProgress = 0, lastReport = 0;
    const char *stage = "open to first timer";
    String error;
    std::unique_ptr<Workbench> owner;
    std::unique_ptr<HunYinQiPanel> panel;
    std::unique_ptr<OfflineAudioThread> device;
    std::future<void> audio, earlyAudio, savedState;
    std::unique_ptr<OfflineAudioThread> earlyDevice;

    void observeAction(const String &name, double wall, double cpu) {
        if (timing.enforceLimits && !timing.within(wall, cpu, 100., 500.)) {
            limits.maximum(name + ".wall_ms", wall, timing.sharedRunner ? 500. : 100.);
            if (timing.sharedRunner && wall > 100.) limits.maximum(name + ".cpu_ms", cpu, 100.);
        }
    }
    void observe(double elapsed, double cpu, const char *operation) {
        if (cpu > 250.) slowCpuGap = std::max(slowCpuGap, elapsed);
        maxMessageCpu = std::max(maxMessageCpu, cpu);
        if (elapsed <= stall) return;
        stall = elapsed;
        stallCpu = cpu;
        stallStage = operation;
        if (elapsed > 250.)
            std::cerr << (rough ? "cuHun" : "Mixer") << " message stall in " << operation << " after "
                      << (now() - start) * .001 << " s: " << elapsed << " ms, thread CPU " << cpu << " ms\n";
    }
    void preview(int deviceRate = rate, bool requireSound = false) {
        auto &player = panel->player;
        player.prepareToPlay(quantum, deviceRate);
        player.seek(panel->section->stretch.start);
        player.running = true;
        juce::AudioBuffer<float> bus(2, quantum);
        player.audioDeviceIOCallbackWithContext(nullptr, 0, bus.getArrayOfWritePointers(), 2, quantum, {});
        player.stop();
        if (requireSound) require(bus.getMagnitude(0, quantum) > 0, "First playable buffer is silent");
        require(player.position() > panel->section->stretch.start, "Preview did not advance");
    }
    void render(const std::shared_ptr<const HunYinQiSection> &section, bool early = false) {
        auto &player = panel->player;
        auto frames = early ? std::min<size_t>(2 * rate, section->ready) : section->ready;
        if (!early) renderSeconds = frames / double(rate);
        player.prepareToPlay(quantum, rate);
        player.seek(section->stretch.start);
        player.running = true;
        juce::AudioBuffer<float> bus(2, quantum);
        double energy = 0;
        auto &times = early ? startup : playback;
#if JUCE_WINDOWS
        DWORD adjustment = 0, increment = 0;
        BOOL disabled = FALSE;
        require(GetSystemTimeAdjustment(&adjustment, &increment, &disabled), "Cannot read Windows CPU clock increment");
        const double cpuClockTickMs = double(increment) * .0001;
#else
        constexpr double cpuClockTickMs = 0.;
#endif
        static const int controlIterations = calibrateControl();
        volatile std::uint32_t controlState = 1;
        auto &blocks = early ? startupBlocks : playbackBlocks;
        blocks.reserve((frames + quantum - 1) / quantum);
        CallbackClock cadence;
        size_t pos = 0, elapsedFrames = 0;
        HunYinQiPlayer::RenderTrace trace;
        juce::ScopedValueSetter tracing(player.renderTrace, &trace);
        double lastAdvance = now();
        while (pos < frames) {
            checkSignal();
            int n = int(std::min<size_t>(quantum, frames - pos));
            TimedBlock block;
            const auto priorScene = reinterpret_cast<uintptr_t>(player.active);
            trace.acquired = trace.pageChanges = 0;
            trace.routeVisits = trace.wetRouteVisits = trace.laneVisits = 0;
#if JUCE_MAC
            if (early) block.before = TaskEvents::sample();
#endif
            auto cpu = threadMs();
            auto at = now();
            player.audioDeviceIOCallbackWithContext(nullptr, 0, bus.getArrayOfWritePointers(), 2, n, {});
            auto elapsed = now() - at;
            auto cpuMs = threadMs() - cpu;
#if JUCE_MAC
            if (early) block.after = TaskEvents::sample();
#endif
            auto reached = size_t(std::llround((player.position() - section->stretch.start) * rate));
            const auto controlCpu = threadMs();
            const auto controlAt = now();
            runControl(controlIterations, controlState);
            block.controlWallMs = now() - controlAt;
            block.controlCpuMs = threadMs() - controlCpu;
            require(reached >= pos && reached <= pos + n, "Unexpected playback position");
            auto work = times.record({elapsed, cpuMs, 1000. * n / rate}, cpuClockTickMs, 1000. * (pos + n - reached) / rate);
            block.work = work;
            block.cpuMs = cpuMs;
            block.wallMs = elapsed;
            block.frame = pos;
            block.advanced = reached - pos;
            block.counts = {trace.routeVisits, trace.wetRouteVisits, trace.laneVisits, trace.acquired, trace.pageChanges,
                            reinterpret_cast<uintptr_t>(player.active) != priorScene};
            if (const auto *scene = player.active) {
                block.routes = scene->routing->meters.size();
                if (scene->section->pages) block.pageFrames = scene->section->pages->pageFrames;
            }
            blocks.push_back(block);
            if (reached != pos + n) ++(early ? earlyUnderruns : underruns);
            if (reached > pos) lastAdvance = now();
            auto stalled = now() - lastAdvance;
            if (stalled >= 5000.)
                throw std::runtime_error(("playback_stall_ms=" + String(stalled) + " limit<5000 at frame " +
                                          String(juce::int64(pos))).toStdString());
            pos = reached;
            energy += bus.getRMSLevel(0, 0, n);
            elapsedFrames += n;
            cadence.wait(elapsedFrames);
        }
        player.stop();
        require(energy > 0 && std::isfinite(energy), "Silent or nonfinite offline render");
    }
    void timerCallback() override {
        double t = now();
        try {
            auto cpu = threadMs();
            observe(t - lastTick, cpu - lastCpu, stage);
            lastCpu = cpu;
            lastTick = t;
            checkSignal();
            require(panel->preparationError.isEmpty(), panel->preparationError);
            auto channels = panel->jobs->channelsPrepared.load();
            size_t ready = panel->section ? panel->section->ready : 0;
            if (channels != lastChannels || ready != lastReady || panel->player.playing()) lastProgress = t;
            if (t - lastReport >= 30000.) {
                std::cout << (rough ? "cuHun" : "Mixer") << " stage=" << stage
                          << " elapsed_s=" << (t - start) / 1000. << " after_routes=" << channels
                          << " position_s=" << panel->player.position() << " peak_rss_bytes=" << peakBytes()
                          << std::endl;
                lastReport = t;
            }
            lastChannels = channels;
            lastReady = ready;
            auto timeoutMs = std::max(300., panel->desk.duration * 3.) * 1000.;
            if (t - lastProgress >= timeoutMs)
                throw std::runtime_error((String(stage) + " no_progress_ms=" + String(t - lastProgress) +
                                          " limit<" + String(timeoutMs)).toStdString());
            if (edited) {
                stage = "FX review";
                if (panel->generation == editGeneration || panel->launched != panel->generation) return;
                auto controls = value(panel->review.tracks.front().plan["xiaoGuoQiChuanJie"]);
                require(std::abs(double(controls["macro1"]) - .9) < .001, "FX edit did not reach the mixer review");
                if (!savedState.valid()) {
                    auto firstId = fixture.review.tracks.front().name;
                    bool saved = false;
                    action(
                        "mixer.save", [&] { saved = panel->apply(); },
                        [&] {
                            return saved && std::abs(double(owner->opened.state.getProperty(
                                                         firstId, {})["xiaoGuoQiChuanJie"]["macro1"]) -
                                                     .9) < .001;
                        });
                    savedState = std::async(std::launch::async, [this, firstId] {
                        owner->saves.flush();
                        auto state = juce::JSON::parse(stateFile(fixture.settings, fixture.session));
                        auto copy = std::find_if(fixture.review.tracks.begin(), fixture.review.tracks.end(),
                                                 [](auto &t) { return t.fxCopy; });
                        require(copy != fixture.review.tracks.end() &&
                                    bool(state.getProperty(copy->name, {})["removed"]),
                                "Mixer copy removal was not saved");
                        if (fixture.session.tracks.size() > 1)
                            require(bool(state.getProperty(
                                        fixture.session.tracks[fixture.session.tracks.size() - 1], {})["removed"]),
                                    "Mixer removal was not saved");
                        require(std::abs(double(state.getProperty(firstId, {})["xiaoGuoQiChuanJie"]["macro1"]) -
                                         .9) < .001,
                                "Mixer FX edit was not saved");
                    });
                    return;
                }
                if (savedState.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
                savedState.get();
                stopTimer();
                done();
                return;
            }
            stage = "preparation";
            if (!panel->section) return;
            require(panel->section->xiaoGuoQiChuanJieNotice.isEmpty(), panel->section->xiaoGuoQiChuanJieNotice);
            if (!first && panel->player.next.load()) {
                preview(rate, true);
                first = (now() - start) * .001;
                std::cout << (rough ? "cuHun" : "Mixer") << " first_audio_s=" << first << std::endl;
            }
            if (!rough && !earlyDevice) {
                auto n = int(panel->desk.channels.size()) - 1;
                panel->moveFader(n, .1, true);
                panel->listen(n, true);
                panel->listen(n, true);
                earlyDevice = std::make_unique<OfflineAudioThread>(
                    [this, section = panel->section] { render(section, true); });
                earlyAudio = earlyDevice->begin();
            }
            if (earlyAudio.valid() && earlyAudio.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                earlyAudio.get();
                reportControls(startupBlocks, "Mixer", true);
                std::cout << "Mixer initial_playback_s=" << std::min(2., panel->desk.duration)
                          << " early_underruns=" << earlyUnderruns << " early_worst_block_x="
                          << (startup.worstWall ? 1. / startup.worstWall : 0.) << std::endl;
            }
            if (!firstAfter && (rough || !panel->section->processed.empty())) {
                auto &sec = *panel->section;
                int pin = -1;
                auto frame = size_t(std::clamp((panel->player.position() - sec.stretch.start) * sec.rate, 0.,
                                               double(sec.ready ? sec.ready - 1 : 0)));
                auto *block = sec.pages ? sec.pages->acquire(frame / sec.pages->pageFrames, pin, false)
                                        : sec.blocks.front().get();
                bool after = block && std::any_of(block->stems.begin(), block->stems.end(),
                                                  [](auto &s) { return !s.after.empty(); });
                if (sec.pages) sec.pages->release(pin);
                if (after) {
                    firstAfter = (now() - start) * .001;
                    std::cout << (rough ? "cuHun" : "Mixer") << " first_after_s=" << firstAfter << std::endl;
                }
            }
            if (panel->filling() || panel->published != panel->generation || !first) return;
            if (!full) {
                full = (now() - start) * .001;
                preparationCpuPercent = 100. * (processSeconds() - processStart) / full;
                std::cout << (rough ? "cuHun" : "Mixer") << " prepared " << panel->desk.channels.size()
                          << " routes in " << full << " s" << std::endl;
            }
            if (earlyAudio.valid()) return;
            int count = int(panel->desk.channels.size());
            require(count >= fixture.session.tracks.size(), "Missing mixer routes");
            require(panel->section->blocks.front()->stems.size() >= size_t(count), "Missing playback stems");
            if (edits < std::min(64, count)) {
                if (editStep == EditStep::preview) {
                    stage = "audio preview";
                    auto at = now();
                    preview(edits % 4 == 0 ? 44100 : rate);
                    previewMs = std::max(previewMs, now() - at);
                    if (edits % 8 == 0) editStep = EditStep::paint;
                    else { ++edits; editStep = EditStep::controls; }
                    return;
                }
                if (editStep == EditStep::paint) {
                    stage = "panel snapshot";
                    auto at = now();
                    require(panel->createComponentSnapshot(panel->getLocalBounds()).isValid(), "Mixer paint failed");
                    paintMs = std::max(paintMs, now() - at);
                    ++edits;
                    editStep = EditStep::controls;
                    return;
                }
                stage = "channel controls";
                auto control = [&](const char *name, auto perform) {
                    auto at = now(), cpuStart = threadMs();
                    perform();
                    auto wall = now() - at, work = threadMs() - cpuStart;
                    if (wall > controlMs) { controlMs = wall; slowControl = name; }
                    controlCpuMs = std::max(controlCpuMs, work);
                    observeAction(name, wall, work);
                };
                int i = edits * count / std::min(64, count);
                control("select", [&] { panel->select(i, {}, false); });
                control("fader", [&] { panel->moveFader(i, .25, true); });
                control("pan", [&] { panel->pan(i, (i % 5 - 2) * .35); });
                for (bool solo : {true, true, false, false})
                    control(solo ? "solo" : "mute", [&] { panel->listen(i, solo); });
                panel->monitor.after = rough || edits % 2;
                panel->monitor.yinLiangPiPei = !rough;
                control("scroll", [&] { panel->viewport.setViewPosition(i * panel->stripWidth, 0); });
                panel->monitor.ref = edits == 0;
                panel->realReference = true;
                control("monitor", [&] { panel->syncMonitor(); });
                editStep = EditStep::preview;
                return;
            }
            if (!audio.valid()) {
                stage = "reference match";
                if (!matching) {
                    std::cout << (rough ? "cuHun" : "Mixer") << " matching reference" << std::endl;
                    matching = true;
                    panel->realReference = false;
                    panel->refMatched = false;
                    panel->monitor.ref = true;
                    panel->sync(false);
                    return;
                }
                if (!panel->refMatched) return;
                preview();
                for (auto &channel : panel->desk.channels)
                    channel.mute = channel.solo = false;
                panel->monitor.ref = false;
                panel->monitor.after = true;
                panel->monitor.loop = false;
                panel->sync(false);
                std::cout << (rough ? "cuHun" : "Mixer") << " rendering playback" << std::endl;
                device =
                    std::make_unique<OfflineAudioThread>([this, section = panel->section] { render(section); });
                audio = device->begin();
                stage = "playback";
                return;
            }
            stage = "playback";
            if (audio.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            if (!rough && !edited) {
                stage = "FX edit";
                auto &track = panel->review.tracks.front();
                auto strip = std::find_if(panel->desk.channels.begin(), panel->desk.channels.end(),
                                          [&](auto &c) { return c.id == track.name; });
                require(strip != panel->desk.channels.end(), "Missing FX strip");
                panel->select(int(strip - panel->desk.channels.begin()), {}, false);
                for (auto key : {"hpf", "zaoYinMen", "xiaoGuoQiChuanJie"}) {
                    auto op = juce::Identifier(key);
                    for (bool on : {false, true}) {
                        auto controls = value(track.plan[op]).clone();
                        put(controls, "enabled", on);
                        if (String(key) == "xiaoGuoQiChuanJie") put(controls, "macro1", .9);
                        auto found = std::find_if(panel->cards.begin(), panel->cards.end(),
                                                  [&](auto *c) { return c->getName() == key; });
                        require(found != panel->cards.end(), "Missing Mixer process card");
                        auto *card = *found;
                        action(
                            "mixer." + String(key), [&] { card->change(key, controls); },
                            [&] {
                                return enabled(track.plan[op]) == on &&
                                       powerButton(*panel, key).getToggleState() == on;
                            });
                    }
                }
                auto copy = std::find_if(panel->review.tracks.begin(), panel->review.tracks.end(),
                                         [](auto &t) { return t.fxCopy; });
                require(copy != panel->review.tracks.end(), "Missing Mixer FX copy");
                for (auto id : StringArray{copy->name, fixture.session.tracks[fixture.session.tracks.size() - 1]}) {
                    if (id == track.name) continue;
                    action(
                        "mixer.remove", [&] { panel->setRemoved(id, true); },
                        [&] {
                            return std::none_of(panel->desk.channels.begin(), panel->desk.channels.end(),
                                                [&](auto &c) { return c.id == id; });
                        });
                }
                editGeneration = panel->generation;
                edited = true;
                return;
            }
        } catch (const std::exception &e) {
            error = e.what();
        }
        stopTimer();
        done();
    }
};

int runSession(const File &root, int tracks, int seconds, StressTiming timing) {
    Resources resources(root);
    initialiseConsoleApp();
    juce::ScopedJuceInitialiser_GUI juce;
    Style style;
    style.apply(false);
    Fixture fixture(root, tracks, seconds);
    const auto sourceBytes = fileBytes(fixture.session.source, "*.wav");
    bool ok = true;
    String error;
    MixerStress mix(fixture, style, false, timing), rough(fixture, style, true, timing);
    auto report = [&](MixerStress &test, String path) {
        auto failure = test.finish();
        reportControls(test.playbackBlocks, path, false);
        resources.sampleDisk();
        std::cout << path << " first_audio_s=" << test.first << " first_after_s=" << test.firstAfter
                  << " full_after_s=" << test.full << " preparation_cpu_percent=" << test.preparationCpuPercent
                  << " track_seconds_per_wall_second=" << (test.full ? tracks * double(seconds) / test.full : 0.)
                  << " source_bytes=" << sourceBytes << " peak_cache_temp_bytes=" << resources.peakCache.load()
                  << " rendered_s=" << test.renderSeconds << " max_message_ms=" << test.stall
                  << " max_message_cpu_ms=" << test.maxMessageCpu << " cpu_at_max_gap_ms=" << test.stallCpu
                  << " max_control_ms=" << test.controlMs << " max_control_cpu_ms=" << test.controlCpuMs
                  << " slowest_control=" << test.slowControl << " max_preview_ms=" << test.previewMs
                  << " max_snapshot_ms=" << test.paintMs
                  << " max_preparation_tick_ms=" << test.preparationTickMs << " max_publication_ms=" << test.publicationMs
                  << " audio_x=" << (test.playback.totalWall ? test.playback.totalPeriod / test.playback.totalWall : 0.)
                  << " worst_block_x=" << (test.playback.worstWall ? 1. / test.playback.worstWall : 0.) << " open_ms=" << test.openMs
                  << " close_ms=" << test.closeMs << " max_message_stage=\"" << test.stallStage
                  << "\" underrun_blocks=" << test.underruns << " early_underruns=" << test.earlyUnderruns
                  << " early_worst_block_x=" << (test.startup.worstWall ? 1. / test.startup.worstWall : 0.)
                  << " worst_block_cpu_ratio=" << test.playback.worstCpu << " early_worst_block_cpu_ratio=" << test.startup.worstCpu
                  << " worst_block_index=" << test.playback.worstBlock << " early_worst_block_index=" << test.startup.worstBlock
                  << " worst_window_cpu_ratio=" << test.playback.worstWindow
                  << " early_worst_window_cpu_ratio=" << test.startup.worstWindow
                  << " peak_rss_bytes=" << peakBytes() << resources.counts() << std::endl;
        auto &limits = test.limits;
        auto key = path + ".";
        limits.positive(key + "first_audio_s", test.first);
        limits.positive(key + "first_after_s", test.firstAfter);
        limits.positive(key + "full_after_s", test.full);
        limits.minimum(key + "rendered_s", test.renderSeconds, seconds);
        limits.maximum(key + "peak_cache_temp_bytes", resources.peakCache.load(), 2 * sourceBytes);
        if (timing.enforceLimits) {
            limits.maximum(key + "first_audio_s", test.first, 5);
            limits.maximum(key + "max_message_ms", test.stall, timing.sharedRunner ? 1000. : 250.);
            if (timing.sharedRunner)
                limits.maximum(key + "message_gap_ms_with_cpu_over_250ms", test.slowCpuGap, 250.);
            limits.maximum(key + "underrun_blocks", test.underruns, 0);
            limits.maximum(key + "early_underruns", test.earlyUnderruns, 0);
        }
        auto checkAudio = [&](const CallbackTiming &blocks, String prefix) {
            limits.minimum(prefix + "callbacks", blocks.count, 1);
            blocks.check(timing, [&](const char *metric, double actual, double limit) {
                limits.maximum(prefix + metric, actual, limit);
            });
        };
        checkAudio(test.playback, key + "playback.");
        if (path == "Mixer") checkAudio(test.startup, key + "startup.");
        ok &= limits.passed;
        if (failure.isNotEmpty()) throw std::runtime_error(failure.toStdString());
    };
    auto *messages = juce::MessageManager::getInstance();
    mix.done = [&] {
        try {
            report(mix, "Mixer");
            rough.begin();
        } catch (const std::exception &e) {
            error = e.what();
            messages->stopDispatchLoop();
        }
    };
    rough.done = [&] {
        try {
            report(rough, "cuHun");
        } catch (const std::exception &e) {
            error = e.what();
        }
        messages->stopDispatchLoop();
    };
    auto posted = now();
    require(juce::MessageManager::callAsync([&] {
                std::cout << "event_loop_start_ms=" << now() - posted << std::endl;
                try {
                    mix.begin();
                } catch (const std::exception &e) {
                    error = e.what();
                    messages->stopDispatchLoop();
                }
            }),
            "Cannot dispatch mixer open");
    messages->runDispatchLoop();
    if (error.isEmpty()) {
        try { mix.workbenchActions(); }
        catch (const std::exception &e) { error = e.what(); }
    }
    auto rss = peakBytes();
    resources.sampleDisk();
    std::cout << "session peak_rss_bytes=" << rss << resources.counts()
              << " source_bytes=" << sourceBytes << " peak_cache_temp_bytes=" << resources.peakCache.load() << std::endl;
    Limits limits;
    limits.minimum("session.peak_rss_bytes", rss, 1);
    limits.maximum("session.peak_rss_bytes", rss, 2'000'000'000);
    limits.maximum("session.resource_sampling_errors", resources.sampleError.load(), 0);
#if JUCE_WINDOWS
    limits.minimum("session.initial_process_handles", resources.initial, 1);
    limits.minimum("session.max_process_handles", resources.maximum.load(), 1);
    limits.maximum("session.additional_process_handles", resources.maximum.load() - resources.initial, 200);
#else
    limits.maximum("session.max_fds", resources.maximum.load(), 200);
#endif
    limits.maximum("session.peak_cache_temp_bytes", resources.peakCache.load(), 2 * sourceBytes);
    require(error.isEmpty(), error);
    return ok && limits.passed && mix.limits.passed ? 0 : 1;
}
int runStress(int tracks, int seconds, StressTiming timing) {
    juce::TemporaryFile scratch(File::getSpecialLocation(File::tempDirectory).getChildFile("qianzou-stress"));
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    auto root = scratch.getFile();
    require(root.createDirectory().wasOk(), "Cannot create isolated stress directory");
#if JUCE_WINDOWS
    require(SetEnvironmentVariableW(L"TEMP", root.getFullPathName().toWideCharPointer()) &&
                SetEnvironmentVariableW(L"TMP", root.getFullPathName().toWideCharPointer()),
            "Cannot isolate temporary files");
#else
    require(setenv("TMPDIR", root.getFullPathName().toRawUTF8(), 1) == 0, "Cannot isolate temporary files");
#endif
    std::cout << "temp_dir=" << root.getFullPathName() << std::endl;
    int result = 1;
    std::exception_ptr failure;
    try {
        auto mode = timing.sharedRunner ? "shared-runner" : "local";
        std::cout << "timing_mode=" << (timing.enforceLimits ? mode : "no-timing-limits") << std::endl;
#if JUCE_MAC
        printHostFacts();
#endif
        result = runSession(root, tracks, seconds, timing);
    } catch (...) {
        failure = std::current_exception();
    }
    require(scratch.deleteTemporaryFile(), "Cannot remove stress directory " + root.getFullPathName());
    if (failure) std::rethrow_exception(failure);
    return result;
}

}
int main(int argc, char **argv) {
    int tracks = 500, seconds = 8;
    qianzou::StressTiming timing;
    try {
        for (int i = 1; i < argc; ++i) {
            auto option = std::string_view(argv[i]);
            if (option == "--ci") { timing.sharedRunner = true; continue; }
            if (option == "--no-timing-limits") { timing.enforceLimits = false; continue; }
            if (++i >= argc) throw std::runtime_error("Expected --tracks N or --seconds S");
            int n = std::stoi(argv[i]);
            if (n <= 0) throw std::runtime_error("Expected a positive integer");
            if (option == "--tracks")
                tracks = n;
            else if (option == "--seconds")
                seconds = n;
            else
                throw std::runtime_error("Unknown option");
        }
        return qianzou::ui::runStress(tracks, seconds, timing);
    } catch (const std::exception &e) {
        std::cerr << "Stress failed: " << e.what() << std::endl;
        return 1;
    }
}
