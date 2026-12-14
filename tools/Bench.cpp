#include "core/Processing.h"
#include <charconv>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <thread>
#if JUCE_WINDOWS
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif

namespace {
using namespace qianzou;
using Clock = std::chrono::steady_clock;
constexpr auto usage = "Usage: qianzou_bench <library-folder> <session-name> <output-folder> "
                       "[--home <dir>] [--runs N] [--rate 48000] [--bits 24|32]";

void require(bool ok, const String &message) {
    if (!ok) throw std::runtime_error(message.toStdString());
}

File canonicalFile(const File &file) {
    auto utf8 = file.getFullPathName().toStdString();
    auto path = std::filesystem::weakly_canonical(std::u8string(utf8.begin(), utf8.end()));
    return File(String(path.u8string().c_str()));
}

struct Options {
    File library, output, home;
    String session;
    int runs = 1, rate = 48000, bits = 24;
};

Options parse(const StringArray &args) {
    require(args.size() >= 4, usage);
    auto file = [](const String &arg) {
        require(arg.isNotEmpty(), "Expected a folder path");
        return canonicalFile(File::getCurrentWorkingDirectory().getChildFile(arg));
    };
    Options o;
    o.library = file(args[1]);
    o.session = args[2];
    o.output = file(args[3]);
    for (int i = 4; i < args.size(); ++i) {
        auto flag = args[i];
        require(++i < args.size(), "Missing value for " + flag);
        if (flag == "--home") {
            o.home = file(args[i]);
            continue;
        }
        require(flag == "--runs" || flag == "--rate" || flag == "--bits", "Unknown option " + flag);
        std::string_view arg(args[i].toRawUTF8());
        int value = 0;
        auto [end, error] = std::from_chars(arg.data(), arg.data() + arg.size(), value);
        require(error == std::errc{} && end == arg.data() + arg.size(), "Expected an integer for " + flag);
        if (flag == "--runs") o.runs = value;
        if (flag == "--rate") o.rate = value;
        if (flag == "--bits") o.bits = value;
    }
    require(o.runs > 0, "--runs must be positive");
    require(o.rate == 0 || o.rate == 44100 || o.rate == 48000 || o.rate == 88200 || o.rate == 96000,
            "--rate must be 0 (original), 44100, 48000, 88200 or 96000");
    require(o.bits == 24 || o.bits == 32, "--bits must be 24 or 32");
    require(o.library.isDirectory(), "Library folder does not exist: " + o.library.getFullPathName());
    auto userSettings = canonicalFile(File::getSpecialLocation(File::userHomeDirectory).getChildFile(".qianzou"));
    for (const auto &dir : {o.output, o.home})
        require(dir == File{} || (dir != userSettings && !dir.isAChildOf(userSettings)),
                "Choose benchmark folders outside " + userSettings.getFullPathName());
    return o;
}

juce::int64 peakRssBytes() {
#if JUCE_WINDOWS
    PROCESS_MEMORY_COUNTERS counters{};
    require(GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)), "Cannot read peak working set");
    return static_cast<juce::int64>(counters.PeakWorkingSetSize);
#else
    rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "Cannot read peak RSS");
#if JUCE_MAC
    return usage.ru_maxrss;
#else
    return static_cast<juce::int64>(usage.ru_maxrss) * 1024;
#endif
#endif
}

double secondsSince(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

Progress waitFor(AnalysisJob &job) {
    auto p = job.progress();
    while (!p.done) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        p = job.progress();
    }
    require(!p.cancelled, "Analysis cancelled");
    require(p.error.isEmpty(), "Analysis failed: " + p.error);
    for (const auto &[name, error] : job.session.unreadable)
        throw std::runtime_error((name + ": " + error).toStdString());
    require(!job.measurements.empty() && job.measurements.size() == size_t(job.session.tracks.size()),
            "Analysis did not measure every track");
    for (const auto &[name, data] : job.measurements)
        require(!data.hasProperty("cacheError"), name + ": " + data["cacheError"].toString());
    return p;
}

