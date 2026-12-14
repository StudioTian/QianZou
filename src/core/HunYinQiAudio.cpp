#include "RenderMedia.h"
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <system_error>
#include <utility>
#include <vector>
#include "TiaoPingQi.h"
#include "HunYinQi.h"
#include "HunYinQiReaders.h"
#include "HunYinQiDsp.h"
#include "XiaoGuoQiChuanJie.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <numeric>
#include <bit>
#include <optional>
#include <set>
#include <thread>
#include <future>
#include <condition_variable>
#include <filesystem>
#include <stdexcept>
#if JUCE_MAC || JUCE_LINUX
#include <cerrno>
#include <unistd.h>
#include <fcntl.h>
#endif
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif JUCE_MAC
#include <mach/mach.h>
#elif JUCE_LINUX
#include <sys/resource.h>
#endif
namespace qianzou {
uint64_t availableDspMemory() {
#if JUCE_WINDOWS
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    if (GlobalMemoryStatusEx(&m))
        return m.ullAvailPhys;
#elif JUCE_MAC
    vm_statistics64_data_t vm{};
    auto count = static_cast<mach_msg_type_number_t>(HOST_VM_INFO64_COUNT);
    auto host = mach_host_self();
    vm_size_t pageSize = 0;
    const auto ok = host_page_size(host, &pageSize) == KERN_SUCCESS &&
        host_statistics64(host, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm), &count) == KERN_SUCCESS;
    mach_port_deallocate(mach_task_self(), host);
    if (ok) return (uint64_t(vm.free_count) + vm.inactive_count) * pageSize;
#elif JUCE_LINUX
    for (const auto &line : StringArray::fromLines(File("/proc/meminfo").loadFileAsString()))
        if (line.startsWith("MemAvailable:"))
            return uint64_t(line.fromFirstOccurrenceOf(":", false, false).trim().getLargeIntValue()) * 1024;
    auto pages = sysconf(_SC_AVPHYS_PAGES), bytes = sysconf(_SC_PAGESIZE);
    if (pages > 0 && bytes > 0) return uint64_t(pages) * uint64_t(bytes);
#endif
    return uint64_t(juce::SystemStats::getMemorySizeInMegabytes()) << 20;
}
namespace {
void require(bool valid, const String &msg) {
    if (!valid)
        throw std::runtime_error(msg.toStdString());
}
void checkCancel(const Cancel &cancel) { require(!cancel || !cancel(), "Cancelled"); }
void budget(uint64_t wanted, const Cancel &cancel) {
    checkCancel(cancel);
    require(wanted <= singleDspGroupBudget(availableDspMemory()),
            "Insufficient memory to process this microphone group. Shorten the take or split the group.");
}

size_t pageSize(size_t lanes, int rate) {
    auto n = (48u << 20) / (std::max<size_t>(1, lanes) * sizeof(double));
    // If four one-second pages exceed the byte budget, fit them into the two-second startup window.
    size_t maxFrames = size_t(rate) > n / 4 ? (rate + 1) / 2 : rate;
    return std::clamp<size_t>(n / 512 * 512, 512, maxFrames);
}
String sha(const String &s) { return juce::SHA256(s.toRawUTF8(), s.getNumBytesAsUTF8()).toHexString(); }
struct Leases {
    std::mutex mutex;
    std::map<String, std::weak_ptr<File>> files;
};
Leases &leases() {
    static Leases registry;
    return registry;
}
std::shared_ptr<File> lease(const File &f) {
    auto &registry = leases();
    std::lock_guard lock(registry.mutex);
    auto &entry = registry.files[f.getFullPathName()];
    if (auto live = entry.lock()) return live;
    auto live = std::make_shared<File>(f);
    entry = live;
    return live;
}
void trimCache(const File &dir, int64_t limit) {
    auto &registry = leases();
    std::lock_guard lock(registry.mutex);
    std::erase_if(registry.files, [](auto &item) { return item.second.expired(); });
    std::vector<File> idle;
    int64_t used = 0;
    auto cutoff = juce::Time::getCurrentTime() - juce::RelativeTime::days(1);
    for (auto &file : dir.findChildFiles(File::findFilesAndDirectories, false)) {
        if (file.isDirectory() || file.getFileNameWithoutExtension().length() != 64) {
            if (file.getFileName().contains("_temp") && file.getLastModificationTime() < cutoff)
                file.deleteRecursively();
            continue;
        }
        if (file.hasFileExtension("json") && !file.withFileExtension("pcm").existsAsFile()) {
            if (file.getLastModificationTime() < cutoff) file.deleteFile();
            continue;
        }
        if (!file.hasFileExtension("pcm")) continue;
        if (!registry.files.count(file.getFullPathName()) && !file.withFileExtension("json").existsAsFile() &&
            file.getLastModificationTime() < cutoff) {
            file.deleteFile();
            continue;
        }
        used += file.getSize();
        if (!registry.files.count(file.getFullPathName())) idle.push_back(file);
    }
    if (used <= limit) return;
    std::sort(idle.begin(), idle.end(),
              [](auto &a, auto &b) { return a.getLastModificationTime() < b.getLastModificationTime(); });
    for (auto &file : idle) {
        auto size = file.getSize();
        if (file.deleteFile()) {
            used -= size;
            file.withFileExtension("json").deleteFile();
            if (used <= limit) break;
        }
    }
}
struct Spool {
    std::shared_ptr<File> file;
    int channels = 0;
    int64_t length = 0, stored = 0;
    double monoChange = 0;
    std::vector<Clip> clips;
    int rightFromLeft = 0;
    int storedChannels() const { return rightFromLeft ? 1 : channels; }
};
Spool describe(const std::shared_ptr<File> &file) {
    auto m = juce::JSON::parse(file->withFileExtension("json"));
    Spool p{file, int(m["channels"]), (juce::int64)m["frames"], (juce::int64)m["stored"], double(m["monoChange"]),
            {}};
    p.rightFromLeft = m["rightFromLeft"];
    if ((p.rightFromLeft && (p.channels != 2 || (p.rightFromLeft != 1 && p.rightFromLeft != -1))) ||
        int(m["format"]) != 4 || p.channels < 1 || p.channels > 64 || p.stored > p.length || p.stored < 0 ||
        p.length < 1 || p.stored > INT64_MAX / (4 * p.channels) || !file->existsAsFile() ||
        file->getSize() != p.stored * p.storedChannels() * 4)
        return {};
    if (auto *clips = m["clips"].getArray())
        for (auto &v : *clips)
            if (v.size() == 4) p.clips.push_back({v[0], v[1], v[2], v[3]});
    return p;
}
Spool writeSpool(const std::shared_ptr<File> &file, const StemAudio &stem, const Cancel &cancel, const String &sessionId) {
    require(!stem.after.empty() && !stem.after.front().empty(), "Empty mixer stem");
    size_t length = stem.after.front().size(), stored = 0;
    for (auto &channel : stem.after) {
        require(channel.size() == length, "Invalid processed channel length");
        size_t n = length;
        while (n > stored && float(channel[n - 1]) == 0.f)
            --n;
        stored = std::max(stored, n);
    }
    int rightFromLeft = 0;
    if (stem.after.size() == 2) {
        bool same = true, opposite = true;
        for (size_t i = 0; i < stored && (same || opposite); ++i) {
            float l = float(stem.after[0][i]), r = float(stem.after[1][i]);
            same &= r == l;
            opposite &= r == -l;
        }
        rightFromLeft = same ? 1 : opposite ? -1 : 0;
    }
    juce::TemporaryFile temp(*file);
    auto out = temp.getFile().createOutputStream();
    require(out != nullptr, "Cannot write mixer cache");
    std::array<float, 16384> buffer;
    for (size_t c = 0; c < (rightFromLeft ? 1u : stem.after.size()); ++c)
        for (size_t pos = 0; pos < stored; pos += buffer.size()) {
            checkCancel(cancel);
            auto n = std::min(buffer.size(), stored - pos);
            std::copy_n(stem.after[c].data() + pos, n, buffer.data());
            require(out->write(buffer.data(), n * sizeof(float)), "Mixer cache is full");
        }
    out->flush();
    require(out->getStatus().wasOk(),"Mixer cache write failed");
    out.reset();
    require(temp.overwriteTargetFileWithTemporary(), "Cannot publish mixer audio");
    auto m = object();
    put(m, "format", 4);
    put(m, "channels", (int)stem.after.size());
    put(m, "frames", (juce::int64)length);
    put(m, "stored", (juce::int64)stored);
    if (rightFromLeft) put(m, "rightFromLeft", rightFromLeft);
    put(m, "monoChange", stem.monoChange);
    juce::Array<var> clips;
    for (auto &c : stem.clips)
        clips.add(juce::Array<var>{c.start, c.end, c.fadeIn, c.fadeOut});
    put(m, "clips", clips);
    put(m, "sessionId", sessionId);
    if (!saveJson(file->withFileExtension("json"), m)) {
        file->deleteFile();
        file->withFileExtension("json").deleteFile();
        throw std::runtime_error("Cannot publish mixer cache metadata");
    }
    return {file,       int(stem.after.size()), int64_t(length), int64_t(stored), stem.monoChange,
            stem.clips, rightFromLeft};
}
#if JUCE_MAC || JUCE_LINUX
class WindowInput final : public juce::InputStream {
  public:
    WindowInput(const File &file, juce::int64 bytes)
        : length(bytes), fd(::open(file.getFullPathName().toRawUTF8(), O_RDONLY)) {
        if (fd < 0) return;
        MixerReadThreads::streamCountChanged(1);
#if JUCE_MAC
        ::fcntl(fd, F_RDAHEAD, 0);
#else
        ::posix_fadvise(fd, 0, 0, POSIX_FADV_RANDOM);
#endif
    }
    ~WindowInput() override {
        if (fd >= 0) {
            ::close(fd);
            MixerReadThreads::streamCountChanged(-1);
        }
    }
    bool openedOk() const { return fd >= 0; }
    juce::int64 getTotalLength() override { return length; }
    juce::int64 getPosition() override { return pos; }
    bool setPosition(juce::int64 at) override {
        pos = std::clamp<juce::int64>(at, 0, length);
        return pos == at;
    }
    bool isExhausted() override { return pos >= length; }
    int read(void *dest, int bytes) override {
        int done = 0;
        while (done < bytes) {
            auto n = ::pread(fd, static_cast<char *>(dest) + done, bytes - done, pos);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            done += int(n);
            pos += n;
        }
        return done;
    }

