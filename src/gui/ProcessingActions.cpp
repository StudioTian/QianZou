#include "Workbench.h"

namespace qianzou::ui {
namespace {
bool ready(auto &f) { return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }
bool mergeChanges(const var &base, const var &edited, var &current) {
    if (juce::JSON::toString(base, true) == juce::JSON::toString(edited, true))
        return true;
    // JUCE arrays satisfy isObject() but have no named properties. Merge them as complete values.
    if (!edited.getDynamicObject() || (!base.getDynamicObject() && !base.isVoid())) {
        if (juce::JSON::toString(current, true) != juce::JSON::toString(base, true) &&
            juce::JSON::toString(current, true) != juce::JSON::toString(edited, true))
            return false;
        current = edited.clone();
        return true;
    }
    if (!current.getDynamicObject()) {
        if (!current.isVoid() || base.getDynamicObject()) return false;
        current = object();
    }
    for (auto &p : edited.getDynamicObject()->getProperties()) {
        auto c = current[p.name];
        if (!mergeChanges(base[p.name], p.value, c))
            return false;
        put(current, p.name, c);
    }
    if (auto *b = base.getDynamicObject())
        for (auto &p : b->getProperties())
            if (!edited.hasProperty(p.name)) {
                if (juce::JSON::toString(current[p.name], true) != juce::JSON::toString(p.value, true))
                    return false;
                current.getDynamicObject()->removeProperty(p.name);
            }
    return true;
}
class ProgressPanel final : public juce::Component, private juce::Timer {
  public:
    ProgressPanel(std::function<std::pair<double, String>()> fn, std::function<void()> stop,
                  std::function<void()> open)
        : read(std::move(fn)), bar(fraction) {
        addAndMakeVisible(bar);
        addAndMakeVisible(label);
        addAndMakeVisible(button);
        button.onClick = [this, stop, open] {
            if (fraction >= 1)
                open();
            else
                stop();
        };
        setSize(480, 128);
        startTimerHz(12);
    }
    void resized() override {
        auto a = getLocalBounds().reduced(14);
        label.setBounds(a.removeFromTop(25));
        bar.setBounds(a.removeFromTop(22));
        button.setBounds(a.removeFromBottom(31).removeFromRight(145));
    }

