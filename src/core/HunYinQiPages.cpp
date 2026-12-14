#include "HunYinQi.h"
#include "HunYinQiReaders.h"
#include <condition_variable>
#include <deque>
#include <thread>
#include <stdexcept>

namespace qianzou {
struct MixerPages::Data {
    static constexpr size_t aheadPages = 4, maxPages = 64;
    struct Slot {
        std::atomic<unsigned> pins{0};
        size_t index = SIZE_MAX, revision = 0;
        bool published = false, startup = false;
        std::shared_ptr<const HunYinQiBlock> block;
    };
    struct Worker final : juce::Thread {
        Worker(Data &d, bool refresh)
            : Thread(refresh ? "Mixer page refresh" : "Mixer read-ahead"), data(d), updates(refresh) {}
        void run() override {
            MixerReadThreads readers(updates ? Priority::normal : Priority::high);
            data.load(updates);
        }
        Data &data;
        const bool updates;
    };
    Reader reader;
    const size_t frames, pageFrames, count;
    std::shared_ptr<const HunYinQiBlock> first;
    std::atomic<size_t> wanted{0}, revision{1};
    std::atomic<bool> stopping{false}, failed{false};
    std::vector<std::atomic<Slot *>> window;
    std::vector<Slot> slots;
    std::atomic<unsigned> acquiring{0};
    std::mutex writers;
    Worker ahead{*this, false}, refresh{*this, true};

    Data(Reader read, size_t length, size_t page)
        : reader(std::move(read)), frames(length), pageFrames(page), count(page && length ? 1 + (length - 1) / page : 0) {}
    ~Data() {
        stopping = true;
        ahead.waitForThreadToExit(-1);
        refresh.waitForThreadToExit(-1);
    }
    std::shared_ptr<const HunYinQiBlock> read(size_t index) const {
        if (index >= count) throw std::runtime_error("Mixer page is unavailable");
        auto start = index * pageFrames;
        return reader(start, std::min(pageFrames, frames - start));
    }
    void prime(size_t startupFrames, size_t startupBytes) {
        first = read(0);
        if (!first || !first->frames) throw std::runtime_error("Empty first mixer page");
        size_t bytes = 0;
        auto charge = [&](const Audio &audio) {
            for (auto &lane : audio) bytes += lane.capacity() * sizeof(double);
        };
        charge(first->reference);
        for (auto &stem : first->stems) {
            charge(stem.before);
            charge(stem.after);
        }
        size_t target = startupFrames ? 1 + (startupFrames - 1) / pageFrames : aheadPages;
        auto ceiling = std::clamp<size_t>(startupBytes / std::max<size_t>(1, bytes), aheadPages, maxPages);
        auto size = std::min(count, std::clamp(target, aheadPages, ceiling));
        window = std::vector<std::atomic<Slot *>>(size);
        slots = std::vector<Slot>(size + 4);
        for (size_t i = 0; i < size; ++i) {
            auto &slot = slots[i];
            try {
                slot.block = i ? read(i) : first;
            } catch (const std::bad_alloc &) {
                if (i < aheadPages) throw;
                break;
            }
            slot.startup = true;
            slot.index = i;
            slot.revision = 1;
            slot.published = true;
            window[i] = &slot;
        }
    }
    void discardPlayed(size_t current) {
        if (window.size() <= aheadPages) return;
        std::array<std::shared_ptr<const HunYinQiBlock>, maxPages> retired;
        std::lock_guard lock(writers);
        for (size_t i = 0; i < window.size(); ++i) {
            auto *slot = window[i].load();
            if (!slot) continue;
            auto keep = slot->startup ? window.size() : aheadPages;
            if (slot->index < current ? current - slot->index == 1 : slot->index - current < keep) continue;
            window[i] = nullptr;
            slot->published = false;
            if (!acquiring.load() && !slot->pins.load()) retired[i] = std::move(slot->block);
        }
    }
    size_t request(bool updates, size_t version) {
        std::lock_guard lock(writers);
        auto current = wanted.load();
        size_t stale = SIZE_MAX;
        for (size_t i = current; i < count && i - current < aheadPages; ++i) {
            auto *slot = window[i % window.size()].load();
            if (!slot || slot->index != i) return updates ? SIZE_MAX : i;
            if (slot->revision < version && stale == SIZE_MAX) stale = i;
        }
        return updates ? stale : SIZE_MAX;
    }
    bool publish(size_t index, size_t version, std::shared_ptr<const HunYinQiBlock> &fresh) {
        std::shared_ptr<const HunYinQiBlock> recycled, retired;
        std::lock_guard lock(writers);
        auto current = wanted.load();
        if (index < current || index - current >= aheadPages) return true;
        auto &entry = window[index % window.size()];
        auto *old = entry.load();
        if (old && old->index == index && old->revision >= version) return true;
        // A reader between loading the directory entry and pinning it may still name a retired slot.
        if (acquiring.load() != 0) return false;
        for (auto &slot : slots) {
            if (slot.published || slot.pins.load() != 0) continue;
            recycled = std::move(slot.block);
            slot.block = std::move(fresh);
            slot.index = index;
            slot.revision = version;
            slot.startup = false;
            slot.published = true;
            entry.store(&slot);
            if (old) {
                old->published = false;
                if (acquiring.load() == 0 && old->pins.load() == 0) retired = std::move(old->block);
            }
            return true;
        }
        return false;
    }
    void warmWindow(size_t current) {
        std::array<std::shared_ptr<const HunYinQiBlock>, aheadPages> blocks;
        {
            std::lock_guard lock(writers);
            for (size_t i = current; i < count && i - current < aheadPages; ++i) {
                auto *slot = window[i % window.size()].load();
                if (!slot || slot->index != i) break;
                blocks[i - current] = slot->block;
            }
        }
        // DSP allocations can push prefetched samples out of the resident set.
        static const size_t stride = std::max(1, juce::SystemStats::getPageSize() / int(sizeof(double)));
        auto touch = [](const Audio &audio) {
            for (auto &lane : audio) {
                if (lane.empty()) continue;
                const volatile double *samples = lane.data();
                for (size_t i = 0; i < lane.size(); i += stride) (void) samples[i];
                (void) samples[lane.size() - 1];
            }
        };
        for (auto &b : blocks) {
            if (!b || stopping || wanted != current) return;
            touch(b->reference);
            for (auto &stem : b->stems) {
                touch(stem.before);
                touch(stem.after);
            }
        }
    }
    void load(bool updates) {
        try {
            size_t previous = SIZE_MAX;
            auto nextWarm = std::chrono::steady_clock::now();
            auto activeUntil = nextWarm;
            while (!stopping) {
                auto version = revision.load();
                auto current = wanted.load();
                if (!updates && current != previous) {
                    discardPlayed(current);
                    previous = current;
                    nextWarm = std::chrono::steady_clock::now();
                    activeUntil = nextWarm + std::chrono::milliseconds(250);
                }
                auto index = request(updates, version);
                if (index != SIZE_MAX) {
                    auto fresh = read(index);
                    while (!stopping && !publish(index, version, fresh)) juce::Thread::sleep(1);
                    continue;
                }
                auto now = std::chrono::steady_clock::now();
                if (!updates && now >= nextWarm) {
                    warmWindow(current);
                    nextWarm = now + std::chrono::milliseconds(now < activeUntil ? 16 : 250);
                }
                juce::Thread::sleep(updates ? 3 : 1);
            }
        } catch (const std::exception &) {
            failed = true;
            stopping = true;
        }
    }
};

namespace {
class PageCleanup {
  public:
    PageCleanup()
        : worker([this] {
              for (;;) {
                  std::unique_ptr<MixerPages> retired;
                  {
                      std::unique_lock lock(mutex);
                      wake.wait(lock, [&] { return quitting || !pending.empty(); });
                      if (pending.empty()) return;
                      retired = std::move(pending.front());
                      pending.pop_front();
                  }
              }
          }) {}
    ~PageCleanup() {
        {
            std::lock_guard lock(mutex);
            quitting = true;
        }
        wake.notify_one();
        worker.join();
    }
    void retire(std::unique_ptr<MixerPages> pages) {
        {
            std::lock_guard lock(mutex);
            pending.push_back(std::move(pages));
        }
        wake.notify_one();
    }

