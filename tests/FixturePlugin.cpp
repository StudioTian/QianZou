#include <juce_audio_processors/juce_audio_processors.h>
#include <cstdlib>

class Fixture final : public juce::AudioProcessor {
  public:
    Fixture()
        : AudioProcessor(BusesProperties()
                             .withInput("Input", juce::AudioChannelSet::stereo(), true)
                             .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {
#if FIXTURE_KIND == 2
        std::_Exit(27);
#endif
        addParameter(gain = new juce::AudioParameterFloat({"gain", 1}, "Gain", 0.f, 2.f, 1.f));
        addParameter(drive = new juce::AudioParameterFloat({"drive", 1}, "Drive", 0.f, 1.f, 0.f));
        addParameter(echo = new juce::AudioParameterBool({"echo", 1}, "Tail echo", false));
        addParameter(crash = new juce::AudioParameterBool({"stop", 1}, "Simulate host failure", false));
    }
    const juce::String getName() const override { return JucePlugin_Name; }
    void prepareToPlay(double, int) override {
        setLatencySamples(32);
        delay.setSize(getTotalNumOutputChannels(), 32);
        delay.clear();
        pos = 0;
    }
    bool isBusesLayoutSupported(const BusesLayout &l) const override {
        return l.getMainInputChannelSet() == l.getMainOutputChannelSet() &&
               !l.getMainInputChannelSet().isDisabled();
    }
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float> &b, juce::MidiBuffer &) override {
        if (crash->get())
            std::_Exit(29);
        for (int i = 0; i < b.getNumSamples(); ++i) {
            for (int c = 0; c < b.getNumChannels(); ++c) {
                auto x = b.getSample(c, i) * gain->get();
                auto y = std::lerp(x, std::tanh(10.f * x), drive->get());
                b.setSample(c, i, FIXTURE_KIND == 1 ? 0.f : delay.getSample(c, pos));
                delay.setSample(c, pos, y + (echo->get() ? .7f * delay.getSample(c, pos) : 0.f));
            }
            pos = (pos + 1) % 32;
        }
    }
    double getTailLengthSeconds() const override { return 0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool hasEditor() const override { return false; }
    juce::AudioProcessorEditor *createEditor() override { return nullptr; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String &) override {}
    void getStateInformation(juce::MemoryBlock &b) override {
        juce::MemoryOutputStream o(b, false);
        o.writeFloat(gain->get());
        o.writeFloat(drive->get());
    }
    void setStateInformation(const void *data, int n) override {
        if (n == 8) {
            juce::MemoryInputStream in(data, 8, false);
            *gain = in.readFloat();
            *drive = in.readFloat();
        }
    }

  private:
    juce::AudioParameterFloat *gain, *drive;
    juce::AudioParameterBool *crash, *echo;
    juce::AudioBuffer<float> delay;
    int pos = 0;
};
juce::AudioProcessor *JUCE_CALLTYPE createPluginFilter() { return new Fixture; }