  private:
    juce::int64 length, pos = 0;
    int fd;
};
#else
class WindowInput final : public juce::InputStream {
  public:
    WindowInput(const File &file, juce::int64 bytes)
        : handle(CreateFileW(file.getFullPathName().toWideCharPointer(), GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr)), length(bytes) {
        if (openedOk()) MixerReadThreads::streamCountChanged(1);
    }
    ~WindowInput() override {
        if (openedOk()) {
            CloseHandle(handle);
            MixerReadThreads::streamCountChanged(-1);
        }
    }
    bool openedOk() const { return handle != INVALID_HANDLE_VALUE; }
    juce::int64 getTotalLength() override { return length; }
    juce::int64 getPosition() override { return pos; }
    bool isExhausted() override { return pos >= length; }
    bool setPosition(juce::int64 at) override {
        if (at == pos) return true;
        LARGE_INTEGER target;
        target.QuadPart = at;
        if (at < 0 || at > length || !SetFilePointerEx(handle, target, nullptr, FILE_BEGIN)) return false;
        pos = at;
        return true;
    }
    int read(void *dest, int bytes) override {
        DWORD n = 0;
        if (!ReadFile(handle, dest, static_cast<DWORD>(bytes), &n, nullptr)) return 0;
        pos += n;
        return int(n);
    }

  private:
    HANDLE handle;
    juce::int64 length = 0, pos = 0;
};
#endif

struct SpoolWindow {
    std::shared_ptr<File> file;
    int64_t start = 0;
    size_t frames = 0;
    std::vector<float> samples;
};
Audio readSpool(const Spool &p, int64_t start, size_t frames, SpoolWindow *window = nullptr, size_t bytes = 0) {
    Audio out(p.channels);
    for (auto &ch : out) ch.resize(frames);
    size_t count = size_t(std::clamp<int64_t>(p.stored - start, 0, frames));
    if (!count) return out;

    auto read = [&](WindowInput &in, int c, float *dest, size_t n) {
        require(in.setPosition((p.stored * c + start) * 4) && in.read(dest, int(n * 4)) == int(n * 4),
                "Incomplete mixer cache");
    };
    const int channels = p.storedChannels();
    const auto fileBytes = p.stored * channels * int64_t(sizeof(float));
    const size_t capacity = bytes / (sizeof(float) * channels);
    if (window && capacity >= count) {
        if (window->file != p.file || start < window->start ||
            uint64_t(start - window->start) + count > window->frames) {
            WindowInput in(*p.file, fileBytes);
            require(in.openedOk(), "Cannot read mixer cache");
            auto n = size_t(std::min<int64_t>(std::max(count, capacity / frames * frames), p.stored - start));
            if (window->samples.empty()) window->samples.resize(bytes / sizeof(float));
            for (int c = 0; c < channels; ++c)
                read(in, c, window->samples.data() + c * n, n);
            window->file = p.file;
            window->start = start;
            window->frames = n;
        }
        for (int c = 0; c < channels; ++c) {
            auto offset = c * window->frames + size_t(start - window->start);
            std::copy_n(window->samples.data() + offset, count, out[c].begin());
        }
    } else {
        WindowInput in(*p.file, fileBytes);
        require(in.openedOk(), "Cannot read mixer cache");
        thread_local std::vector<float> buffer;
        buffer.resize(count);
        for (int c = 0; c < channels; ++c) {
            read(in, c, buffer.data(), count);
            std::copy_n(buffer.data(), count, out[c].begin());
        }
    }
    if (p.rightFromLeft)
        juce::FloatVectorOperations::copyWithMultiply(out[1].data(), out[0].data(), double(p.rightFromLeft),
                                                      int(count));
    return out;
}
using WindowReader = std::unique_ptr<juce::AudioFormatReader, decltype([](juce::AudioFormatReader *reader) {
    delete reader;
    MixerReadThreads::streamCountChanged(-1);
})>;
WindowReader openReader(juce::AudioFormatManager &formats, const File &file) {
    WindowReader reader(formats.createReaderFor(file));
    if (reader) MixerReadThreads::streamCountChanged(1);
    return reader;
}
WindowReader openAudio(const File &file) {
    struct Formats {
        juce::AudioFormatManager manager;
        Formats() { manager.registerBasicFormats(); }
    };
    thread_local Formats formats;
    auto reader = openReader(formats.manager, file);
    require(reader && reader->numChannels && reader->sampleRate > 0, "Cannot read " + file.getFileName());
    return reader;
}
Audio sourceWindow(juce::AudioFormatReader &reader, int64_t start, size_t frames, int rate, int maxChannels = 64) {
    int nc = std::min(int(reader.numChannels), maxChannels);
    double ratio = rate / reader.sampleRate;
    auto sourceEnd = std::llround(reader.lengthInSamples * ratio);
    auto beginFrame = std::max<int64_t>(0, start);
    auto endFrame = std::min<int64_t>(sourceEnd, start + int64_t(frames));
    if (beginFrame != start || endFrame != start + int64_t(frames)) {
        Audio padded(nc, std::vector<double>(frames));
        if (endFrame > beginFrame) {
            auto audible = sourceWindow(reader, beginFrame, size_t(endFrame - beginFrame), rate, maxChannels);
            for (int c = 0; c < nc; ++c)
                std::copy(audible[c].begin(), audible[c].end(), padded[c].begin() + (beginFrame - start));
        }
        return padded;
    }
    int radius = rate == reader.sampleRate ? 0 : int(std::ceil(128 / std::min(1., ratio)));
    int64_t begin = std::clamp<int64_t>(int64_t(std::floor(start / ratio)) - radius, 0, reader.lengthInSamples);
    int64_t end = std::clamp<int64_t>(int64_t(std::ceil((start + int64_t(frames)) / ratio)) + radius, begin,
                                      reader.lengthInSamples);
    if (begin == end) return Audio(nc, std::vector<double>(frames));
    juce::AudioBuffer<float> buffer(nc, int(end - begin));
    require(reader.read(&buffer, 0, buffer.getNumSamples(), begin, true, true), "Mixer source read failed");
    Audio src;
    for (int c = 0; c < nc; ++c)
        src.emplace_back(buffer.getReadPointer(c), buffer.getReadPointer(c) + buffer.getNumSamples());
    if (radius) return resampleWindow(src, reader.sampleRate, rate, begin, start, frames);
    for (auto &ch : src) {
        if (start < begin) ch.insert(ch.begin(), size_t(begin - start), 0.);
        ch.resize(frames);
    }
    return src;
}
Audio referenceBlock(juce::AudioFormatReader &reader, double start, size_t frames, int rate) {
    return sourceWindow(reader, std::llround(start * rate), frames, rate, 2);
}
size_t sourceBufferBytes(size_t sources) {
    return std::min<size_t>(512u << 10, (64u << 20) / std::max<size_t>(1, sources));
}
class SourceFile {
  public:
    SourceFile(File source, size_t bytes) : file(std::move(source)), bufferBytes(bytes) {}
    Audio read(int64_t start, size_t n, int rate, int channels = 64) {
        const bool wav = file.hasFileExtension("wav;bwf");
        if (!wav && !file.hasFileExtension("aif;aiff;aifc"))
            return sourceWindow(*openAudio(file), start, n, rate, channels);
        std::lock_guard lock(mutex);
        std::optional<WindowInput> handle;
        juce::ScopedValueSetter binding(current, &handle);
        if (!reader) {
            auto stream = std::make_unique<Stream>(*this);
            if (wav)
                reader.reset(juce::WavAudioFormat{}.createReaderFor(stream.release(), true));
            else
                reader.reset(juce::AiffAudioFormat{}.createReaderFor(stream.release(), true));
            require(reader && reader->sampleRate > 0 && reader->numChannels,
                    "Invalid audio: " + file.getFileName());
        }
        return sourceWindow(*reader, start, n, rate, channels);
    }