  private:
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<std::unique_ptr<MixerPages>> pending;
    bool quitting = false;
    std::thread worker;
};
}
std::shared_ptr<MixerPages> MixerPages::stream(size_t frames, size_t total, Reader reader, Offline offline,
                                                size_t startupFrames, size_t startupBytes) {
    static PageCleanup cleanup;
    return {new MixerPages(frames, total, std::move(reader), std::move(offline), startupFrames, startupBytes), [](MixerPages *p) {
                p->data->stopping = true;
                cleanup.retire(std::unique_ptr<MixerPages>(p));
            }};
}
MixerPages::MixerPages(size_t frames, size_t total, Reader reader, Offline readers, size_t startupFrames, size_t startupBytes)
    : offline(std::move(readers)), pageFrames(frames), requestedStartupFrames(startupFrames),
      data(std::make_unique<Data>(std::move(reader), total, frames)) {
    if (!data->count) throw std::runtime_error("Empty mixer stream");
    data->prime(startupFrames, startupBytes);
    if (!data->ahead.startThread(juce::Thread::Priority::high) ||
        !data->refresh.startThread(juce::Thread::Priority::normal))
        throw std::runtime_error("Cannot start mixer page readers");
}
MixerPages::~MixerPages() = default;
std::shared_ptr<const HunYinQiBlock> MixerPages::firstBlock() const { return data->first; }
void MixerPages::refresh() { ++data->revision; }
bool MixerPages::failed() const { return data->failed; }
std::shared_ptr<const HunYinQiBlock> MixerPages::read(size_t index) const {
    {
        std::lock_guard lock(data->writers);
        auto *slot = data->window[index % data->window.size()].load();
        if (slot && slot->index == index && slot->revision == data->revision.load()) return slot->block;
    }
    return data->read(index);
}
const HunYinQiBlock *MixerPages::acquire(size_t index, int &pinned, bool prefetch) noexcept {
    pinned = -1;
    if (prefetch) data->wanted = index;
    ++data->acquiring;
    auto *slot = data->window[index % data->window.size()].load();
    if (slot && slot->index == index) {
        ++slot->pins;
        pinned = int(slot - data->slots.data());
    }
    --data->acquiring;
    if (pinned >= 0) return slot->block.get();
    return index == 0 ? data->first.get() : nullptr;
}
void MixerPages::release(int slot) noexcept {
    if (slot >= 0) --data->slots[size_t(slot)].pins;
}
}
