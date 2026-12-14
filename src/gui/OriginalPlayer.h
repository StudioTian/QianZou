#pragma once
#include "AudioSnapshot.h"
#include "core/Processing.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>

namespace qianzou {
inline double auditionBlend(double current,bool after,double rate) {
    double step=1./(.010*rate);
    return current+std::clamp((after?1.:0.)-current,-step,step);
}
inline double auditionSample(double before, double after, double blend, double gain, bool matchBefore) {
    return matchBefore ? std::lerp(before / gain, after, blend) : std::lerp(before, after * gain, blend);
}
// Device creation is deferred until the first audition.
class OriginalPlayer final : private juce::AudioSource {
  public:
    using DeviceFactory = std::function<std::unique_ptr<juce::AudioDeviceManager>()>;
    explicit OriginalPlayer(DeviceFactory factory = [] { return std::make_unique<juce::AudioDeviceManager>(); })
        : makeDevices(std::move(factory)) { formats.registerBasicFormats(); }
    ~OriginalPlayer() override {
        stop();
        if (devices) devices->removeAudioCallback(&output);
        output.setSource(nullptr);
        transport.setSource(nullptr);
        readAhead.stopThread(-1);
    }
    juce::Result select(const File &file, double knownDuration = -1) {
        stop();
        replaceClip(nullptr);
        transport.setSource(nullptr);
        source.reset();
        inPeak = 0;
        outPeak = 0;
        inRms = 0;
        outRms = 0;
        anchor = 0;
        rangeStart = 0;
        rangeEnd = std::max(0., knownDuration);
        timelineCursor = 0;
        resetBlend = true;
        selectedFile = file;
        cachedDuration = std::max(0., knownDuration);
        return file != File{} && knownDuration < 0 ? openSource() : juce::Result::ok();
    }
    void seek(double seconds) {
        anchor = juce::jlimit(0., duration(), seconds);
        if (timelineMode) {
            timelineCursor = anchor;
            pendingSeek = anchor;
            return;
        }
        if (auto a = clip.load()) {
            if (anchor < a->start || anchor >= a->start + a->before[0].size() / a->rate) {
                clipRunning = false;
                clip.store(nullptr);
            } else
                cursor = (anchor - a->start) * a->rate;
        }
        transport.setPosition(anchor);
    }
    void install(std::shared_ptr<const Audition> a, bool after, bool yinLiangPiPei, bool loop) {
        bool running = playing();
        double pos = position();
        processed = after;
        yinLiangPiPeiEnabled = yinLiangPiPei;
        repeat = loop;
        if (timelineMode) {
            replaceClip(std::move(a));
            return;
        }
        mix = 0;
        entryMix = 0;
        anchor = a->start;
        cursor = (pos >= anchor && pos < anchor + a->before[0].size() / a->rate) ? (pos - anchor) * a->rate : 0.;
        clipRunning = running;
        clip.store(std::move(a));
    }
    bool prepared() const { return clip.load() != nullptr; }
    void compare(bool after, bool yinLiangPiPei) {
        processed = after;
        yinLiangPiPeiEnabled = yinLiangPiPei;
    }
    void setLoop(bool loop) { repeat = loop; }
    void useTimeline() { timelineMode = true; }
    double listeningPosition() const { return timelineCursor.load(); }
    void serviceTimeline() {
        if (timelineMode && !timelineRunning && transport.isPlaying()) transport.stop();
        if (timelineMode && !timelineRunning) timelineCursor = anchor;
        std::erase_if(retiredClips, [](const auto &a) { return a.use_count() == 1; });
    }
    void setRange(double first, double end) {
        rangeStart = first;
        rangeEnd = end;
    }
    juce::Result toggle() {
        if (playing()) {
            stop();
            return juce::Result::ok();
        }
        if (!source) {
            if (selectedFile == File{}) return juce::Result::fail("Select a readable track");
            auto result = openSource();
            if (result.failed()) return result;
        }
        if (!devices) devices = makeDevices();
        if (!devices->getCurrentAudioDevice()) {
            auto error = devices->initialiseWithDefaultDevices(0, 2);
            if (error.isNotEmpty())
                return juce::Result::fail(error);
            output.setSource(this);
            devices->addAudioCallback(&output);
        }
        transport.setPosition(anchor);
        if (timelineMode) {
            if (anchor < rangeStart || anchor >= rangeEnd) anchor = rangeStart;
            pendingSeek = anchor;
            timelineCursor = anchor;
            timelineRunning = true;
            transport.start();
            return juce::Result::ok();
        }
        if (auto a = clip.load()) {
            cursor = std::max(0., (anchor - a->start) * a->rate);
            clipRunning = true;
        }
        transport.start();
        return juce::Result::ok();
    }
    void stop() {
        timelineRunning = false;
        clipRunning = false;
        if (transport.isPlaying())
            transport.stop();
        transport.setPosition(anchor);
    }
    bool playing() const { return timelineMode ? timelineRunning.load() : prepared() ? clipRunning.load() : transport.isPlaying(); }
    double position() const {
        if (timelineMode) return playing() ? timelineCursor.load() : anchor;
        if (auto a = clip.load())
            return a->start + cursor.load() / a->rate;
        return playing() ? transport.getCurrentPosition() : anchor;
    }
    double duration() const { return source ? transport.getLengthInSeconds() : cachedDuration; }
    void setGain(double db) { gain = (float)std::pow(10., juce::jlimit(-24., 24., db) / 20.); }
    std::atomic<float> inPeak{}, inRms{}, outPeak{}, outRms{};