  private:
    class Stream final : public juce::InputStream {
      public:
        explicit Stream(SourceFile &f) : source(f), length(f.file.getSize()),
            bytes(size_t(std::min<juce::int64>(length, f.bufferBytes))) {}
        juce::int64 getTotalLength() override { return length; }
        juce::int64 getPosition() override { return pos; }
        bool setPosition(juce::int64 at) override {
            pos = std::clamp<juce::int64>(at, 0, length);
            return at == pos;
        }
        bool isExhausted() override { return pos >= length; }
        int read(void *dest, int requested) override {
            int done = 0;
            while (done < requested && pos < length) {
                int n = requested - done;
                auto *out = static_cast<char *>(dest) + done;
                if (pos >= start && pos - start < filled) {
                    auto offset = int(pos - start);
                    n = std::min(n, filled - offset);
                    std::memcpy(out, bytes.data() + offset, size_t(n));
                } else {
                    auto &handle = *source.current;
                    if (!handle) handle.emplace(source.file, length);
                    require(handle->openedOk() && handle->setPosition(pos), "Cannot read " + source.file.getFileName());
                    if (n < int(bytes.size())) {
                        start = pos;
                        filled = handle->read(bytes.data(), int(bytes.size()));
                        if (filled <= 0) break;
                        continue;
                    }
                    n = handle->read(out, n);
                    if (n <= 0) break;
                }
                pos += n;
                done += n;
            }
            return done;
        }

