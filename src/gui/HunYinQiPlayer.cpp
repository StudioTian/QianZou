#include "HunYinQiPlayer.h"
namespace qianzou::ui {
HunYinQiPlayer::HunYinQiPlayer() = default;
HunYinQiPlayer::~HunYinQiPlayer() {
    stop();
    if (devices) devices->removeAudioCallback(&output);
    output.setSource(nullptr);
}
void HunYinQiPlayer::update(std::shared_ptr<const HunYinQiSection> section, const HunYinQiDesk &desk, double law,
                       MonitorSettings ctl) {
    if (!section || section->blocks.empty())
        return;
    auto scene = std::make_shared<Scene>();
    scene->section = std::move(section);
    scene->controls = ctl;
    scene->master = faderGain(desk.master);
    auto prior = next.load();
    for (auto &s : scene->section->blocks.front()->stems) {
        auto it = std::find_if(desk.channels.begin(), desk.channels.end(), [&](auto &c) { return c.id == s.id; });
        Route r;
        int index = (int)(it - desk.channels.begin());
        scene->names.add(s.id);
        if (it != desk.channels.end()) {
            auto [l, rr] = panGains(it->pan, law);
            r = {index, l, rr, desk.audible(index) ? faderGain(it->db) : 0., desk.primary == index};
        } else
            r.fader = 0;
        if (scene->section->matches.count(s.id))
            r.yinLiangPiPei = scene->section->matches.at(s.id);
        scene->routes.push_back(r);
        int old = prior ? prior->names.indexOf(s.id) : -1;
        scene->meters.push_back(old >= 0 ? prior->meters[old] : std::make_shared<Readout>());
    }
    if (!playing() && (position() < scene->section->stretch.start ||
                       position() >= scene->section->stretch.start + scene->section->stretch.length))
        seek(scene->section->stretch.start);
    next.store(scene);
}
juce::Result HunYinQiPlayer::play() {
    if (!next.load())
        return juce::Result::fail("Preparing the mixer");
    if (!devices) devices = std::make_unique<juce::AudioDeviceManager>();
    if (!devices->getCurrentAudioDevice()) {
        auto error = devices->initialiseWithDefaultDevices(0, 2);
        if (error.isNotEmpty())
            return juce::Result::fail(error);
        output.setSource(this);
        devices->addAudioCallback(&output);
    }
    running = true;
    return juce::Result::ok();
}
void HunYinQiPlayer::stop() { running = false; }
void HunYinQiPlayer::seek(double at) {
    clock = at;
    requested = at;
}
HunYinQiPlayer::Frame HunYinQiPlayer::sample(const Scene &scene, double time, bool record) {
    Frame out;
    auto &section = *scene.section;
    double frame = (time - section.stretch.start) * section.rate;
    if (frame < 0 || frame >= section.ready)
        return out;
    size_t offset = (size_t)frame, head = 2 * section.rate, step = 4 * section.rate;
    size_t bi = offset < head ? 0 : 1 + (offset - head) / step;
    auto &block = *section.blocks[bi];
    size_t i = bi ? (offset - head) % step : offset, j = std::min(i + 1, block.frames - 1);
    double frac = frame - offset;
    for (size_t k = 0; k < block.stems.size(); ++k) {
        auto &route = scene.routes[k];
        auto &s = block.stems[k];
        auto &a = scene.controls.after ? s.after : s.before;
        double gain = !scene.controls.after && scene.controls.yinLiangPiPei ? route.yinLiangPiPei : 1.;
        if (route.selected) {
            for (auto &ch : a)
                out.preSquared += std::pow(std::lerp(ch[i], ch[j], frac) * gain, 2) / a.size();
        }
        auto one = panSample(a, i, route.l, route.r), two = panSample(a, j, route.l, route.r);
        double g = gain * route.fader;
        double l = g * std::lerp(one.l, two.l, frac), r = g * std::lerp(one.r, two.r, frac);
        out.master.l += l;
        out.master.r += r;
        if (record) {
            auto &m = *scene.meters[k];
            for (int c = 0; c < std::min(2, (int)a.size()); ++c) {
                float v = (float)(g * std::lerp(a[c][i], a[c][j], frac));
                m.pk[c].store(std::max(std::abs(v), m.pk[c].load(std::memory_order_relaxed) * .99987f),
                              std::memory_order_relaxed);
                auto power = m.rms[c].load(std::memory_order_relaxed);
                m.rms[c].store(power + .0002f * (v * v - power), std::memory_order_relaxed);
            }
        }
    }
    out.master.l *= scene.master;
    out.master.r *= scene.master;
    out.monitor = out.master;
    if (scene.controls.ref && !block.reference.empty()) {
        auto &a = block.reference;
        double g = scene.master * scene.controls.refGain;
        out.monitor.l = g * std::lerp(a[0][i], a[0][j], frac);
        out.monitor.r = g * std::lerp(a.back()[i], a.back()[j], frac);
    }
    if (scene.controls.mono)
        out.monitor.l = out.monitor.r = (out.monitor.l + out.monitor.r) * .5;
    double boost = scene.controls.boost == 6 ? 1.995262 : scene.controls.boost == 10 ? 3.162278 : 1.;
    out.monitor.l *= boost;
    out.monitor.r *= boost;
    return out;
}
void HunYinQiPlayer::getNextAudioBlock(const juce::AudioSourceChannelInfo &info) {
    info.clearActiveBufferRegion();
    auto target = next.load();
    if (!target)
        return;
    double jump = requested.exchange(-1);
    if (jump >= 0)
        cursor = jump;
    if (!running)
        return;
    if (target != active) {
        auto &s = *target->section;
        bool inside = cursor >= s.stretch.start && cursor < s.stretch.start + s.stretch.length;
        if (!active || !inside || (cursor - s.stretch.start) * s.rate < s.ready) {
            previous = active;
            oldCursor = cursor;
            active = target;
            blend = previous ? 0. : 1.;
            if (!inside)
                cursor = s.stretch.start;
        }
    }
    if (!active)
        return;
    int left = info.numSamples, offset = 0;
    while (left > 0 && running) {
        int n = std::min(left, capacity / 4), first = 0, firstCount = 0, second = 0, secondCount = 0, stored = 0;
        fifo.prepareToWrite(n, first, firstCount, second, secondCount);
        int count = firstCount + secondCount;
        auto &s = *active->section;
        for (int i = 0; i < n; ++i) {
            if (cursor >= s.stretch.start + s.stretch.length) {
                if (active->controls.loop)
                    cursor = s.stretch.start;
                else {
                    running = false;
                    cursor = s.stretch.start;
                    break;
                }
            }
            if ((cursor - s.stretch.start) * s.rate >= s.ready)
                break;
            auto f = sample(*active, cursor, true);
            if (previous && blend < 1) {
                auto old = sample(*previous, oldCursor, false);
                f.monitor = {std::lerp(old.monitor.l, f.monitor.l, blend),
                             std::lerp(old.monitor.r, f.monitor.r, blend)};
                blend = std::min(1., blend + 1. / (.01 * deviceRate));
                oldCursor += 1 / deviceRate;
            }
            for (int c = 0; c < info.buffer->getNumChannels(); ++c)
                info.buffer->setSample(c, info.startSample + offset + i,
                                       (float)(c % 2 ? f.monitor.r : f.monitor.l));
            if (i < count) {
                history[i < firstCount ? first + i : second + i - firstCount] = f;
                ++stored;
            }
            cursor += 1 / deviceRate;
        }
        fifo.finishedWrite(stored);
        offset += n;
        left -= n;
    }
    clock = cursor;
}
void HunYinQiPlayer::resetMeter() {
    accumulator.reset(meterRate = liveRate);
    meter = {};
}
void HunYinQiPlayer::tick(double elapsed, int ms) {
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
    if (auto scene = next.load())
        for (int i = 0; i < scene->names.size(); ++i)
            for (int c = 0; c < 2; ++c) {
                auto &b = bars[scene->names[i]][c];
                auto &r = *scene->meters[i];
                b.peak = playing() ? r.pk[c].load() : b.peak * .85f;
                b.rms = playing() ? std::sqrt(r.rms[c].load()) : b.rms * .85f;
            }
}
} // namespace qianzou::ui
