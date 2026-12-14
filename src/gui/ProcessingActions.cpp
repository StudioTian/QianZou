#include "Workbench.h"
#include <exception>
#include <memory>
#include <utility>
#include <algorithm>
#include <chrono>
#include <functional>
#include <future>
#include <map>
#include <mutex>

namespace qianzou::ui {
namespace {
bool ready(auto &f) { return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }
bool mergeChanges(const var &base, const var &edited, var &current) {
    if (sameDecision(base, edited)) return true;
    if (!edited.getDynamicObject() || (!base.getDynamicObject() && !base.isVoid())) {
        if (!sameDecision(current, base) && !sameDecision(current, edited)) return false;
        current = edited.clone();
        return true;
    }
    if (!current.getDynamicObject() && (!current.isVoid() || base.getDynamicObject())) return false;
    auto merged = copyObject(current);
    std::map<String, const var *> original;
    if (auto *obj = base.getDynamicObject())
        for (auto &p : obj->getProperties())
            original.emplace(p.name.toString(), &p.value);
    for (auto &p : edited.getDynamicObject()->getProperties()) {
        auto old = original.extract(p.name.toString());
        const var before = old.empty() ? var{} : *old.mapped();
        if (sameDecision(before, p.value)) continue;
        auto c = current[p.name];
        if (!mergeChanges(before, p.value, c)) return false;
        put(merged, p.name, c);
    }
    for (auto &[key, before] : original) {
        juce::Identifier name(key);
        if (!sameDecision(current[name], *before)) return false;
        merged.getDynamicObject()->removeProperty(name);
    }
    current = std::move(merged);
    return true;
}
class ProgressPanel final : public juce::Component, private juce::Timer {
  public:
    ProgressPanel(std::function<std::pair<double, String>()> fn, std::function<void()> stop,
                  std::function<void()> open, std::function<void()> rough)
        : read(std::move(fn)), bar(fraction) {
        addAndMakeVisible(bar);
        addAndMakeVisible(label);
        addAndMakeVisible(button);
        addChildComponent(roughMix);
        roughMix.onClick = std::move(rough);
        button.onClick = [this, stop, open] {
            if (fraction >= 1)
                open();
            else
                stop();
        };
        setSize(480, 128);
        startTimerHz(12);
        timerCallback();
    }
    void resized() override {
        auto a = getLocalBounds().reduced(14);
        label.setBounds(a.removeFromTop(25));
        bar.setBounds(a.removeFromTop(22));
        auto actions = a.removeFromBottom(31);
        if (roughMix.isVisible()) roughMix.setBounds(actions.removeFromRight(145).reduced(2, 0));
        button.setBounds(actions.removeFromRight(175).reduced(2, 0));
    }

