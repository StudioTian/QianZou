#include "AiPanel.h"

namespace qianzou::ui {
namespace {
String titleFor(ai::Task task) {
    switch (task) {
    case ai::Task::command:
        return TRANS("AI command");
    case ai::Task::pair:
        return TRANS("Ask AI about this pair");
    case ai::Task::summary:
        return TRANS("Session summary");
    case ai::Task::email:
        return TRANS("Request missing files email");
    default:
        return TRANS("Ask AI about this track");
    }
}
} // namespace
AiPanel::AiPanel(EditorContext c, ai::Task mode, bool settings, AiServices hooks)
    : ctx(std::move(c)), task(mode), settingsPage(settings), services(std::move(hooks)),
      config(ai::preferences(ctx.settings)) {
    for (juce::Component *component : std::initializer_list<juce::Component *>{
             &title, &subtitle, &providerLabel, &keyLabel, &modelLabel, &status, &enabled, &provider, &secret,
             &model, &prompt, &output, &save, &show, &send, &apply, &copy, &scroll})
        addAndMakeVisible(component);
    setLookAndFeel(&ctx.style);
    scroll.setViewedComponent(&checklist, false);
    title.setText(settings ? TRANS("AI settings") : titleFor(task), juce::dontSendNotification);
    title.setFont(font(26, true));
    subtitle.setFont(font(14));
    status.setFont(font(14));
    providerLabel.setText(TRANS("Provider"), juce::dontSendNotification);
    keyLabel.setText(ai::sessionOnlyKeys() ? TRANS("API key (session only)") : TRANS("API key"), juce::dontSendNotification);
    modelLabel.setText(TRANS("Model"), juce::dontSendNotification);
    enabled.setButtonText(TRANS("Enable AI"));
    enabled.setToggleState(config.enabled, juce::dontSendNotification);
    save.setButtonText(TRANS("Save"));
    show.setButtonText(TRANS("Show what will be sent"));
    send.setButtonText(TRANS("Consent and send"));
    apply.setButtonText(TRANS("Apply checked changes"));
    copy.setButtonText(TRANS("Copy text"));
    for (auto p : {ai::Provider::anthropic, ai::Provider::openai, ai::Provider::gemini})
        provider.addItem(ai::providerName(p), 1 + (int)p);
    provider.setSelectedId(1 + (int)config.provider, juce::dontSendNotification);
    secret.setPasswordCharacter(0x2022);
    secret.setPopupMenuEnabled(false);
    model.setTextToShowWhenEmpty(TRANS("Enter a model name"), ctx.style.muted);
    syncProvider();
    provider.onChange = [this] {
        auto chosen = static_cast<ai::Provider>(provider.getSelectedId() - 1);
        auto saved = ai::preferences(ctx.settings);
        config.provider = chosen;
        config.model = saved.provider == chosen            ? saved.model
                       : chosen == ai::Provider::anthropic ? "claude-opus-5-5"
                                                           : "";
        syncProvider();
        clearResult();
    };
    enabled.onClick = [this] { clearResult(); };
    model.onTextChange = [this] { clearResult(); };
    save.onClick = [this] {
        config.enabled = enabled.getToggleState();
        config.model = model.getText().trim();
        if (config.enabled && config.model.isEmpty()) {
            status.setText(TRANS("Enter a model name"), juce::dontSendNotification);
            return;
        }
        if (secret.getText().isNotEmpty() && !services.saveKey(config.provider, secret.getText())) {
            status.setText(TRANS("Could not store the API key"), juce::dontSendNotification);
            return;
        }
        if (!ai::savePreferences(ctx.settings, config)) {
            status.setText(TRANS("Could not save AI settings"), juce::dontSendNotification);
            return;
        }
        syncProvider();
        clearResult();
        status.setText(TRANS("AI settings saved"), juce::dontSendNotification);
    };
    prompt.setName("AI request");
    prompt.setTextToShowWhenEmpty(TRANS("Type a request"), ctx.style.muted);
    prompt.onTextChange = [this] { clearResult(); };
    prompt.onReturnKey = [this] { preview(); };
    if (task == ai::Task::track || task == ai::Task::pair)
        subtitle.setText(ctx.selected, juce::dontSendNotification);
    else
        subtitle.setText(TRANS("Only session facts and Notes are shared. Audio stays on this computer."),
                         juce::dontSendNotification);
    output.setMultiLine(true);
    output.setScrollbarsShown(true);
    output.setReadOnly(true);
    output.setFont(font(15));
    show.onClick = [this] { preview(); };
    send.onClick = [this] { confirm(); };
    copy.onClick = [this] { juce::SystemClipboard::copyTextToClipboard(output.getText()); };
    apply.onClick = [this] {
        if (!services.available() || !ai::preferences(ctx.settings).enabled || !services.commit)
            return;
        for (int i = 0; i < checks.size(); ++i)
            edits[i].checked = checks[i]->getToggleState();
        if (!std::any_of(edits.begin(), edits.end(), [](auto &e) { return e.valid && e.checked; }))
            return;
        auto changed = ai::applyChecked(ctx.state, ctx.review, edits);
        if (services.commit(ctx.state, changed)) {
            ctx.state = changed;
            clearResult();
            status.setText(TRANS("Changes applied"), juce::dontSendNotification);
        } else
            status.setText(TRANS("Session changed. Review the command again."), juce::dontSendNotification);
    };
    clearResult();
}
void AiPanel::syncProvider() {
    secret.clear();
    secret.setTextToShowWhenEmpty(
        settingsPage && services.key(config.provider).isNotEmpty() ? "••••••••"_js : String{}, ctx.style.muted);
    model.setText(config.model, false);
}
void AiPanel::clearResult() {
    request.reset();
    edits.clear();
    checks.clear();
    scroll.setVisible(false);
    output.onTextChange = nullptr;
    output.setReadOnly(true);
    output.setText({}, false);
    send.setVisible(false);
    copy.setVisible(false);
    apply.setVisible(false);
    status.setText({}, juce::dontSendNotification);
    resized();
}
void AiPanel::preview() {
    if (pending() || !services.available())
        return;
    clearResult();
    auto c = ai::preferences(ctx.settings);
    if (settingsPage) {
        c.enabled = enabled.getToggleState();
        c.provider = config.provider;
        c.model = model.getText().trim();
    }
    StringArray names;
    if (task == ai::Task::track || task == ai::Task::pair)
        names.add(ctx.selected);
    if (task == ai::Task::pair) {
        for (auto &t : ctx.review.tracks)
            if (t.name == ctx.selected) {
                auto b = ai::pairCandidate(t, ctx.review);
                if (b.isNotEmpty())
                    names.add(b);
                break;
            }
        if (names.size() != 2)
            return;
        subtitle.setText(names.joinIntoString("    /    "), juce::dontSendNotification);
    }
    context = ai::facts(ctx.review, ctx.session, ctx.state, names, task);
    String error;
    request = ai::build(c, task, context, prompt.getText(), error);
    if (!request) {
        status.setText(displayText(error), juce::dontSendNotification);
        return;
    }
    for (auto key : {secret.getText(), services.key(c.provider)})
        if (key.isNotEmpty() && request->body.contains(key)) {
            request.reset();
            status.setText(TRANS("Remove the API key from the request text"), juce::dontSendNotification);
            return;
        }
    output.setText(request->body, false);
    output.setCaretPosition(0);
    status.setText(TRANS("Exact request payload"), juce::dontSendNotification);
    send.setVisible(!settingsPage);
    resized();
}
void AiPanel::confirm() {
    if (settingsPage || pending() || !request || !services.available())
        return;
    auto c = ai::preferences(ctx.settings);
    if (!c.enabled || c.provider != request->provider || c.model != config.model) {
        clearResult();
        return;
    }
    auto key = services.key(c.provider);
    job = std::async(std::launch::async, [c, r = *request, key, transport = services.transport] {
        return ai::send(c, r, key, true, transport);
    });
    request.reset();
    prompt.setEnabled(false);
    show.setEnabled(false);
    send.setVisible(false);
    status.setText(TRANS("Waiting for provider"), juce::dontSendNotification);
    startTimerHz(12);
}
void AiPanel::collect() {
    if (!job.valid() || job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    stopTimer();
    auto answer = job.get();
    prompt.setEnabled(true);
    show.setEnabled(true);
    clearResult();
    if (services.available())
        showReply(answer);
}
void AiPanel::showReply(const ai::Answer &answer) {
    if (answer.error.isNotEmpty()) {
        status.setText(displayText(answer.error), juce::dontSendNotification);
        return;
    }
    if (task == ai::Task::command) {
        edits = ai::validate(answer.data, ctx.review);
        for (auto &e : edits) {
            auto *button = checks.add(new juce::ToggleButton);
            String text = e.track + " · "_js + (e.label.isEmpty() ? e.parameter : displayText(e.label));
            if (e.valid) {
                auto reading = [&](double v) {
                    return e.parameter == "zaoYinMen.threshold" && v <= -100. ? TRANS("Auto")
                                                                         : displayText(unitLabel(v, e.unit));
                };
                text += " " + reading(e.current) + " → "_js + reading(e.value);
                if (e.reason == "Clamped to range") text += " " + TRANS("(clamped)");
            } else if (e.reason.isNotEmpty())
                text += "    ·    "_js + displayText(e.reason);
            button->setButtonText(text);
            button->setEnabled(e.valid);
            button->setToggleState(e.checked, juce::dontSendNotification);
            checklist.addAndMakeVisible(button);
        }
        scroll.setVisible(true);
        apply.setVisible(true);
        status.setText(TRANS("Review proposed changes"), juce::dontSendNotification);
    } else if (task == ai::Task::pair) {
        String result =
            answer.data["same_source"] ? TRANS("Likely the same source") : TRANS("Likely different sources");
        output.setText(result + "   " + String(100. * (double)answer.data["confidence"], 0) + "%\n\n" +
                           answer.data["reason"].toString(),
                       false);
        status.setText(TRANS("Advice only"), juce::dontSendNotification);
    } else {
        bool client = task == ai::Task::email || task == ai::Task::summary;
        output.setReadOnly(!client);
        output.setText(answer.data["text"].toString(), false);
        copy.setVisible(true);
        if (client) {
            auto check = [this] {
                auto nums = ai::ungrounded(output.getText(), context);
                status.setText(nums.isEmpty()
                                   ? TRANS("Draft for review")
                                   : TRANS("Numbers absent from session facts") + "  " + nums.joinIntoString(", "),
                               juce::dontSendNotification);
            };
            output.onTextChange = check;
            check();
        }
    }
    resized();
    repaint();
}
void AiPanel::resized() {
    auto a = getLocalBounds().reduced(26);
    a = a.withSizeKeepingCentre(std::min(1100, a.getWidth()), a.getHeight());
    title.setBounds(a.removeFromTop(46));
    subtitle.setBounds(a.removeFromTop(32));
    a.removeFromTop(12);
    auto row = [&](juce::Label &label, juce::Component &control) {
        auto b = a.removeFromTop(42);
        label.setBounds(b.removeFromLeft(130));
        control.setBounds(b.reduced(0, 4));
    };
    for (juce::Component *comp : std::initializer_list<juce::Component *>{
             &providerLabel, &provider, &modelLabel, &model, &keyLabel, &secret, &save, &enabled})
        comp->setVisible(settingsPage);
    if (settingsPage) {
        enabled.setBounds(a.removeFromTop(32));
        row(providerLabel, provider);
        row(modelLabel, model);
        row(keyLabel, secret);
        save.setBounds(a.removeFromTop(36).removeFromRight(128).reduced(0, 2));
        a.removeFromTop(12);
    }
    bool question = !settingsPage && (task == ai::Task::command || task == ai::Task::track);
    prompt.setVisible(question);
    if (question)
        prompt.setBounds(a.removeFromTop(40).reduced(0, 3));
    auto tools = a.removeFromTop(42);
    show.setBounds(tools.removeFromLeft(230).reduced(0, 4));
    send.setBounds(tools.removeFromRight(190).reduced(0, 4));
    auto footer = a.removeFromBottom(46);
    apply.setBounds(footer.removeFromRight(228).reduced(2, 4));
    copy.setBounds(footer.removeFromRight(130).reduced(2, 4));
    status.setBounds(footer);
    output.setVisible(!scroll.isVisible());
    output.setBounds(a.reduced(0, 6));
    scroll.setBounds(output.getBounds());
    checklist.setSize(std::max(1, a.getWidth() - 18), checks.size() * 45);
    for (int i = 0; i < checks.size(); ++i)
        checks[i]->setBounds(0, i * 45, checklist.getWidth(), 42);
}
void AiPanel::paint(Graphics &g) { g.fillAll(ctx.style.bg); }
} // namespace qianzou::ui
