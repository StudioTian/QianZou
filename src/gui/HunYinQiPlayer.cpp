#include "HunYinQiPlayer.h"
namespace qianzou::ui {
HunYinQiPlayer::HunYinQiPlayer(DeviceFactory factory) : makeDevices(std::move(factory)) {}
HunYinQiPlayer::~HunYinQiPlayer() {
    stop();
    if (devices) devices->removeAudioCallback(this);
}
void HunYinQiPlayer::update(std::shared_ptr<const HunYinQiSection> section, const HunYinQiDesk &desk, double law,
                       MonitorSettings ctl) {
    if (!section || section->blocks.empty() || !section->blocks.front())
        return;
    auto scene = std::make_shared<Scene>();
    scene->section = std::move(section);
    scene->controls = ctl;
    scene->master = faderGain(desk.master);
    auto routing = std::make_shared<Routing>();
    routing->routeAtStrip.resize(desk.channels.size(), -1);
    std::map<String, int> channels;
    for (int i = 0; i < int(desk.channels.size()); ++i)
        channels.emplace(desk.channels[i].id, i);
    std::map<String, std::shared_ptr<Readout>> readings;
    if (newest)
        for (int i = 0; i < newest->routing->names.size(); ++i)
            readings.emplace(newest->routing->names[i], newest->routing->meters[i]);
    scene->hasSolo = std::any_of(desk.channels.begin(), desk.channels.end(), [](auto &c) { return c.solo; });
    scene->selected = desk.primary;
    for (auto &s : scene->section->blocks.front()->stems) {
        Route r;
        r.fader = 0;
        auto k = routing->meters.size();
        routing->names.add(s.id);
        if (auto it = channels.find(s.id); it != channels.end()) {
            auto index = it->second;
            routing->routeAtStrip[index] = int(k);
            auto &channel = desk.channels[index];
            auto [l, rr] = panGains(channel.pan, law);
            r = {index, l, rr, channel.mute ? 0. : faderGain(channel.db), channel.solo};
        }
        if (scene->section->matches.count(s.id))
            r.yinLiangPiPei = scene->section->matches.at(s.id);
        if (k % Scene::pageSize == 0) scene->channels.push_back(std::make_shared<Scene::Page>());
        scene->channels.back()->at(k % Scene::pageSize) = r;
        auto it = readings.find(s.id);
        routing->meters.push_back(it != readings.end() ? it->second : std::make_shared<Readout>());
    }
    scene->routing = std::move(routing);
    if (!playing() && (position() < scene->section->stretch.start ||
                       position() >= scene->section->stretch.start + scene->section->stretch.length))
        seek(scene->section->stretch.start);
    publish(std::move(scene));
}
void HunYinQiPlayer::updateChannels(std::shared_ptr<const HunYinQiSection> section, const HunYinQiDesk &desk,
                                    const std::set<int> &changed, bool hasSolo, double law, MonitorSettings controls) {
    if (!section || !newest) return;
    auto scene = std::make_shared<Scene>(*newest);
    scene->section = std::move(section);
    scene->selected = desk.primary;
    scene->hasSolo = hasSolo;
    scene->controls = controls;
    scene->master = faderGain(desk.master);
    for (int i : changed) {
        if (!juce::isPositiveAndBelow(i, int(scene->routing->routeAtStrip.size()))) continue;
        auto k = scene->routing->routeAtStrip[i];
        if (k < 0) continue;
        auto index = size_t(k) / Scene::pageSize;
        auto &page = scene->channels[index];
        if (page == newest->channels[index]) page = std::make_shared<Scene::Page>(*page);
        auto &r = (*page)[size_t(k) % Scene::pageSize];
        auto &channel = desk.channels[i];
        std::tie(r.l, r.r) = panGains(channel.pan, law);
        r.fader = channel.mute ? 0. : faderGain(channel.db);
        r.solo = channel.solo;
    }
    publish(std::move(scene));
}
void HunYinQiPlayer::updateMatches(std::shared_ptr<const HunYinQiSection> section) {
    if (!newest || newest->controls.after || !newest->controls.yinLiangPiPei) return;
    auto scene = std::make_shared<Scene>(*newest);
    scene->section = std::move(section);
    publish(std::move(scene));
}
void HunYinQiPlayer::publish(std::shared_ptr<const Scene> scene) {
    if (newest) retired.push_back(std::move(newest));
    newest = std::move(scene);
    next.store(newest.get());
    collectScenes();
}
void HunYinQiPlayer::collectScenes() {
    // Sample the callback's persistent roots between two equal even epochs.
    auto epoch = callbackEpoch.load();
    if (epoch & 1u) return;
    auto a = pinnedActive.load(), p = pinnedPrevious.load();
    if (callbackEpoch.load() == epoch)
        std::erase_if(retired, [&](auto &scene) { return scene.get() != a && scene.get() != p; });
}
juce::Result HunYinQiPlayer::play() {
    if (!next.load())
        return juce::Result::fail("Preparing the mixer");
    if (!devices) devices = makeDevices();
    if (!devices->getCurrentAudioDevice()) {
        auto error = devices->initialiseWithDefaultDevices(0, 2);
        if (error.isNotEmpty())
            return juce::Result::fail(error);
        devices->addAudioCallback(this);
    }
    running = true;
    return juce::Result::ok();
}
void HunYinQiPlayer::stop() { running = false; }
void HunYinQiPlayer::seek(double at) {
    clock = at;
    requested = at;
}
template <typename Counter>
int HunYinQiPlayer::render(const Scene &scene, double seconds, Frame *frames, int count, bool meters, Counter counter) {
    if constexpr (std::is_null_pointer_v<Counter>) {
        if (renderTrace) return render(scene, seconds, frames, count, meters, renderTrace);
    }
    auto &s = *scene.section;
    double at = (seconds - s.stretch.start) * s.rate;
    if (std::abs(at - std::round(at)) < 1.e-6) at = std::round(at);
    if (!(at >= 0 && at < s.ready) || s.blocks.empty()) return 0;
    size_t offset = size_t(at), first = 2u * s.rate, step = 4u * s.rate;
    size_t page = s.pages ? offset / s.pages->pageFrames : offset < first ? 0 : 1 + (offset - first) / step;
    size_t local = s.pages ? offset % s.pages->pageFrames : page ? (offset - first) % step : offset;
    auto acquire = [&](size_t index, int &slot, bool prefetch) -> const HunYinQiBlock * {
        if (!s.pages) return index < s.blocks.size() ? s.blocks[index].get() : nullptr;
        const auto *b = s.pages->acquire(index, slot, prefetch);
        if constexpr (std::is_same_v<Counter, RenderTrace *>) {
            if (b) {
                auto address = reinterpret_cast<uintptr_t>(b);
                ++counter->acquired;
                counter->pageChanges += index != counter->lastPage || address != counter->lastBlock;
                counter->lastPage = index;
                counter->lastBlock = address;
            }
        }
        return b;
    };
    int slot = -1;
    auto *block = acquire(page, slot, true);
    if (!block || local >= block->frames) {
        if (s.pages) s.pages->release(slot);
        return 0;
    }
    double ratio = s.rate / deviceRate;
    double start = local + (at - offset);
    int n = std::clamp(int(std::ceil((double(block->frames) - start) / ratio)), 0, count);
    std::fill_n(frames, n, Frame{});
    bool native = ratio == 1. && start == double(local);
    std::array<size_t, 512> sourceIndex;
    std::array<double, 512> fraction;
    const HunYinQiBlock *following = nullptr;
    int followingSlot = -1;
    if (!native) {
        for (int j = 0; j < n; ++j) {
            double x = start + j * ratio;
            sourceIndex[j] = std::min(size_t(x), block->frames - 1);
            fraction[j] = x - sourceIndex[j];
        }
        if (n && sourceIndex[n - 1] + 1 == block->frames && offset - local + block->frames < s.ready)
            following = acquire(page + 1, followingSlot, false);
    }
    auto read = [&](const auto &lane, int j, const std::vector<double> *continuation) {
        if (native) return lane[local + j];
        size_t i = sourceIndex[j];
        double other = i + 1 < lane.size()                      ? lane[i + 1]
                       : continuation && !continuation->empty() ? continuation->front()
                                                                : lane[i];
        return lane[i] + fraction[j] * (other - lane[i]);
    };
    std::array<double, 512> leftBus{}, rightBus{}, converted;
    int firstColumn = firstStrip.load(std::memory_order_relaxed),
        endColumn = endStrip.load(std::memory_order_relaxed);
    int split = rowSplit.load(std::memory_order_relaxed);
    const auto routes = std::min(scene.routing->meters.size(), block->stems.size());
    if constexpr (std::is_same_v<Counter, RenderTrace *>) counter->routeVisits += routes;
    for (size_t k = 0; k < routes; ++k) {
        const auto &r = (*scene.channels[k / Scene::pageSize])[k % Scene::pageSize];
        auto &stem = block->stems[k];
        auto &audio = scene.controls.after && !stem.after.empty() ? stem.after : stem.before;
        if constexpr (std::is_same_v<Counter, RenderTrace *>) counter->wetRouteVisits += &audio == &stem.after;
        if (audio.empty() || !block->frames) continue;
        double match = 1.;
        if (!scene.controls.after && scene.controls.yinLiangPiPei)
            match = k < s.matchesByRoute.size() ? s.matchesByRoute[k] : r.yinLiangPiPei;
        double g = !scene.hasSolo || r.solo ? match * r.fader : 0.;
        bool selected = r.index >= 0 && r.index == scene.selected;
        double norm = audio.size() == 1 ? 1. : std::max(r.l, r.r);
        int column = r.index < split ? r.index : r.index - split;
        bool meterStrip = meters && column >= firstColumn && column < endColumn;
        if (!meterStrip && ((!g && !selected) || (native && scene.controls.after && stem.silentAfter))) continue;
        for (size_t c = 0; c < audio.size(); ++c) {
            if constexpr (std::is_same_v<Counter, RenderTrace *>) ++counter->laneVisits;
            auto &lane = audio[c];
            if (lane.size() < block->frames) continue;
            double left = (c == 0 ? g * r.l / norm : 0.);
            double right = (audio.size() == 1 || c == 1 ? g * r.r / norm : 0.);
            const double *samples = lane.data() + local;
            if (!native) {
                const std::vector<double> *continuation = nullptr;
                if (following && k < following->stems.size()) {
                    auto &nextAudio = scene.controls.after && !following->stems[k].after.empty()
                                          ? following->stems[k].after
                                          : following->stems[k].before;
                    if (c < nextAudio.size()) continuation = &nextAudio[c];
                }
                for (int j = 0; j < n; ++j)
                    converted[j] = read(lane, j, continuation);
                samples = converted.data();
            }
            if (left != 0.) juce::FloatVectorOperations::addWithMultiply(leftBus.data(), samples, left, n);
            if (right != 0.) juce::FloatVectorOperations::addWithMultiply(rightBus.data(), samples, right, n);
            if (selected) {
                const double scale = match * match / audio.size();
                for (int j = 0; j < n; ++j)
                    frames[j].preSquared += scale * samples[j] * samples[j];
            }
            if (meterStrip && c < 2) {
                auto &meter = *scene.routing->meters[k];
                auto peak = meter.pk[c].load(std::memory_order_relaxed);
                auto power = meter.rms[c].load(std::memory_order_relaxed);
                for (int j = 0; j < n; ++j) {
                    auto v = float(samples[j] * g);
                    peak = std::max(std::abs(v), peak * .99987f);
                    power += .0002f * (v * v - power);
                }
                meter.pk[c].store(peak, std::memory_order_relaxed);
                meter.rms[c].store(power, std::memory_order_relaxed);
            }
        }
    }
    double boost = scene.controls.boost == 6 ? 1.995262 : scene.controls.boost == 10 ? 3.162278 : 1.;
    for (int j = 0; j < n; ++j) {
        auto &f = frames[j];
        f.master = {leftBus[j] * scene.master, rightBus[j] * scene.master};
        f.monitor = f.master;
        if (scene.controls.ref && !block->reference.empty() && block->reference.front().size() >= block->frames &&
            block->reference.back().size() >= block->frames) {
            double gain = scene.master * scene.controls.refGain;
            auto *more = following && !following->reference.empty() ? &following->reference : nullptr;
            f.monitor = {gain * read(block->reference.front(), j, more ? &more->front() : nullptr),
                         gain * read(block->reference.back(), j, more ? &more->back() : nullptr)};
        }
        if (scene.controls.mono) f.monitor.l = f.monitor.r = (f.monitor.l + f.monitor.r) * .5;
        f.monitor.l *= boost;
        f.monitor.r *= boost;
    }
    if (s.pages) {
        s.pages->release(followingSlot);
        s.pages->release(slot);
    }
    return n;
}
template int HunYinQiPlayer::render(const Scene &, double, Frame *, int, bool, RenderTrace *);
void HunYinQiPlayer::audioDeviceIOCallbackWithContext(const float *const *, int, float *const *outputs,
                                                      int channels, int samples,
                                                      const juce::AudioIODeviceCallbackContext &) {
    if (samples <= 0) return;
    juce::ScopedNoDenormals noDenormals;
    std::array<float *, 2> stereo{};
    int used = 0;
    for (int i = 0; i < channels; ++i) {
        if (!outputs[i]) continue;
        if (used < 2)
            stereo[used++] = outputs[i];
        else
            juce::FloatVectorOperations::clear(outputs[i], samples);
    }
    if (used) {
        juce::AudioBuffer<float> buffer(stereo.data(), used, samples);
        getNextAudioBlock({&buffer, 0, samples});
    }
}
void HunYinQiPlayer::getNextAudioBlock(const juce::AudioSourceChannelInfo &info) {
    if (!info.buffer || info.numSamples <= 0) return;
    info.clearActiveBufferRegion();
    if (!running) {
        if (active || previous) {
            ++callbackEpoch;
            active = previous = nullptr;
            pinnedActive = pinnedPrevious = nullptr;
            ++callbackEpoch;
        }
        return;
    }
    ++callbackEpoch;
    auto target = next.load();
    double jump = requested.exchange(-1);
    auto startAt = [&](double at) {
        cursor = cursorOrigin = at;
        emittedFrames = 0;
    };
    if (jump >= 0) startAt(jump);
    if (target && target != active) {
        auto &s = *target->section;
        bool inside = cursor >= s.stretch.start && cursor < s.stretch.start + s.stretch.length;
        if (!active || !inside || (cursor - s.stretch.start) * s.rate < s.ready) {
            previous = active;
            oldCursor = cursor;
            active = target;
            blend = previous ? 0. : 1.;
            if (!inside) startAt(s.stretch.start);
        }
    }
    std::array<Frame, 512> mixed, old;
    for (int pos = 0; active && pos < info.numSamples;) {
        auto &s = *active->section;
        if (cursor >= s.stretch.start + s.stretch.length - 1.e-7 / s.rate) {
            startAt(s.stretch.start);
            if (!active->controls.loop) {
                running = false;
                break;
            }
        }
        int n = render(*active, cursor, mixed.data(), std::min<int>(mixed.size(), info.numSamples - pos), true);
        if (!n) break;
        if (previous) {
            int blended = render(*previous, oldCursor, old.data(), n, false);
            for (int j = 0; j < blended && blend < 1.; ++j) {
                mixed[j].monitor.l = std::lerp(old[j].monitor.l, mixed[j].monitor.l, blend);
                mixed[j].monitor.r = std::lerp(old[j].monitor.r, mixed[j].monitor.r, blend);
                blend = std::min(1., blend + 1. / (.01 * deviceRate));
            }
            oldCursor += n / deviceRate;
            if (!blended || blend >= 1.) previous = nullptr;
        }
        for (int c = 0; c < info.buffer->getNumChannels(); ++c) {
            auto *out = info.buffer->getWritePointer(c, info.startSample + pos);
            for (int j = 0; j < n; ++j)
                out[j] = float(c % 2 ? mixed[j].monitor.r : mixed[j].monitor.l);
        }
        int j = 0;
        {
            auto write = fifo.write(n);
            write.forEach([&](int i) { history[i] = mixed[j++]; });
        }
        emittedFrames += n;
        cursor = cursorOrigin + emittedFrames / deviceRate;
        pos += n;
    }
    clock = cursor;
    pinnedActive.store(active);
    pinnedPrevious.store(previous);
    ++callbackEpoch;
}
void HunYinQiPlayer::setVisibleStrips(int first, int end, int split) {
    firstStrip.store(first, std::memory_order_relaxed);
    endStrip.store(end, std::memory_order_relaxed);
    rowSplit.store(split, std::memory_order_relaxed);
}
void HunYinQiPlayer::resetMeter() {
    accumulator.reset(meterRate = liveRate);
    meter = {};
}
void HunYinQiPlayer::tick(double elapsed, int ms) {
    collectScenes();
    if (meterRate != liveRate)
        resetMeter();
    accumulator.setBallistics(ms);
    const int count = fifo.getNumReady();
    {
        auto read = fifo.read(count);
        read.forEach([&](int i) {
            auto &f = history[i];
            accumulator.push(f.master.l, f.master.r, f.preSquared);
        });
    }
    if (count == 0 && !playing())
        accumulator.decay(elapsed);
    meter = accumulator.reading();
    if (const auto &scene = newest) {
        auto &routes = *scene->routing;
        int n = int(routes.routeAtStrip.size());
        int split = std::clamp(rowSplit.load(), 0, n);
        auto show = [&](int begin, int length) {
            int first = std::clamp(firstStrip.load(), 0, length);
            int end = std::clamp(endStrip.load(), first, length);
            for (int column = first; column < end; ++column) {
                int i = routes.routeAtStrip[begin + column];
                if (i < 0) continue;
                auto &bar = bars[routes.names[i]];
                auto &r = *routes.meters[i];
                for (int c = 0; c < 2; ++c) {
                    bar[c].peak = playing() ? r.pk[c].load() : bar[c].peak * .85f;
                    bar[c].rms = playing() ? std::sqrt(r.rms[c].load()) : bar[c].rms * .85f;
                }
            }
        };
        show(0, split);
        show(split, n - split);
    }
}
} // namespace qianzou::ui