  private:
    std::function<std::pair<double, String>()> read;
    double fraction = 0;
    juce::ProgressBar bar;
    juce::Label label;
    juce::TextButton button{"Cancel"};
    juce::TextButton roughMix{"Rough mix"};
    void timerCallback() override {
        auto [p, text] = read();
        fraction = std::clamp(p, 0., 1.);
        label.setText(text, juce::dontSendNotification);
        if (p >= 1 || p < 0) {
            button.setButtonText(p >= 1 ? "Open output folder" : "Cancelled");
            button.setEnabled(p >= 1);
            roughMix.setVisible(p >= 1);
            resized();
            stopTimer();
        }
    }
};
} // namespace
std::unique_ptr<juce::Component> makeRenderProgress(std::function<std::pair<double, String>()> read,
    std::function<void()> cancel, std::function<void()> folder, std::function<void()> rough) {
    return std::make_unique<ProgressPanel>(std::move(read), std::move(cancel), std::move(folder), std::move(rough));
}
Workbench::StateWriter::StateWriter()
    : worker([this] {
          std::unique_lock lock(mutex);
          for (;;) {
              wake.wait(lock, [&] { return stopping || !pending.empty(); });
              if (pending.empty()) return;
              auto item = pending.extract(pending.begin());
              writing = true;
              lock.unlock();
              if (!saveState(File(item.key()), item.mapped())) error = true;
              lock.lock();
              writing = false;
              wake.notify_all();
          }
      }) {}
Workbench::StateWriter::~StateWriter() {
    {
        std::lock_guard lock(mutex);
        stopping = true;
    }
    wake.notify_all();
    worker.join();
}
void Workbench::StateWriter::submit(const File &file, var state) {
    {
        std::lock_guard lock(mutex);
        pending[file.getFullPathName()] = std::move(state);
    }
    wake.notify_all();
}
void Workbench::StateWriter::flush() {
    std::unique_lock lock(mutex);
    wake.wait(lock, [&] { return pending.empty() && !writing; });
}
void Workbench::requestPlan() {
    ++revision;
    ++auditionRevision;
    pendingAudition = {};
    replanPending = true;
    message = "Applying changes…"_js;
    currentPlan = revision;
    planDue = juce::Time::getMillisecondCounterHiRes() + 120;
    repaint(statusBox);
}
bool Workbench::commitDraft(const var &base, const var &edit) {
    if (!hasSession() || !analysed)
        return false;
    auto next = opened.state;
    if (!mergeChanges(base, edit, next)) {
        message = "This setting changed in another editor. Reopen to use the latest value.";
        return false;
    }
    if (!sameDecision(base["sessionOptions"], edit["sessionOptions"]) &&
        !saveWorkflow(settings, base["sessionOptions"], edit["sessionOptions"]))
        return false;
    auto before = opened.state;
    opened.state = std::move(next);
    return finishEdit(true, before);
}
void Workbench::editOperation(String name, String key, var changes) {
    if (!analysed || busy())
        return;
    auto *t = track(name);
    if (!t)
        return;
    auto next = copyObject(opened.state);
    if((t->fxCopy && key!="kuanDu" && key!="xiaoGuoQiChuanJie")||(t->parent.isNotEmpty()&&key=="duiQi"))return;
    if(key=="tiaoPingQi") editTiaoPingQi(next,opened.result,*t,changes);
    else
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
    auto before = opened.state;
    opened.state = std::move(next);
    finishEdit(true, before);
}
EditorContext Workbench::editorContext() {
    auto self = SafePointer<Workbench>(this);
    auto id = opened.session.source;
    return {style,
            opened.session,
            opened.result,
            settings,
            opened.state,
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
            [self, id, opening = opened.result, revision = revision](const Review *prepared) {
                if (!self || self->opened.session.source != id || !self->analysed)
                    return;
                if (!prepared && self->revision != revision) {
                    self->requestPlan();
                    return;
                }
                self->opened.result = prepared ? *prepared : opening;
                self->table.rebuild(self->hideInactive, self->selectedName);
                if (self->warningsWindow) self->warningsWindow->content->update(self->opened.result);
                self->repaint();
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
    if (page == Page::hunYinQi && !(bool)opened.state["hunYinQi"]["opened"]) {
        auto mix = copyObject(opened.state["hunYinQi"]);
        put(mix, "opened", true);
        if (!mix.hasProperty("started")) {
            StringArray firstDesk;
            for (auto &t : opened.result.tracks)
                if (t.hunYinQi && !t.removed) firstDesk.addIfNotAlreadyThere(t.joinedTo.isEmpty() ? t.name : t.joinedTo);
            put(mix, "firstDesk", var(firstDesk));
        }
        opened.state = copyObject(opened.state);
        put(opened.state, "hunYinQi", mix);
        opened.result.mix = mix;
        saves.submit(stateFile(settings, opened.session), opened.state);
    }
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
    auditionDue = 0;
    wantYinLiangPiPei = matched;
    loopPreview = loop;
    inspector.setLoop(loop);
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
        if (queuedPreviewKey == signature && activeAudition == auditionRevision) {
            return;
        }
        ++auditionRevision;
        pendingAudition = [this, t, r] { prepareListen(t, r, wantAfter, wantYinLiangPiPei, loopPreview, listenOnReady); };
        return;
    }
    auditionTrack = t.name;
    previewSectionReady = false;
    queuedPreviewKey = signature;
    activeAudition = ++auditionRevision;
    if (wantAfter || start) message = "Preparing AFTER…"_js;
    int rate = opened.state["sessionOptions"]["render"]["rate"].toString().getIntValue();
    audition = std::async(std::launch::async, [this, self = SafePointer<Workbench>(this), s = opened.session,
                                               r, t, prefs = settings, rate, generation = activeAudition] {
        auto cancel = [this, generation] { return stopping || generation != auditionRevision; };
        AuditionStream stream{[this] { return player.listeningPosition(); }, [self, generation](Audition section) {
            auto clip = std::make_shared<Audition>(std::move(section));
            juce::MessageManager::callAsync([self, generation, clip = std::move(clip)] {
                if (self && self->auditionRevision == generation && self->audition.valid()) {
                    self->previewKey.clear();
                    self->previewSectionReady = true;
                    self->player.install(clip, self->wantAfter, self->wantYinLiangPiPei, self->loopPreview);
                    self->refresh();
                }
            });
        }};
        return preview(s, r, t, prefs, 3., rate, 0., true, cancel, &stream);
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
                           if (musicInputsChanged(s,r)) analyseMusic(s, r, prefs, state,
                                        [this] { return cancelRender.load() || stopping.load(); });
                       }
                       r.mix = state["hunYinQi"];
                       return renderSession(
                           s, r, prefs, opts, [this](double p) { renderProgress = p; },
                           [this] { return cancelRender.load() || stopping.load(); });
                   });
    auto self = SafePointer<Workbench>(this);
    juce::DialogWindow::LaunchOptions dlg;
    dlg.content.setOwned(makeRenderProgress(
        [self] {
            if (!self) return std::pair{-1., String("Closed")};
            auto p = self->renderProgress.load();
            return std::pair{self->exporting.valid() ? std::min(.999, p) : p, self->message};
        },
        [self] {
            if (self)
                self->cancelRender = true;
        },
        [self] {
            if (self && self->lastOutput.isDirectory())
                self->lastOutput.startAsProcess();
        },
        [self] {
            if (self && self->lastOutput.isDirectory()) {
                if (self->progressDialog) self->progressDialog->exitModalState(0);
                self->player.stop();
                self->showEditor(Page::cuHun);
            }
        }).release());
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
    if (auditionDue > 0 && !replanPending && !planning.valid() && !busy() &&
        juce::Time::getMillisecondCounterHiRes() >= auditionDue) {
        auditionDue = 0;
        if (auto *t = track(selectedName)) prepareListen(*t, opened.result, wantAfter, wantYinLiangPiPei, loopPreview, false);
    }
    if (saves.error.exchange(false)) message = "Could not save session decisions";
    if (ready(planning)) {
        try {
            auto [result, measures] = planning.get();
            if (planningRevision == revision && analysed) {
                opened.session.musicalAnalysis=std::move(measures);
                opened.result = std::move(result);
                message = "Changes applied";
                rebuild(selectedName);
                if (auto *t = track(selectedName))
                    prepareListen(*t, opened.result, wantAfter, wantYinLiangPiPei, loopPreview, false);
            }
        } catch (const std::exception &e) {
            message = e.what();
        }
    }
    if (replanPending && !planning.valid() && analysed && juce::Time::getMillisecondCounterHiRes() >= planDue) {
        replanPending = false;
        planningRevision = revision;
        planning = std::async(std::launch::async, [this, s = opened.session, d = opened.data, prefs = settings,
                                                   snapshot = opened.state, version = revision]() mutable {
            auto state = snapshot.clone();
            resolveChains(state,prefs);
            auto r = review(s, d, prefs.aliases, state);
            if (version == currentPlan && musicInputsChanged(s,r)) analyseMusic(s, r, prefs, state, [this, version] { return stopping || currentPlan != version; });
            return std::pair{std::move(r), std::move(s.musicalAnalysis)};
        });
    }
    if (ready(stripCounts)) {
        auto counts = stripCounts.get();
        if (stripRevision == revision && analysed) {
            for (auto &t : opened.result.tracks)
                if (auto it = counts.find(t.name); it != counts.end()) t.stripClips = it->second;
            inspector.select(track(selectedName));
            table.refreshReadings();
        }
    }
    if (analysed && !busy() && !replanPending && !planning.valid() && !stripCounts.valid() && stripRevision != revision) {
        stripRevision = revision;
        stripCounts = std::async(std::launch::async, [this, s = opened.session, r = opened.result, prefs = settings,
                                  rate = opened.state["sessionOptions"]["render"]["rate"].toString().getIntValue(), version = revision] {
            return stripClipCounts(s, r, prefs, rate, [this, version] { return stopping || currentPlan != version; });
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
                } else if (wantAfter)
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