  private:
    friend struct AuditionPlaybackTest;
    File selectedFile;
    double cachedDuration = 0;
    juce::Result openSource() {
        std::unique_ptr<juce::AudioFormatReader> r(formats.createReaderFor(selectedFile));
        if (!r) return juce::Result::fail("Cannot open " + selectedFile.getFileName() + " for playback");
        auto rate = r->sampleRate;
        source = std::make_unique<juce::AudioFormatReaderSource>(r.release(), true);
        if (!readAhead.isThreadRunning()) readAhead.startThread();
        transport.setSource(source.get(), 32768, &readAhead, rate);
        return juce::Result::ok();
    }
    AudioSnapshot<Audition> clip;
    std::vector<std::shared_ptr<const Audition>> retiredClips;
    void replaceClip(std::shared_ptr<const Audition> next) {
        // Keep large sample buffers alive until the callback has finished its crossfade.
        if (timelineMode)
            if (auto old = clip.load()) retiredClips.push_back(std::move(old));
        clip.store(std::move(next));
    }
    std::atomic<bool> processed{},yinLiangPiPeiEnabled{},repeat{},clipRunning{};
    std::atomic<double> mix{},entryMix{},cursor{};
    double listenGain=1.;
    double deviceRate=48000;
    bool timelineMode = false;
    std::atomic<bool> timelineRunning{}, resetBlend{};
    std::atomic<double> rangeStart{}, rangeEnd{}, timelineCursor{}, pendingSeek{-1.};
    std::shared_ptr<const Audition> sounding, previous;
    double swapBlend = 1., afterBlend = 0.;
    void timelineBlock(const juce::AudioSourceChannelInfo &info) {
        auto latest = clip.load();
        if (resetBlend.exchange(false)) { sounding.reset(); previous.reset(); }
        if (sounding != latest) {
            previous = std::move(sounding);
            sounding = std::move(latest);
            swapBlend = 0.;
        }
        double pos = timelineCursor.load(), seekTo = pendingSeek.exchange(-1.);
        if (seekTo >= 0.) { pos = seekTo; transport.setPosition(pos); }
        auto first = rangeStart.load(), end = rangeEnd.load();
        for (int done = 0; done < info.numSamples;) {
            if (pos >= end - .5 / deviceRate && timelineRunning) {
                if (repeat && end > first) {
                    pos = first;
                    transport.setPosition(pos);
                    transport.start();
                } else timelineRunning = false;
            }
            if (!timelineRunning) {
                juce::AudioSourceChannelInfo rest(info.buffer, info.startSample + done, info.numSamples - done);
                transport.getNextAudioBlock(rest);
                rest.clearActiveBufferRegion();
                break;
            }
            int n = int(std::clamp(std::round((end - pos) * deviceRate), 1., double(info.numSamples - done)));
            juce::AudioSourceChannelInfo block(info.buffer, info.startSample + done, n);
            transport.getNextAudioBlock(block);
            for (int i = 0; i < n; ++i, pos += 1. / deviceRate) {
                afterBlend = auditionBlend(afterBlend, processed, deviceRate);
                swapBlend = std::min(1., swapBlend + 1. / (.01 * deviceRate));
                for (int c = 0; c < info.buffer->getNumChannels(); ++c) {
                    auto &raw = info.buffer->getWritePointer(c, block.startSample)[i];
                    auto sample = [&](const std::shared_ptr<const Audition> &a) -> double {
                        if (!a || a->after.empty()) return raw;
                        const auto &lane = a->after[std::min(size_t(c), a->after.size()-1)];
                        double frame = (pos - a->start) * a->rate;
                        if (frame < 0 || frame >= lane.size()) return raw;
                        auto j = size_t(frame);
                        double wet = std::lerp(lane[j], lane[std::min(j+1, lane.size()-1)], frame-j);
                        return auditionSample(raw, wet, afterBlend, yinLiangPiPeiEnabled ? a->yinLiangPiPeiGain : 1., true);
                    };
                    raw = float(swapBlend < 1. ? std::lerp(sample(previous), sample(sounding), swapBlend) : sample(sounding));
                }
            }
            done += n;
        }
        if (swapBlend >= 1.) previous.reset();
        timelineCursor = pos;
    }
    void prepareToPlay(int size, double rate) override { deviceRate=rate;transport.prepareToPlay(size, rate); }
    void releaseResources() override { transport.releaseResources(); }
    void getNextAudioBlock(const juce::AudioSourceChannelInfo &info) override {
        if (timelineMode) timelineBlock(info);
        else transport.getNextAudioBlock(info);
        if(auto a=timelineMode ? nullptr : clip.load()){
            double pos=cursor.load(),blend=mix.load(),entry=entryMix.load(),step=a->rate/deviceRate;
            double target=processed?1.:0.,ramp=1./(.010*deviceRate),yinLiangPiPei=yinLiangPiPeiEnabled?a->yinLiangPiPeiGain:1.;
            size_t n=a->before[0].size();
            for(int i=0;i<info.numSamples;++i){
                if(n && pos>=n && repeat)pos=std::fmod(pos,(double)n);
                if(pos>=n)clipRunning=false;
                blend=auditionBlend(blend,target!=0.,deviceRate);entry=std::min(1.,entry+ramp);
                listenGain+=std::clamp(yinLiangPiPei-listenGain,-ramp*std::max(1.,yinLiangPiPei),ramp*std::max(1.,yinLiangPiPei));
                for(int c=0;c<info.buffer->getNumChannels();++c){
                    auto *out=info.buffer->getWritePointer(c,info.startSample+i);
                    if(!clipRunning || pos>=n){*out=0;continue;}
                    auto sample=[&](const Audio &audio){auto &s=audio[std::min<size_t>(c,audio.size()-1)];size_t j=(size_t)pos;
                        return std::lerp(s[j],s[std::min(j+1,n-1)],pos-j);};
                    *out = (float)std::lerp(
                        (double)*out, auditionSample(sample(a->before), sample(a->after), blend, listenGain, a->matchBefore), entry);
                }
                if (clipRunning)
                    pos += step;
            }
            cursor = pos;
            mix = blend;
            entryMix = entry;
        }
        auto peak = info.buffer->getMagnitude(info.startSample, info.numSamples);
        float energy = 0;
        for (int ch = 0; ch < info.buffer->getNumChannels(); ++ch) {
            auto rms = info.buffer->getRMSLevel(ch, info.startSample, info.numSamples);
            energy += rms * rms;
        }
        auto rms = std::sqrt(energy / std::max(1, info.buffer->getNumChannels()));
        const auto g = gain.load();
        info.buffer->applyGain(info.startSample, info.numSamples, g);
        accumulatePeak(inPeak, peak);
        inRms = rms;
        accumulatePeak(outPeak, peak * g);
        outRms = rms * g;
    }
    static void accumulatePeak(std::atomic<float> &meter, float peak) {
        auto previous = meter.load(std::memory_order_relaxed);
        while (previous < peak && !meter.compare_exchange_weak(previous, peak, std::memory_order_relaxed)) {
        }
    }
    juce::AudioFormatManager formats;
    juce::TimeSliceThread readAhead{"Original audio read-ahead"};
    juce::AudioTransportSource transport;
    std::unique_ptr<juce::AudioFormatReaderSource> source;
    DeviceFactory makeDevices;
    std::unique_ptr<juce::AudioDeviceManager> devices;
    juce::AudioSourcePlayer output;
    double anchor = 0;
    std::atomic<float> gain{1};
};
} // namespace qianzou