var benchmark(const Options &o, int run) {
    juce::TemporaryFile scratch((o.home == File{} ? o.output : o.home).getChildFile("qianzou-bench"));
    require(scratch.getFile().createDirectory().wasOk(), "Cannot create benchmark settings/cache directory");
    auto settings = Settings::load(o.home == File{} ? scratch.getFile() : o.home);
    settings.cache = scratch.getFile().getChildFile("cache");
    settings.library = o.library;

    auto start = Clock::now();
    auto library = scanLibrary(o.library, settings);
    Session session;
    for (const auto &item : library) {
        if (item.source.getFileName() != o.session &&
            !(item.archive && item.source.getFileNameWithoutExtension() == o.session)) continue;
        require(session.source == File{}, "Ambiguous session name: " + o.session);
        session = item;
    }
    require(session.source != File{}, "Session not found: " + o.session);
    require(session.error.isEmpty(), session.error);
    double scan = secondsSince(start);

    start = Clock::now();
    auto state = readState(settings, session);
    auto prepared = prepare(session, settings);
    require(prepared.wasOk(), "Prepare failed: " + prepared.getErrorMessage());
    double prepareSeconds = secondsSince(start);

    Review review;
    double audioSeconds = 0;
    juce::int64 inputBytes = 0;
    struct StageTime { const char *name; double seconds; const char *includedIn = nullptr; };
    std::vector<StageTime> stages{{"Scan", scan}, {"Prepare", prepareSeconds}};
    for (bool warm : {false, true}) {
        start = Clock::now();
        AnalysisJob job(session, settings, state);
        auto p = waitFor(job);
        auto label = warm ? "Analysis WARM" : "Analysis COLD";
        stages.push_back({label, secondsSince(start)});
        // The job times review/applyPlans/nameOutputs and musical analysis together.
        double planSeconds = 0.;
        for (int i = instruments; i < stageCount; ++i) planSeconds += p.seconds[i];
        stages.push_back({warm ? "  Plan + music (WARM)" : "  Plan + music (COLD)", planSeconds, label});
        if (!warm)
            for (const auto &[name, data] : job.measurements) {
                audioSeconds += static_cast<double>(data["samples"]) / static_cast<double>(data["rate"]);
                inputBytes += static_cast<juce::int64>(data["size"]);
            }
        session = std::move(job.session);
        review = std::move(job.result);
    }

    RenderOptions render;
    render.destination = o.runs == 1 ? o.output : o.output.getChildFile("run-" + String(run));
    render.rate = o.rate;
    render.bits = o.bits;
    render.onlyChanged = false;
    start = Clock::now();
    auto rendered = renderSession(session, review, settings, render);
    stages.push_back({"Render", secondsSince(start)});
    require(rendered.written > 0, "Render wrote no WAV files");

    auto rss = peakRssBytes();
    auto threads = static_cast<int>(std::thread::hardware_concurrency());
    auto report = object();
    put(report, "run", run);
    put(report, "session", session.source.getFullPathName());
    put(report, "tracks", session.tracks.size());
    put(report, "audioSeconds", audioSeconds);
    put(report, "inputBytes", inputBytes);
    put(report, "rate", o.rate);
    put(report, "bits", o.bits);
    put(report, "written", rendered.written);
    put(report, "renderFolder", rendered.folder.getFullPathName());
    put(report, "peakRssBytes", rss);
    put(report, "hardwareConcurrency", threads);
    std::cout << std::fixed << std::setprecision(3)
              << "\n" << o.session << " | run " << run << "/" << o.runs << " | " << session.tracks.size()
              << " tracks | " << audioSeconds << " audio s | " << inputBytes << " input bytes\n"
              << threads << " hardware threads | " << rss << " peak RSS bytes | " << rendered.written
              << " WAVs written\nPlan + music is included in each analysis time.\n"
              << std::left << std::setw(24) << "Stage" << std::right << std::setw(12) << "Wall (s)"
              << std::setw(16) << "Realtime (x)" << '\n';
    juce::Array<var> timings;
    for (auto [name, seconds, includedIn] : stages) {
        var factor = seconds > 0 ? var(audioSeconds / seconds) : var{};
        auto row = object();
        put(row, "stage", String(name).trim());
        if (includedIn) put(row, "includedIn", includedIn);
        put(row, "wallSeconds", seconds);
        put(row, "realtimeFactor", factor);
        timings.add(row);
        std::cout << std::left << std::setw(24) << name << std::right << std::setw(12) << std::setprecision(6)
                  << seconds << std::setw(16) << (factor.isVoid() ? "n/a" : String(double(factor), 2)) << '\n';
    }
    put(report, "stages", timings);
    return report;
}
}

#if JUCE_WINDOWS
int wmain(int argc, wchar_t **argv) {
#else
int main(int argc, char **argv) {
#endif
    try {
        juce::StringArray args;
        for (int i = 0; i < argc; ++i) {
#if JUCE_WINDOWS
            args.add(juce::String(argv[i]));
#else
            args.add(juce::String::fromUTF8(argv[i]));
#endif
        }
        auto options = parse(args);
        juce::Array<juce::var> runs;
        for (int i = 0; i < options.runs; ++i)
            runs.add(benchmark(options, i + 1));
        auto report = qianzou::object();
        qianzou::put(report, "runs", runs);
        auto file = options.output.getChildFile("bench.json");
        require(qianzou::saveJson(file, report), "Cannot write " + file.getFullPathName());
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "Benchmark failed: " << e.what() << '\n';
        return 1;
    }
}