      private:
        SourceFile &source;
        const juce::int64 length;
        juce::int64 pos = 0, start = 0;
        int filled = 0;
        std::vector<char> bytes;
    };
    File file;
    size_t bufferBytes;
    std::mutex mutex;
    std::optional<WindowInput> *current = nullptr;
    std::unique_ptr<juce::AudioFormatReader> reader;
};
struct AudioRoute {
    String id;
    std::shared_ptr<SourceFile> original, right;
    std::shared_ptr<const Spool> after;
    int64_t offset = 0, rightOffset = 0;
};
Audio beforeWindow(const AudioRoute &route, int64_t start, size_t length, int rate) {
    auto audio = route.original->read(start - route.offset, length, rate);
    if (audio.size() == 1 && route.right)
        audio.push_back(std::move(route.right->read(start - route.rightOffset, length, rate, 1).front()));
    return audio;
}
class MixerJobs {
  public:
    explicit MixerJobs(juce::ThreadPool &workers) : pool(workers) {}
    template <class F> void add(F fn) {
        auto task = std::make_shared<std::packaged_task<void()>>(std::move(fn));
        results.push_back(task->get_future());
        pool.addJob([task] { (*task)(); });
    }
    void get() {
        for (auto &result : results) result.get();
    }
    ~MixerJobs() {
        for (auto &result : results)
            if (result.valid()) result.wait();
    }
  private:
    juce::ThreadPool &pool;
    std::vector<std::future<void>> results;
};
template <class Read> void readRoutes(size_t count, Read read) {
    auto *readers = MixerReadThreads::forRoutes(count);
    if (!readers) {
        for (size_t i = 0; i < count; ++i)
            read(i);
        return;
    }
    std::atomic<size_t> next{0};
    auto work = [&] {
        for (auto begin = next.fetch_add(8); begin < count; begin = next.fetch_add(8))
            for (auto i = begin; i < std::min(count, begin + 8); ++i)
                read(i);
    };
    MixerJobs jobs(*readers);
    for (int i = 0; i < readers->getNumThreads(); ++i) jobs.add(work);
    work();
    jobs.get();
}
struct SectionSources {
    int rate;
    Stretch stretch;
    std::vector<AudioRoute> routes;
    // Only the read-ahead producer and its disjoint route jobs use these windows.
    std::vector<SpoolWindow> spoolWindows;
    size_t spoolBytes = 0;
    File reference;
    double referenceOffset = std::numeric_limits<double>::quiet_NaN();
    std::mutex mutex;
    Audio readStem(size_t i, size_t pos, size_t frames, bool after) {
        AudioRoute route;
        {
            std::lock_guard lock(mutex);
            route = routes.at(i);
        }
        auto start = std::llround(stretch.start * rate) + int64_t(pos);
        return after && route.after ? readSpool(*route.after, start, frames)
                                    : beforeWindow(route, start, frames, rate);
    }
    Audio readReference(size_t pos, size_t frames) {
        double offset;
        {
            std::lock_guard lock(mutex);
            offset = referenceOffset;
        }
        if (reference == File{} || !std::isfinite(offset)) return {};
        return referenceBlock(*openAudio(reference), stretch.start + pos / double(rate) + offset, frames, rate);
    }
    std::shared_ptr<const HunYinQiBlock> read(size_t pos, size_t frames) {
        std::vector<AudioRoute> snapshot;
        {
            std::lock_guard lock(mutex);
            snapshot = routes;
        }
        auto b = std::make_shared<HunYinQiBlock>();
        b->start = stretch.start + pos / double(rate);
        b->rate = rate;
        b->frames = frames;
        int64_t start = std::llround(stretch.start * rate) + int64_t(pos);
        b->stems.resize(snapshot.size());
        const bool prefetch = MixerReadThreads::readingAhead();
        if (prefetch) spoolWindows.resize(snapshot.size());
        readRoutes(snapshot.size(), [&](size_t i) {
            auto &route = snapshot[i];
            auto &stem = b->stems[i];
            stem.id = route.id;
            stem.before = beforeWindow(route, start, frames, rate);
            if (route.after) {
                stem.after = readSpool(*route.after, start, frames, prefetch ? &spoolWindows[i] : nullptr, spoolBytes);
                stem.silentAfter = start >= route.after->stored;
                stem.clips = route.after->clips;
            }
        });
        b->reference = readReference(pos, frames);
        return b;
    }
};
} // namespace
Audio readAudioWindow(const File &file, int rate, int64_t start, size_t frames) {
    return sourceWindow(*openAudio(file), start, frames, rate);
}
Review cuHunTracks(const var &manifest, const Review &source) {
    Review r;
    r.music = object();
    auto rows = manifest["outputs"];
    std::map<String, Classification> classes;
    for (auto &track : source.tracks) classes.emplace(track.name, track.classification);
    for (int j = 0; j < rows.size(); ++j) {
        auto row = rows[j];
        if ((bool)row["reference"])
            continue;
        Track t;
        t.name = row["original"].toString(); t.parent=row["parent"].toString(); t.copyTag=row["copyTag"].toString();t.plan=copyObject(row["operations"]);
        t.plan.getDynamicObject()->removeProperty("timelineStart"); // Rendered stems already include placement.
        auto original = classes.find(t.name);
        t.classification = original == classes.end() ? classify(t.name) : original->second;
        if (auto id = findType(row["typeName"].toString()); id >= 0) {
            t.classification.type = id;
            t.classification.version = row["version"].toString();
        }
        t.output = row["output"].toString();
        t.outputNumber = t.output.getIntValue();
        t.hunYinQi = true;
        t.data = object();
        put(t.data, "samples", manifest["lengthSamples"]);
        put(t.data, "rate", manifest["rate"]);
        put(t.data, "channels", row["channels"]);
        put(t.data, "rms", row.getProperty("rms", row["LUFS"]));
        put(t.data, "waveMax", row["waveform"]);
        put(t.data, "waveMin", row["waveform"]);
        r.tracks.push_back(std::move(t));
    }
    return r;
}
HunYinQiDesk cuHunDesk(const Review &r, const var &manifest, const var &saved) {
    auto base = manifest["desk"];
    HunYinQiDesk desk(r, base);
    const bool used = base.getProperty("opened", base.hasProperty("started") || base.hasProperty("channels"));
    auto firstDesk = base["firstDesk"];
    for (auto &c : desk.channels) {
        auto entry = base["channels"].getProperty(c.id, {});
        auto edits = saved["channels"].getProperty(c.id, {});
        auto db = (bool)entry.getProperty("onDesk", true) ? entry["db"] : var{};
        bool onFirstDesk = firstDesk.isArray() && firstDesk.getArray()->contains(c.id);
        c.db = edits.getProperty("db", db.isVoid() ? var(used && !onFirstDesk ? -35. : 0.) : db);
        c.pan = edits.getProperty("pan", entry.getProperty("pan", c.pan));
        if(c.panLocked)c.pan=0;
        c.mute = edits.getProperty("mute", entry.getProperty("mute", c.copy));
        c.needsStart = false;
    }
    desk.master = saved.getProperty("master", base["master"]);
    desk.started = true;
    desk.reference.clear();
    desk.parts.clear();
    desk.grid = beatGrid(manifest["projectMusic"]);
    desk.bpm = desk.grid.bpm;
    desk.renderLeadIn = manifest["gridLeadInSeconds"];
    desk.grid.downbeat += desk.renderLeadIn;
    auto parts = manifest["markers"];
    for (int i = 0; i < parts.size(); ++i)
        desk.parts.push_back(
            {(double)parts[i]["at"] + desk.renderLeadIn, parts[i]["name"].toString(), parts[i]["id"].toString()});
    desk.stretch = {0, desk.duration};
    return desk;
}
var cuHunState(const HunYinQiDesk &desk) {
    auto state = object(), channels = object();
    for (auto &c : desk.channels) {
        auto e = object();
        put(e, "db", c.db);
        put(e, "pan", c.pan);
        put(e, "mute", c.mute);
        put(e, "output", c.output);
        put(channels, c.id, e);
    }
    put(state, "master", desk.master);
    put(state, "channels", channels);
    juce::Array<var> parts;
    for (const auto &part : desk.parts) {
        auto row = object();
        put(row, "at", part.at - desk.renderLeadIn);
        put(row, "name", part.name);
        if (part.id.isNotEmpty()) put(row, "id", part.id);
        parts.add(row);
    }
    put(state, "parts", parts);
    return state;
}
bool cuHunLevelsChanged(const var &before, const var &after) {
    if (double(before["master"]) != double(after["master"])) return true;
    if (auto *channels = after["channels"].getDynamicObject())
        for (auto &p : channels->getProperties()) {
            auto prior = before["channels"][p.name];
            for (auto key : {"db", "pan", "mute"})
                if (double(prior[key]) != double(p.value[key])) return true;
        }
    return false;
}
String renameCuHunChannel(HunYinQiDesk &desk, int index, String requested) {
    auto &channel = desk.channels.at(size_t(index));
    if (channel.output == requested) return requested;
    String base = safeName(requested), name = base;
    for (int suffix = 2; std::any_of(desk.channels.begin(), desk.channels.end(), [&](const auto &other) {
             return &other != &channel && other.output.equalsIgnoreCase(name);
         }); ++suffix)
    {
        auto ending = "_" + String(suffix);
        name = base.substring(0, 140 - ending.length()) + ending;
    }
    channel.tape = channel.output = name;
    return name;
}
void prepareCuHunSection(const File &root, const var &manifest, const SectionUpdate &publish, const Cancel &cancel,
                         std::function<void(bool)> notice, String referenceChoice, const Settings *prefs) {
    MixerReadThreads readers(juce::Thread::Priority::normal);
    struct Stem {
        String id;
        std::shared_ptr<SourceFile> file;
        std::vector<Clip> clips;
        std::vector<GainPoint> envelope;
        bool quChuJingYin = false;
    };
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::vector<Stem> stems;
    auto section = std::make_shared<HunYinQiSection>();
    int rate = manifest["rate"];
    auto length = (juce::int64)manifest["lengthSamples"];
    require(rate >= 4000 && rate <= 768000 && length > 0, "Invalid rendered session");
    section->rate = rate;
    section->stretch = {0, length / (double)rate};
    section->referenceInfo = manifest["referenceAlignment"].toString();
    auto open = [&](String path) {
        auto f = root.getChildFile(path);
        require(f.isAChildOf(root) && !path.contains("..") && !File::isAbsolutePath(path),
                "Invalid rendered audio path");
        auto reader = openReader(formats, f);
        require(reader && reader->numChannels > 0 && reader->sampleRate == rate && reader->lengthInSamples >= length,
                "Missing or changed rendered audio: " + path);
        return reader;
    };
    auto rows = manifest["outputs"];
    uint64_t channels = 0;
    for (int i = 0; i < rows.size(); ++i) {
        auto row = rows[i];
        if ((bool)row["reference"])
            continue;
        auto &stem = stems.emplace_back();
        stem.id = row["original"].toString();
        auto path = row["path"].toString();
        auto reader = open(path);
        stem.file = std::make_shared<SourceFile>(root.getChildFile(path), sourceBufferBytes(rows.size()));
        stem.quChuJingYin = (bool)row["stripped"] && !(bool)manifest["quChuJingYinBaked"];
        auto clips = row["clips"];
        auto number = [](const var &v) { return v.isInt() || v.isInt64() || v.isDouble(); };
        auto addClip = [&](const var &v) {
            auto *tuple = v.getArray();
            require(tuple && tuple->size() == 4 && std::all_of(tuple->begin(), tuple->end(), number),
                    "Invalid rendered clip in " + path);
            stem.clips.push_back({v[0], v[1], v[2], v[3]});
        };
        if (clips.isArray() && clips.size() && number(clips[0])) addClip(clips);
        else if (auto *list = clips.getArray())
            for (auto &clip : *list) addClip(clip);
        else require(clips.isVoid(), "Invalid rendered clip list in " + path);
        stem.envelope = readEnvelope(row["levelEnvelope"]);
        channels += std::min(2u, reader->numChannels);
    }
    auto path = manifest["referencePath"].toString();
    WindowReader ref;
    auto offset = std::make_shared<std::atomic<double>>(0.);
    std::function<RefTiming()> alignReference;
    if (File::isAbsolutePath(referenceChoice) && prefs) {
        Session source;
        source.source = source.trackRoot = root;
        Review mix;
        for (int i = 0; i < rows.size(); ++i) {
            auto row = rows[i];
            if (row["reference"])
                continue;
            Track tr;
            tr.name = row["path"].toString();
            tr.classification = classify(row["original"].toString());
            mix.tracks.push_back(std::move(tr));
        }
        File chosen(referenceChoice);
        ref = openReader(formats, chosen);
        require(ref != nullptr, "Cannot open selected reference");
        *offset = std::numeric_limits<double>::quiet_NaN();
        alignReference = [source = std::move(source), mix = std::move(mix), prefs, chosen, &cancel] {
            return referenceTiming(source, mix, *prefs, chosen, cancel);
        };
    } else if (referenceChoice != "-" && path.isNotEmpty())
        ref = open(path);
    if (ref)
        channels += 2;
    File refFile;
    if (ref) refFile = File::isAbsolutePath(referenceChoice) ? File(referenceChoice) : root.getChildFile(path);
    section->reference = refFile;
    if (!ref) section->referenceInfo.clear();
    ref.reset();
    auto rendered = std::make_shared<std::vector<Stem>>(std::move(stems));
    for (auto &stem : *rendered)
        if (!stem.clips.empty()) section->clips[stem.id] = {rendered, &stem.clips};
    auto readStem = [rendered, rate](size_t index, size_t pos, size_t n, bool after) -> Audio {
        if (!after) return {};
        auto &s = rendered->at(index);
        auto audio = s.file->read(pos, n, rate, 2);
        auto start = pos / double(rate);
        if (s.quChuJingYin) {
            auto clips = s.clips;
            for (auto &c : clips) {
                c.start -= start;
                c.end -= start;
            }
            applyClips(audio, rate, clips);
        }
        auto points = s.envelope;
        for (auto &p : points)
            p.at -= start;
        applyRide(audio, rate, points);
        return audio;
    };
    auto readReference = [refFile, offset, rate](size_t pos, size_t n) -> Audio {
        auto shift = offset->load();
        if (refFile == File{} || !std::isfinite(shift)) return {};
        return referenceBlock(*openAudio(refFile), pos / double(rate) + shift, n, rate);
    };
    auto read = [rendered, readStem, readReference, rate](size_t pos, size_t n) {
        auto block = std::make_shared<HunYinQiBlock>();
        block->rate = rate;
        block->frames = n;
        block->start = pos / double(rate);
        block->stems.resize(rendered->size());
        readRoutes(rendered->size(), [&](size_t i) {
            auto &s = rendered->at(i);
            block->stems[i] = {s.id, {}, readStem(i, pos, n, true), s.clips};
        });
        block->reference = readReference(pos, n);
        return block;
    };
    const bool stream = channels * double(length) * sizeof(double) > (64u << 20);
    if (stream) {
        section->pages = MixerPages::stream(pageSize(channels, rate), length, read, {readStem, readReference}, 2u * rate);
        section->blocks.push_back(section->pages->firstBlock());
        section->ready = length;
        if (publish) publish(std::make_shared<HunYinQiSection>(*section));
    }
    if (alignReference) {
        auto timing = alignReference();
        *offset = timing.offset;
        section->referenceInfo = timing.description();
        if (section->pages) {
            section->pages->refresh();
            if (publish) publish(std::make_shared<HunYinQiSection>(*section));
        }
    }
    section->renderedOverview.resize(1024);
    for (size_t pos = 0; pos < size_t(length);) {
        checkCancel(cancel);
        auto n = std::min(size_t(length) - pos, stream ? section->pages->pageFrames : size_t(pos ? 4 : 2) * rate);
        auto block = stream ? section->pages->read(pos / section->pages->pageFrames) : read(pos, n);
        Audio sum(2, std::vector<double>(n));
        for (auto &stem : block->stems)
            for (size_t i = 0; i < n; ++i) {
                sum[0][i] += stem.after.front()[i];
                sum[1][i] += stem.after.back()[i];
            }
        for (size_t i = 0; i < n; ++i) {
            auto &peak = section->renderedOverview[(pos + i) * section->renderedOverview.size() / length];
            peak = std::max(peak, .5 * (sum[0][i] * sum[0][i] + sum[1][i] * sum[1][i]));
        }
        pos += n;
        if (!stream) {
            section->blocks.push_back(std::move(block));
            section->ready = pos;
        }
        if (publish && (!stream || pos == size_t(length))) publish(std::make_shared<HunYinQiSection>(*section));
    }
}
int mixSampleRate(const Review &r) {
    for (auto &t : r.tracks)
        if (t.enabled && !t.removed && t.joinedTo.isEmpty())
            return (int)t.data["rate"];
    return 48000;
}
std::vector<double> songOverview(const Session &s, const Review &r, const Cancel &cancel) {
    // Sum signed channels first so out-of-phase microphones cancel in the overview as they do in the song.
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::vector<File> sources;
    double rate = 0, duration = 0;
    for (auto &t : r.tracks)
        if (t.parent.isEmpty() && (t.enabled || t.hunYinQi) && !t.removed) {
            checkCancel(cancel);
            auto file = s.trackRoot.getChildFile(t.sourceName());
            auto reader = openReader(formats, file);
            require(reader && reader->sampleRate > 0 && reader->numChannels > 0, "Cannot read " + t.name);
            sources.push_back(file);
            rate = std::max(rate, reader->sampleRate);
            duration = std::max(duration, reader->lengthInSamples / reader->sampleRate);
        }
    int64_t frames = std::llround(duration * rate);
    std::vector<double> peaks(1024);
    juce::AudioBuffer<float> block;
    constexpr int window = 262144;
    for (int64_t start = 0; start < frames; start += window) {
        int length = (int)std::min<int64_t>(window, frames - start);
        Audio sum(2, std::vector<double>(length));
        for (auto &file : sources) {
            checkCancel(cancel);
            auto reader = openReader(formats, file);
            require(reader && reader->numChannels > 0, "Cannot read song overview");
            double ratio = reader->sampleRate / rate;
            for (int pos = 0; pos < length; pos += 4096) {
                int n = std::min(4096, length - pos);
                double offset = (start + pos) * ratio;
                auto first = (int64_t)offset;
                if (first >= reader->lengthInSamples) break;
                double frac = offset - first;
                int needed = ratio == 1. ? n : 2 + (int)std::floor(frac + (n - 1) * ratio);
                int channels = std::min(2, (int)reader->numChannels);
                block.setSize(channels, needed, false, false, true);
                require(reader->read(&block, 0, needed, first, true, true), "Cannot read song overview");
                for (int c = 0; c < 2; ++c) {
                    auto *samples = block.getReadPointer(std::min(c, channels - 1));
                    if (ratio == 1.) {
                        for (int j = 0; j < n; ++j) sum[c][pos + j] += samples[j];
                        continue;
                    }
                    for (int j = 0; j < n; ++j) {
                        double at = frac + j * ratio;
                        int i = (int)at;
                        sum[c][pos + j] += std::lerp((double)samples[i], (double)samples[i + 1], at - i);
                    }
                }
            }
        }
        for (int j = 0; j < length; ++j) {
            auto &bin = peaks[(size_t)((start + j) * peaks.size() / frames)];
            bin = std::max(bin, .5 * (sum[0][j] * sum[0][j] + sum[1][j] * sum[1][j]));
        }
    }
    return peaks;
}
File referenceFile(const Session &s, const Review &r, const HunYinQiDesk &desk) {
    if (desk.reference == "-")
        return {};
    if (File::isAbsolutePath(desk.reference))
        return File(desk.reference);
    for (auto name : s.references)
        if (name.endsWithIgnoreCase(".wav"))
            return s.trackRoot.getChildFile(name);
    if (!s.references.isEmpty())
        return s.trackRoot.getChildFile(s.references[0]);
    for (auto &t : r.tracks)
        if (types()[t.classification.type].name == "Mix")
            return s.trackRoot.getChildFile(t.sourceName());
    return {};
}
std::shared_ptr<const HunYinQiSection> prepareSection(const Session &s, const Review &r,
                                                      const HunYinQiDesk &requested, const Settings &prefs,
                                                      int rate, Stretch stretch, const SectionUpdate &publish,
                                                      const Cancel &cancel, std::function<void(bool)>,
                                                      const std::function<void(int)> &channelsPrepared, bool live,
                                                      const std::function<StringArray()> &priority, int cpus,
                                                      uint64_t groupBudget,
                                                      const std::function<void(const String &, uint64_t)> &onClaim) {
    MixerReadThreads readers(juce::Thread::Priority::normal);
    require(rate >= 4000 && rate <= 768000 && stretch.start >= 0 && stretch.length > 0 &&
                (stretch.start + stretch.length) * rate < double(INT64_MAX),
            "Invalid Mixer stretch");
    auto dir = prefs.cache.getChildFile("hunYinQi");
    require(dir.createDirectory().wasOk(), "Cannot create mixer cache");
    std::map<String, const Track *> tracks;
    for (auto &t : r.tracks)
        tracks[t.name] = &t;
    auto desk = requested;
    std::set<String> included;
    for (auto &channel : desk.channels)
        included.insert(channel.id);
    for (auto &channel : requested.channels) {
        auto it = tracks.find(channel.id);
        require(it != tracks.end(), "Unknown mixer channel: " + channel.id);
        auto &track = *it->second;
        if (track.fxCopy && enabled(track.plan["kuanDu"]) && included.insert(track.parent).second) {
            require(tracks.count(track.parent), "Missing width source: " + track.parent);
            HunYinQiChannel parent;
            parent.id = track.parent;
            desk.channels.push_back(std::move(parent));
        }
    }
    std::vector<int> order(desk.channels.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(),
                     [&](int a, int b) { return desk.channels[a].solo > desk.channels[b].solo; });
    const size_t total = size_t(std::llround(stretch.length * rate));
    require(total > 0, "Mixer stretch is shorter than one sample");
    auto sources = std::make_shared<SectionSources>();
    sources->rate = rate;
    sources->stretch = stretch;
    auto ref = referenceFile(s, r, desk);
    if (ref.existsAsFile()) sources->reference = ref;
    struct Group {
        std::vector<size_t> members;
        std::vector<const Track *> inputs;
        String prefix;
        uint64_t work = 0;
        bool claimed = false;
    };
    std::vector<Group> groups;
    std::map<String, size_t> groupIndex;
    size_t lanes = sources->reference == File{} ? 0 : 2;
    int64_t originals = 0;
    size_t inputs = 2 * order.size();
    for (auto i : order)
        if (tracks.at(desk.channels[i].id)->plan["joinTrack"].toString().isNotEmpty()) ++inputs;
    auto readBuffer = sourceBufferBytes(inputs);
    sources->spoolBytes = readBuffer;
    for (auto i : order) {
        auto &t = *tracks.at(desk.channels[i].id);
        auto [it, inserted] = groupIndex.emplace(t.sourceGroup, groups.size());
        if (inserted) groups.emplace_back();
        groups[it->second].members.push_back(sources->routes.size());
        auto file = s.trackRoot.getChildFile(t.sourceName());
        auto right = t.plan["joinTrack"].toString();
        auto joined = right.isEmpty() ? nullptr : std::make_shared<SourceFile>(s.trackRoot.getChildFile(right), readBuffer);
        sources->routes.push_back({t.name, std::make_shared<SourceFile>(file, readBuffer), std::move(joined), {},
                                   std::llround(double(t.plan["timelineStart"]) * rate),
                                   std::llround(double(t.plan["joinPlan"]["timelineStart"]) * rate)});
        auto nc = std::max(1, int(t.data["channels"]));
        lanes += right.isEmpty() ? nc + std::max(2, nc) : 4;
        if (t.parent.isEmpty()) originals += file.getSize();
    }
    for (auto &t : r.tracks) {
        auto it = groupIndex.find(t.sourceGroup);
        if (it == groupIndex.end()) continue;
        auto &g = groups[it->second];
        g.inputs.push_back(&t);
        auto lanes = std::max((t.plan.hasProperty("joinTrack") || enabled(t.plan["kuanDu"])) ? 2 : 1,
                              int(t.data["channels"]));
        g.work += uint64_t(lanes * 40. * double(t.data["samples"]) *
                           std::max(1., rate / std::max(1., double(t.data["rate"]))));
    }
    auto signature = [&](const Group &group) {
        String dep = "mix-f32-v6|" + String(rate) + "|" + prefs.dcMode + "|" + String(prefs.hpfOrder) + "|" +
                     prefs.humMethod + "|" + String(prefs.maxBoost) + "|" +
                     fileId(s.source);
        for (auto *m : group.inputs) {
            auto f = s.trackRoot.getChildFile(m->sourceName());
            require(f.getSize() == (juce::int64)m->data["size"] &&
                        f.getLastModificationTime().toMilliseconds() == (juce::int64)m->data["mtime"],
                    "Analyze changed file " + m->name);
            dep += "|" + m->name + "|" + m->data["pcmHash"].toString() + "|" + String(int(m->enabled)) +
                   String(int(m->removed)) + juce::JSON::toString(m->plan, true);
            if (enabled(m->plan["xiaoGuoQiChuanJie"]))
                dep += xiaoGuoQiChuanJieSignature(value(m->plan["xiaoGuoQiChuanJie"]));
        }
        return sha(dep);
    };
    auto section = std::make_shared<HunYinQiSection>();
    section->rate = rate;
    section->stretch = stretch;
    section->reference = sources->reference;
    section->readBytesPerSource = readBuffer;
    bool streamed = live || order.size() > 32 || double(lanes) * total * 8 > (64u << 20);
    auto emit = [&] {
        if (publish) publish(std::make_shared<HunYinQiSection>(*section));
    };
    if (streamed) {
        section->matchesByRoute.resize(sources->routes.size(), 1.);
        if (dir.getNumberOfChildFiles(File::findFiles, "*.pcm") > 0) {
            for (auto &g : groups) {
                checkCancel(cancel);
                g.prefix = signature(g);
                for (auto i : g.members) {
                    auto &route = sources->routes[i];
                    auto cached = describe(lease(dir.getChildFile(sha(g.prefix + route.id) + ".pcm")));
                    if (!cached.file) continue;
                    route.after = std::make_shared<Spool>(std::move(cached));
                    section->processed.insert(route.id);
                    if (!route.after->clips.empty()) section->clips[route.id] = {route.after, &route.after->clips};
                }
            }
        }
        section->pages = MixerPages::stream(
            pageSize(lanes, rate), total, [sources](size_t pos, size_t n) { return sources->read(pos, n); },
            {[sources](size_t i, size_t pos, size_t n, bool wet) { return sources->readStem(i, pos, n, wet); },
             [sources](size_t pos, size_t n) { return sources->readReference(pos, n); }}, 2u * rate);
        section->blocks.push_back(section->pages->firstBlock());
        section->ready = total;
        section->preparingAfter = true;
        emit();
    }
    auto cap = std::clamp<int64_t>(originals + originals / 2, 1 << 20, 64ll << 30);
    trimCache(dir, cap);
    const auto evictionStep = std::max<int64_t>(16ll << 20, cap / 16);
    std::atomic<int64_t> written{0};
    MixerDspJobs scheduler;
    std::mutex publisher;
    std::atomic<bool> failed{false};
    auto last = std::chrono::steady_clock::now();
    StringArray notices;
    auto lowerPriority = [] {
#if JUCE_LINUX
        // JUCE's non-realtime thread priorities have no native effect on Linux.
        setpriority(PRIO_PROCESS, 0, std::max(5, getpriority(PRIO_PROCESS, 0)));
#endif
    };
    auto alignReference = [&] {
        lowerPriority();
        auto timing = referenceTiming(s, r, prefs, ref, cancel);
        {
            std::lock_guard lock(sources->mutex);
            sources->referenceOffset = timing.offset;
        }
        std::lock_guard lock(publisher);
        section->referenceInfo = timing.description();
        if (section->pages) {
            section->pages->refresh();
            emit();
        }
    };
    auto process = [&](Group &group) {
        auto prefix = group.prefix.isEmpty() ? signature(group) : group.prefix;
        auto path = [&](String id) { return lease(dir.getChildFile(sha(prefix + id) + ".pcm")); };
        std::map<String, std::shared_ptr<Spool>> spools;
        StringArray warnings;
        for (auto index : group.members) {
            auto &id = sources->routes[index].id;
            if (spools.count(id)) continue;
            auto existing = describe(path(id));
            if (existing.file) {
                existing.file->setLastModificationTime(juce::Time::getCurrentTime());
                spools[id] = std::make_shared<Spool>(std::move(existing));
                continue;
            }
            budget(group.work, cancel);
            juce::ScopedNoDenormals noDenormals;
            for (auto &stem : renderMixGroup(s, r, *tracks.at(id), prefs, rate, cancel)) {
                checkCancel(cancel);
                auto f = path(stem.id);
                if (auto peer = describe(f); peer.file && stem.notice.isEmpty()) {
                    spools[stem.id] = std::make_shared<Spool>(std::move(peer));
                    continue;
                }
                if (stem.notice.isNotEmpty()) {
                    warnings.addIfNotAlreadyThere(tracks.at(stem.id)->sourceName() + "  " + stem.notice);
                    auto temp = std::make_shared<juce::TemporaryFile>(dir.getChildFile("failed.pcm"));
                    f = std::shared_ptr<File>(new File(temp->getFile()), [temp](File *file) {
                        file->withFileExtension("json").deleteFile();
                        delete file;
                    });
                }
                spools[stem.id] = std::make_shared<Spool>(writeSpool(f, stem, cancel, fileId(s.source)));
                auto bytes = f->getSize();
                auto previous = written.fetch_add(bytes);
                if (previous / evictionStep != (previous + bytes) / evictionStep) trimCache(dir, cap);
            }
            require(spools.count(id), "Unable to prepare " + id);
        }
        for (auto index : group.members) {
            auto &route = sources->routes[index];
            auto spool = spools.at(route.id);
            {
                std::lock_guard lock(sources->mutex);
                route.after = spool;
            }
            auto metaFile = spool->file->withFileExtension("json");
            auto meta = juce::JSON::parse(metaFile);
            const auto startSample = std::llround(stretch.start * rate);
            auto stats = meta["meter"];
            double match = stats["match"], level = stats["level"];
            if (!stats.isObject() || static_cast<juce::int64>(stats["start"]) != startSample ||
                static_cast<juce::int64>(stats["frames"]) != juce::int64(total)) {
                HunYinQiMeter dry(rate), wet(rate);
                double energy = 0;
                for (size_t pos = 0; pos < total;) {
                    checkCancel(cancel);
                    auto n = std::min<size_t>(65536, total - pos);
                    auto start = startSample + int64_t(pos);
                    dry.pushLoudness(beforeWindow(route, start, n, rate));
                    auto after = readSpool(*spool, start, n);
                    wet.pushLoudness(after);
                    for (auto &ch : after)
                        energy += std::inner_product(ch.begin(), ch.end(), ch.begin(), 0.);
                    pos += n;
                }
                auto a = dry.reading().integrated, b = wet.reading().integrated;
                match = a <= silenceDb || b <= silenceDb ? 1. : std::pow(10., std::clamp(b - a, -36., 36.) / 20.);
                level = powerDb(energy / (total * double(spool->channels)));
                stats = object();
                put(stats, "start", juce::int64(startSample));
                put(stats, "frames", juce::int64(total));
                put(stats, "match", match);
                put(stats, "level", level);
                put(meta, "meter", stats);
                saveJson(metaFile, meta);
            }
            std::lock_guard lock(publisher);
            if (!spool->clips.empty()) section->clips[route.id] = {spool, &spool->clips};
            section->matches[route.id] = match;
            if (streamed) section->matchesByRoute[index] = match;
            section->levels[route.id] = level;
            section->monoChanges[route.id] = spool->monoChange;
            section->processed.insert(route.id);
            if (section->pages && (section->processed.size() == 1 ||
                                   std::chrono::steady_clock::now() - last > std::chrono::milliseconds(100))) {
                section->pages->refresh();
                emit();
                last = std::chrono::steady_clock::now();
            }
        }
        if (channelsPrepared) channelsPrepared(int(group.members.size()));
        std::lock_guard lock(publisher);
        notices.addArray(warnings);
    };
    const auto limit = dspGroupBudget(groupBudget);
    uint64_t inUse = 0;
    int workers = groups.empty() ? 0 : std::clamp(cpus - 1, 1, 4);
    juce::ThreadPool pool(juce::ThreadPoolOptions{}.withThreadName("Mixer DSP")
                              .withNumberOfThreads(std::max(1, workers))
                              .withDesiredThreadPriority(juce::Thread::Priority::low));
    const bool hasReference = sources->reference != File{};
    std::atomic<bool> referencePending{hasReference && streamed && section->processed.empty() &&
                                       workers > 0 && groups.size() >= size_t(workers)};
    MixerJobs jobs(pool);
    section->dspWorkers = pool.getNumThreads();
    if (hasReference && !referencePending) jobs.add(alignReference);
    for (int i = 0; i < workers; ++i)
        jobs.add([&] {
            lowerPriority();
            juce::ScopedValueSetter bind(MixerDspJobs::current, workers > 1 ? &scheduler : nullptr);
            try {
                for (;;) {
                    checkCancel(cancel);
                    Group *chosen = nullptr;
                    {
                        std::unique_lock lock(scheduler.mutex);
                        {
                            juce::ScopedNoDenormals noDenormals;
                            if (scheduler.help(lock)) continue;
                        }
                        if (failed) return;
                        auto fits = [&](const Group &g) {
                            return !g.claimed && (!inUse || inUse + g.work <= limit);
                        };
                        if (priority)
                            for (auto &id : priority()) {
                                auto t = tracks.find(id);
                                if (t == tracks.end()) continue;
                                auto g = groupIndex.find(t->second->sourceGroup);
                                if (g != groupIndex.end() && fits(groups[g->second])) {
                                    chosen = &groups[g->second];
                                    break;
                                }
                            }
                        if (!chosen)
                            for (auto &g : groups)
                                if (fits(g)) {
                                    chosen = &g;
                                    break;
                                }
                        if (!chosen) {
                            if (!inUse && std::all_of(groups.begin(), groups.end(), [](auto &g) { return g.claimed; }))
                                return;
                            scheduler.released.wait(lock);
                            continue;
                        }
                        chosen->claimed = true;
                        inUse += chosen->work;
                        if (onClaim) onClaim(sources->routes[chosen->members.front()].id, inUse);
                    }
                    process(*chosen);
                    {
                        std::lock_guard lock(scheduler.mutex);
                        inUse -= chosen->work;
                    }
                    scheduler.released.notify_all();
                    // A full reference scan can occupy the only available DSP worker.
                    if (referencePending.exchange(false)) alignReference();
                }
            } catch (...) {
                {
                    std::lock_guard lock(scheduler.mutex);
                    failed = true;
                }
                scheduler.released.notify_all();
                throw;
            }
        });
    jobs.get();
    section->xiaoGuoQiChuanJieNotice = notices.joinIntoString("  /  ");
    section->preparingAfter = false;
    if (streamed) {
        section->pages->refresh();
        emit();
    } else {
        for (size_t pos = 0; pos < total;) {
            checkCancel(cancel);
            auto n = std::min(total - pos, size_t(pos ? 4 : 2) * rate);
            section->blocks.push_back(sources->read(pos, n));
            section->ready = pos += n;
            emit();
        }
    }
    trimCache(dir, cap);
    return section;
}
Stereo panSample(const Audio &a, size_t n, double l, double r) {
    if (a.empty() || n >= a[0].size() || (a.size() > 1 && n >= a[1].size()))
        return {};
    if (a.size() == 1)
        return {l * a[0][n], r * a[0][n]};
    // A stereo channel uses balance. Its centre retains the recorded stereo image at unity.
    double normal = std::max(l, r);
    return normal > 0 ? Stereo{a[0][n] * l / normal, a[1][n] * r / normal} : Stereo{};
}
namespace {
template <class Visit>
void visitMix(const HunYinQiSection &s, const HunYinQiDesk &desk, double law, bool after, bool match,
              bool reference, const Cancel &cancel, Visit visit) {
    const bool solo = std::any_of(desk.channels.begin(), desk.channels.end(), [](auto &c) { return c.solo; });
    struct Gain {
        Stereo pan;
        double balance;
    };
    std::map<String, Gain> gains;
    for (auto &c : desk.channels) {
        if (c.mute || (solo && !c.solo)) continue;
        auto [l, r] = panGains(c.pan, law);
        auto gain = faderGain(c.db) * faderGain(desk.master);
        if (!after && match)
            if (auto it = s.matches.find(c.id); it != s.matches.end()) gain *= it->second;
        gains.emplace(c.id, Gain{{gain * l, gain * r}, std::max(l, r)});
    }
    auto add = [](Audio &bus, const Audio &stem, const Gain &gain) {
        if (stem.empty()) return;
        for (size_t c = 0; c < 2; ++c) {
            auto &src = stem[c && stem.size() > 1 ? 1 : 0];
            auto n = int(std::min(bus[c].size(), src.size()));
            auto g = (c ? gain.pan.r : gain.pan.l) / (stem.size() > 1 ? gain.balance : 1.);
            if (g && n) juce::FloatVectorOperations::addWithMultiply(bus[c].data(), src.data(), g, n);
        }
    };
    for (size_t page = 0, pos = 0; pos < s.ready; ++page) {
        checkCancel(cancel);
        if (s.pages && s.pages->offline.stem) {
            auto n = std::min(s.ready - pos, size_t(4) * s.rate);
            require(n && !s.blocks.empty() && s.blocks.front(), "Invalid mixer section");
            Audio bus(2, std::vector<double>(n));
            auto &stems = s.blocks.front()->stems;
            for (size_t i = 0; i < stems.size(); ++i) {
                auto it = gains.find(stems[i].id);
                if (it == gains.end()) continue;
                checkCancel(cancel);
                add(bus, s.pages->offline.stem(i, pos, n, after), it->second);
            }
            auto ref = reference && s.pages->offline.reference ? s.pages->offline.reference(pos, n) : Audio{};
            visit(pos, bus, ref);
            pos += n;
        } else {
            auto block = s.pages ? s.pages->read(page) : s.blocks.at(page);
            require(block && block->frames && block->frames <= s.ready - pos, "Invalid mixer block length");
            Audio bus(2, std::vector<double>(block->frames));
            for (auto &stem : block->stems) {
                auto it = gains.find(stem.id);
                if (it != gains.end())
                    add(bus, after && !stem.after.empty() ? stem.after : stem.before, it->second);
            }
            visit(pos, bus, block->reference);
            pos += block->frames;
        }
    }
}
}
Audio mixSection(const HunYinQiSection &s, const HunYinQiDesk &desk, double law, bool after, bool match,
                 const Cancel &cancel) {
    Audio out(2, std::vector<double>(s.ready));
    visitMix(s, desk, law, after, match, false, cancel, [&](size_t pos, const Audio &bus, const Audio &) {
        for (size_t c = 0; c < 2; ++c)
            std::copy(bus[c].begin(), bus[c].end(), out[c].begin() + pos);
    });
    return out;
}
double referenceMatch(const HunYinQiSection &source, HunYinQiDesk desk, double law, const Cancel &cancel) {
    desk.master = 0;
    HunYinQiMeter master(source.rate), reference(source.rate);
    visitMix(source, desk, law, true, false, true, cancel, [&](size_t, const Audio &bus, const Audio &ref) {
        if (ref.empty()) return;
        master.pushLoudness(bus);
        if (ref.size() == 1)
            for (auto sample : ref.front())
                reference.push(sample, sample);
        else
            reference.pushLoudness(ref);
    });
    double m = master.reading().integrated, r = reference.reading().integrated;
    return m <= silenceDb || r <= silenceDb ? 1. : std::pow(10., std::clamp(m - r, -48., 48.) / 20.);
}
void trimMix(Audio &a, int rate) {
    if (a.empty() || a.front().empty())
        return;
    size_t first = a.front().size(), end = 0;
    for (auto &ch : a)
        for (size_t i = 0; i < ch.size(); ++i)
            if (std::abs(ch[i]) > 1.e-6) {
                first = std::min(first, i);
                end = std::max(end, i + 1);
            }
    if (!end) {
        for (auto &ch : a)
            ch.assign(1, 0);
        return;
    }
    for (auto &ch : a) {
        ch = std::vector<double>(ch.begin() + first, ch.begin() + end);
        size_t fade = std::min(ch.size() / 2, (size_t)(rate * .005));
        for (size_t i = 0; i < fade; ++i) {
            double g = i / (double)fade;
            ch[i] *= g;
            ch[ch.size() - 1 - i] *= g;
        }
    }
}
double exportGain(double db, OverDecision decision) {
    if (decision == OverDecision::cancel)
        return -1.;
    return decision == OverDecision::lower && db > 0 ? std::pow(10., -db / 20) : 1.;
}
String exportDescription(String f, int bits, int rate, int kbps) {
    String encoding = f == "MP3"   ? String(kbps) + " kbps"
                      : f == "OGG" ? String("Vorbis")
                                   : String(f == "FLAC" || f == "AIFF" ? std::min(bits, 24) : bits) +
                                         (f == "WAV" && bits == 32 ? " bit float" : " bit");
    return f + " · "_js + encoding + " · "_js +
           (rate % 1000 == 0 ? String(rate / 1000) : String(rate / 1000., 1)) + " kHz";
}
File exportMix(const Audio &a, int sourceRate, const File &dir, const String &name, String fmt, int bits, int rate,
               const Settings &s, double gain, const Cancel &cancel) {
    require(a.size() == 2 && !a[0].empty() && a[0].size() == a[1].size() && sourceRate >= 4000 &&
                sourceRate <= 768000 && rate >= 4000 && rate <= 768000 && std::isfinite(gain) && gain >= 0 &&
                (bits == 16 || bits == 24 || bits == 32),
            "Invalid export request");
    checkCancel(cancel);
    std::unique_ptr<juce::AudioFormat> codec;
    String ext;
    if (fmt == "WAV") {
        codec = std::make_unique<juce::WavAudioFormat>();
        ext = ".wav";
    } else if (fmt == "AIFF") {
        codec = std::make_unique<juce::AiffAudioFormat>();
        ext = ".aiff";
        bits = std::min(bits, 24);
    } else if (fmt == "FLAC") {
        codec = std::make_unique<juce::FlacAudioFormat>();
        ext = ".flac";
        bits = std::min(bits, 24);
    } else if (fmt == "OGG") {
        codec = std::make_unique<juce::OggVorbisAudioFormat>();
        ext = ".ogg";
        bits = 32;
    } else if (fmt == "MP3" && s.lame.existsAsFile()) {
        codec = std::make_unique<juce::LAMEEncoderAudioFormat>(s.lame);
        ext = ".mp3";
        bits = 16;
    }
    require(codec != nullptr, "Encoder not available");
    require(dir.createDirectory().wasOk(), "Cannot create exports folder");
    Audio converted;
    if (rate != sourceRate)
        converted = resample(a, sourceRate, rate);
    auto &audio = rate == sourceRate ? a : converted;
    juce::TemporaryFile temp(dir.getChildFile("writing" + ext));
    std::unique_ptr<juce::OutputStream> out = temp.getFile().createOutputStream();
    auto opt = juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(2).withBitsPerSample(bits);
    if (fmt == "MP3")
        opt = opt.withQualityOptionIndex(codec->getQualityOptions().indexOf(String(s.mp3Kbps) + " Kb/s CBR"));
    if (fmt == "OGG")
        opt = opt.withQualityOptionIndex(6);
    auto writer = codec->createWriterFor(out, opt);
    require(writer != nullptr, fmt + " encoder rejected " + String(rate) + " Hz / " + String(bits) + " bit");
    juce::Random rng(0x4d5850);
    std::array<std::array<int, 4096>, 2> data;
    const int *ptr[]{data[0].data(), data[1].data(), nullptr};
    for (size_t pos = 0; pos < audio[0].size(); pos += 4096) {
        checkCancel(cancel);
        int n = (int)std::min<size_t>(4096, audio[0].size() - pos);
        for (int c = 0; c < 2; ++c)
            for (int j = 0; j < n; ++j) {
                double v = audio[c][pos + j] * gain;
                if (writer->isFloatingPoint())
                    data[c][j] = std::bit_cast<int>((float)v);
                else {
                    double scale = std::ldexp(1., bits - 1),
                           noise = (bits < 32 && v != 0) ? rng.nextDouble() - rng.nextDouble() : 0.;
                    auto q = (int64_t)std::clamp(std::round(v * scale + noise), -scale, scale - 1);
                    data[c][j] = (int)(q * (int64_t(1) << (32 - bits)));
                }
            }
        require(writer->write(ptr, n), "Export write failed");
    }
    writer.reset();
    checkCancel(cancel);
    require(temp.getFile().getSize() > 0, "Encoder produced no audio");
    juce::AudioFormatManager readers;
    readers.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> verify(readers.createReaderFor(temp.getFile()));
    require(verify && verify->lengthInSamples > 0, fmt + " export could not be decoded");
    verify.reset();
    auto base = safeName(name);
    auto dest = dir.getChildFile(base + ext);
    juce::InterProcessLock lock("QianZou-exports-" + fileId(dir));
    require(lock.enter(3000), "Exports folder busy");
    for (int i = 2; dest.exists(); ++i)
        dest = dir.getChildFile(base + " (" + String(i) + ")" + ext);
    // A hard link publishes the finished file atomically and fails if another writer claimed the name.
    std::error_code ec;
    const auto from = std::filesystem::u8path(temp.getFile().getFullPathName().toStdString());
    const auto to = std::filesystem::u8path(dest.getFullPathName().toStdString());
    std::filesystem::create_hard_link(from, to, ec);
    if (ec) {
        ec.clear();
        require(
            std::filesystem::copy_file(from, to, std::filesystem::copy_options::none, ec),
            "Cannot publish " + dest.getFileName());
    }
    return dest;
}
} // namespace qianzou