  private:
    std::function<std::pair<double, String>()> read;
    double fraction = 0;
    juce::ProgressBar bar;
    juce::Label label;
    juce::TextButton button{"Cancel"};
    void timerCallback() override {
        auto [p, text] = read();
        fraction = std::clamp(p, 0., 1.);
        label.setText(text, juce::dontSendNotification);
        if (p >= 1 || p < 0) {
            button.setButtonText(p >= 1 ? "Open output folder" : "Cancelled");
            button.setEnabled(p >= 1);
            stopTimer();
        }
    }
};
} // namespace
void Workbench::requestPlan() {
    ++revision;
    ++auditionRevision;
    pendingAudition = {};
    replanPending = true;
    message = "Applying changes…"_js;
    pollProcessing();
    repaint(statusBox);
}
bool Workbench::commitDraft(const var &base, const var &edit) {
    if (!hasSession() || !analysed)
        return false;
    auto next = opened.state.clone();
    if (!mergeChanges(base, edit, next)) {
        message = "This setting changed in another editor. Reopen to use the latest value.";
        return false;
    }
    if (!saveState(stateFile(settings, opened.session), next) ||
        !saveWorkflow(settings, base["sessionOptions"], edit["sessionOptions"]))
        return false;
    opened.state = next;
    requestPlan();
    return true;
}
void Workbench::editOperation(String name, String key, var changes) {
    if (!analysed || busy())
        return;
    auto *t = track(name);
    if (!t)
        return;
    auto next = opened.state.clone();
    if((t->fxCopy && key!="kuanDu" && key!="xiaoGuoQiChuanJie")||(t->parent.isNotEmpty()&&key=="duiQi"))return;
    if(key=="tiaoPingQi"){editTiaoPingQi(next,opened.result,*t,changes);commitDraft(opened.state,next);return;}
    for (auto &other : opened.result.tracks) {
        bool sharedHP =
            key == "hpf" && other.sourceGroup == t->sourceGroup && types()[t->classification.type].name != "Kick";
        if (other.name != name && !sharedHP)
            continue;
        auto entry = next.getProperty(other.name, {}).clone();
        if (!entry.isObject())
            entry = object();
        if (changes.isObject())
            put(entry, key, changes.clone());
        else
            entry.getDynamicObject()->removeProperty(key);
        put(next, other.name, entry);
    }
    commitDraft(opened.state, next);
}
EditorContext Workbench::editorContext() {
    auto self = SafePointer<Workbench>(this);
    auto id = opened.session.source;
    return {style,
            opened.session,
            opened.result,
            settings,
            opened.state.clone(),
            selectedName,
            [self, id](const var &base, const var &edit) {
                return self && self->opened.session.source == id && self->commitDraft(base, edit);
            },
            [self, id](const RenderOptions &o) {
                if (self && self->opened.session.source == id)
                    self->startRender(o);
            },
            [self, id](const Track &t, const Review &r, bool processed, bool matched, bool loop) {
                if (self && self->opened.session.source == id)
                    self->prepareListen(t, r, processed, matched, loop, true);
            },
            [self, id](const var &draft) {
                if (!self || self->opened.session.source != id || !self->analysed)
                    return;
                self->opened.result = review(self->opened.session, self->opened.data, self->settings.aliases,
                                             draft.isObject() ? draft : self->opened.state);
                self->rebuild(self->selectedName);
            },
            [self](const Settings &s) {
                if (!self)
                    return false;
                auto prefs = self->settings;
                prefs.panLaw = s.panLaw;
                prefs.vuZero = s.vuZero;
                prefs.vuMs = s.vuMs;
                prefs.mixBits = s.mixBits;
                prefs.mixRate = s.mixRate;
                prefs.mp3Kbps = s.mp3Kbps;
                prefs.lame = s.lame;
                if (!prefs.save())
                    return false;
                self->settings = prefs;
                return true;
            }};
}
void Workbench::showEditor(Page page) {
    if ((!analysed && page!=Page::plugins) || busy())
        return;
    if (editor && editor->panel->dirty()) {
        editor->toFront(true);
        editor->closeButtonPressed();
        return;
    }
    editor.reset();
    auto ctx=editorContext();ctx.rendered=lastOutput;auto content=makeEditor(std::move(ctx),page);
    content->setLookAndFeel(&style);
    editor =
        std::make_unique<EditorWindow>(std::move(content), settings, page, [self = SafePointer<Workbench>(this)] {
            if (self)
                self->editor.reset();
        });
}
void Workbench::prepareListen(const Track &t, const Review &r, bool processed, bool matched, bool loop,
                              bool start) {
    if (t.name != selectedName) {
        table.rebuild(false, t.name);
        selectTrack(t.name);
    }
    wantAfter = processed;
    wantYinLiangPiPei = matched;
    loopPreview = loop;
    listenOnReady = start;
    pendingAudition = {};
    String signature = t.name + "|" + String(revision);
    for (auto &mic : r.tracks)
        if (mic.sourceGroup == t.sourceGroup)
            signature += juce::JSON::toString(mic.plan, true);
    if (player.prepared() && signature == previewKey) {
        ++auditionRevision;
        player.compare(processed, matched);
        player.setLoop(loop);
        if (start && !player.playing())
            player.toggle();
        return;
    }
    if (audition.valid()) {
        if (queuedPreviewKey == signature) {
            activeAudition = auditionRevision;
            return;
        }
        ++auditionRevision;
        pendingAudition = [this, t, r] { prepareListen(t, r, wantAfter, wantYinLiangPiPei, loopPreview, listenOnReady); };
        return;
    }
    auditionTrack = t.name;
    queuedPreviewKey = signature;
    activeAudition = ++auditionRevision;
    message = "Preparing AFTER…"_js;
    int rate = opened.state["sessionOptions"]["render"]["rate"].toString().getIntValue();
    audition = std::async(std::launch::async, [s = opened.session, r, t, prefs = settings, rate] {
        return preview(s, r, t, prefs, 12, rate);
    });
    refresh();
}
void Workbench::startRender(const RenderOptions &opts) {
    if (exporting.valid())
        return;
    cancelRender = false;
    renderProgress = 0;
    message = displayMessage("Rendering… {0}%"_js, {"0"});
    exporting =
        std::async(std::launch::async,
                   [this, s = opened.session, r = opened.result, d = opened.data, state = opened.state.clone(),
                    needsPlan = replanPending || planning.valid(), prefs = settings, opts]() mutable {
                       if (needsPlan) {
                           r = review(s, d, prefs.aliases, state);
                           analyseMusic(s, r, prefs, state,
                                        [this] { return cancelRender.load() || stopping.load(); });
                       }
                       return renderSession(
                           s, r, prefs, opts, [this](double p) { renderProgress = p; },
                           [this] { return cancelRender.load() || stopping.load(); });
                   });
    auto self = SafePointer<Workbench>(this);
    juce::DialogWindow::LaunchOptions dlg;
    dlg.content.setOwned(new ProgressPanel(
        [self] {
            return self ? std::pair{self->renderProgress.load(), self->message} : std::pair{-1., String("Closed")};
        },
        [self] {
            if (self)
                self->cancelRender = true;
        },
        [self] {
            if (self && self->lastOutput.isDirectory())
                self->lastOutput.startAsProcess();
        }));
    dlg.content->setLookAndFeel(&style);
    dlg.dialogTitle = "Render progress";
    dlg.dialogBackgroundColour = style.panel;
    dlg.useNativeTitleBar = true;
    dlg.componentToCentreAround = this;
    dlg.resizable = false;
    progressDialog = dlg.launchAsync();
    refresh();
}
void Workbench::pollProcessing() {
    if (ready(planning)) {
        try {
            auto [result, measures] = planning.get();
            if (planningRevision == revision && analysed) {
                opened.session.musicalAnalysis=std::move(measures);
                opened.result = std::move(result);
                message = "Changes applied";
                rebuild(selectedName);
                if (wantAfter)
                    if (auto *t = track(selectedName))
                        prepareListen(*t, opened.result, true, wantYinLiangPiPei, false, false);
            }
        } catch (const std::exception &e) {
            message = e.what();
        }
    }
    if (replanPending && !planning.valid() && analysed) {
        replanPending = false;
        planningRevision = revision;
        planning = std::async(std::launch::async, [this, s = opened.session, d = opened.data, prefs = settings,
                                                   state = opened.state.clone()]() mutable {
            resolveChains(state,prefs);
            auto r = review(s, d, prefs.aliases, state);
            analyseMusic(s, r, prefs, state, [this] { return stopping.load(); });
            return std::pair{std::move(r), std::move(s.musicalAnalysis)};
        });
    }
    if (ready(audition)) {
        try {
            auto a = audition.get();
            if (activeAudition == auditionRevision && auditionTrack == selectedName && !a.after.empty()) {
                xiaoGuoQiChuanJieNotice=a.notice.isEmpty()?String{}:auditionTrack+"   "+a.notice;
                player.install(std::make_shared<Audition>(std::move(a)), wantAfter, wantYinLiangPiPei, loopPreview);
                previewKey = queuedPreviewKey;
                if (listenOnReady && !player.playing()) {
                    auto result = player.toggle();
                    message = result.failed() ? result.getErrorMessage() : String("Audition ready");
                } else
                    message = "Audition ready";
                if(xiaoGuoQiChuanJieNotice.isNotEmpty())message=xiaoGuoQiChuanJieNotice;
            }
        } catch (const std::exception &e) {
            if (activeAudition == auditionRevision) {
                message = e.what();
                wantAfter = false;
            }
        }
        if (auto next = std::exchange(pendingAudition, {}))
            next();
        refresh();
    }
    if (ready(exporting)) {
        try {
            auto r = exporting.get();
            lastOutput = r.folder;
            xiaoGuoQiChuanJieNotice=r.xiaoGuoQiChuanJieNotices.joinIntoString("   /   ");
            message = displayMessage("Render complete · {0} written, {1} unchanged"_js,
                                     {String(r.written), String(r.skipped)});
            renderProgress = 1;
        } catch (const std::exception &e) {
            message = e.what();
            renderProgress = -1;
        }
        refresh();
    } else if (exporting.valid())
        message = displayMessage("Rendering… {0}%"_js, {String(juce::roundToInt(100 * renderProgress.load()))});
    if (planning.valid() || audition.valid() || exporting.valid())
        repaint(statusBox);
}
} // namespace qianzou::ui
