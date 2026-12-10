#pragma once
#include "Editors.h"
#include "core/Ai.h"

namespace qianzou::ui {
struct AiServices {
    std::function<String(ai::Provider)> key = ai::readKey;
    std::function<bool(ai::Provider, const String &)> saveKey = ai::storeKey;
    ai::Transport transport = ai::https;
    std::function<bool()> available = [] { return true; };
    std::function<bool(const var &, const var &)> commit;
};
class AiPanel final : public juce::Component, private juce::Timer {
  public:
    AiPanel(EditorContext, ai::Task, bool settings, AiServices);
    void resized() override;
    void paint(Graphics &) override;
    void preview();
    void confirm();
    void collect();
    bool pending() const { return job.valid(); }

  private:
    EditorContext ctx;
    ai::Task task;
    bool settingsPage;
    AiServices services;
    ai::Config config;
    var context;
    std::optional<ai::Request> request;
    std::future<ai::Answer> job;
    std::vector<ai::Edit> edits;
    juce::OwnedArray<juce::ToggleButton> checks;
    juce::Component checklist;
    juce::Viewport scroll;
    juce::Label title, subtitle, providerLabel, keyLabel, modelLabel, status;
    juce::ToggleButton enabled;
    juce::ComboBox provider;
    juce::TextEditor secret, model, prompt, output;
    juce::TextButton save, show, send, apply, copy;
    void syncProvider();
    void clearResult();
    void showReply(const ai::Answer &);
    void timerCallback() override { collect(); }
};
} // namespace qianzou::ui
