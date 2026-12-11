#include "HunYinQiPanel.h"
namespace qianzou::ui {
namespace {
bool ready(auto &f) { return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }
int bitsFor(const Settings &s, const var &state) {
    return s.mixBits
               ? s.mixBits
               : std::clamp(
                     state["sessionOptions"]["render"].getProperty("bits", "32 float").toString().getIntValue(),
                     16, 32);
}
} // namespace
class HunYinQiPanel::Menu final : public juce::Component {
  public:
    explicit Menu(HunYinQiPanel &owner) : p(owner) {
        auto &s = p.ctx.settings;
        auto safe = SafePointer<HunYinQiPanel>(&p);
        auto &d = p.desk;
        row("Export section (" + timeLabel(d.stretch.start) + "–"_js +
                timeLabel(d.stretch.start + d.stretch.length) + ")   ›"_js,
            [this] { show(false); });
        row("Export whole song (" + timeLabel(d.duration) + ")   ›"_js, [this] { show(true); });
        row("Export options…"_js, [safe] {
            if (safe)
                safe->exportOptions();
        });
        row("Open exports folder", [safe] {
            if (safe) {
                auto f = safe->exportsFolder();
                if (f.isDirectory())
                    f.startAsProcess();
                else
                    safe->inform("No exports folder yet");
            }
        });
        row("VU · 300 ms"_js, [safe] {
            if (safe) {
                safe->ctx.settings.vuMs = 300;
                safe->savePrefs();
            }
        })->setToggleState(s.vuMs == 300, juce::dontSendNotification);
        row("Slow · 600 ms"_js, [safe] {
            if (safe) {
                safe->ctx.settings.vuMs = 600;
                safe->savePrefs();
            }
        })->setToggleState(s.vuMs == 600, juce::dontSendNotification);
        for (double db : {-18., -14.})
            row("Master 0 VU   " + unitLabel(db, " dBFS"), [safe, db] {
                if (safe) {
                    safe->ctx.settings.vuZero = db;
                    safe->savePrefs();
                }
            })->setToggleState(s.vuZero == db, juce::dontSendNotification);
        row("Close", [safe] {
            juce::MessageManager::callAsync([safe] {
                if (safe)
                    safe->menu.reset();
            });
        });
        if (p.summing.valid() || p.writing.valid())
            row("Exporting… · Cancel"_js, [safe] {
                if (safe)
                    safe->jobs->cancelExport = true;
            });
        for (String f : {"WAV", "AIFF", "FLAC", "MP3", "OGG", "Opus"}) {
            int rate = s.mixRate ? s.mixRate : mixSampleRate(p.review);
            int bits = bitsFor(s, p.draft);
            bool available = f != "Opus" && (f != "MP3" || s.lame.existsAsFile());
            String label = available
                               ? exportDescription(f, bits, rate, s.mp3Kbps)
                               : f + " · "_js + (f == "MP3" ? TRANS("configure LAME") : TRANS("encoder not available"));
            auto *b = formats.add(new juce::TextButton(label));
            addAndMakeVisible(b);
            b->setEnabled(available && !p.summing.valid() && !p.writing.valid());
            b->setTooltip(label);
            b->onClick = [this, safe, f] {
                bool all = whole;
                if (safe)
                    juce::MessageManager::callAsync([safe, f, all] {
                        if (safe) {
                            safe->menu.reset();
                            safe->chooseExport(all, f);
                        }
                    });
            };
        }
        show(false);
    }
    void resized() override {
        auto a = getLocalBounds().reduced(10);
        a.removeFromTop(28);
        auto left = a.removeFromLeft(a.getWidth() / 2);
        for (auto *b : rows)
            b->setBounds(left.removeFromTop(33).reduced(1));
        for (auto *b : formats)
            b->setBounds(a.removeFromTop(33).reduced(1));
    }
    void paint(Graphics &g) override {
        auto a = getLocalBounds();
        g.setColour(p.ctx.style.raised);
        g.fillRoundedRectangle(a.toFloat(), 6);
        g.setColour(p.ctx.style.line);
        g.drawRoundedRectangle(a.toFloat().reduced(1), 6, 1);
        caption(g, "MASTER  /  EXPORT", a.reduced(13, 3).withHeight(29), p.ctx.style.ink, 14, true);
    }

  private:
    HunYinQiPanel &p;
    bool whole = false;
    juce::OwnedArray<juce::TextButton> rows, formats;
    juce::TextButton *row(String text, std::function<void()> fn) {
        auto *b = rows.add(new juce::TextButton(text));
        addAndMakeVisible(b);
        b->onClick = std::move(fn);
        return b;
    }
    void show(bool all) {
        whole = all;
        rows[0]->setToggleState(!all, juce::dontSendNotification);
        rows[1]->setToggleState(all, juce::dontSendNotification);
    }
};
void HunYinQiPanel::openExportMenu() {
    menu = std::make_unique<Menu>(*this);
    addAndMakeVisible(*menu);
    resized();
    menu->toFront(false);
}
void HunYinQiPanel::savePrefs() {
    if (ctx.saveHunYinQiSettings && !ctx.saveHunYinQiSettings(ctx.settings))
        inform("Could not save mix settings");
    auto self = SafePointer<HunYinQiPanel>(this);
    juce::MessageManager::callAsync([self] {
        if (self)
            self->menu.reset();
    });
    sync(false);
}
File HunYinQiPanel::exportsFolder() const {
    auto base = output;
    if (base == File{}) {
        auto path = draft["sessionOptions"]["render"]["destination"].toString();
        if (!File::isAbsolutePath(path))
            return {};
        base = File(path);
    }
    auto name =
        ctx.session.archive ? ctx.session.source.getFileNameWithoutExtension() : ctx.session.source.getFileName();
    return base.getChildFile(safeName(name)).getChildFile("Exports");
}
void HunYinQiPanel::chooseExport(bool all, String f) {
    if (summing.valid() || writing.valid() || !pendingAudio.empty() || !section)
        return;
    whole = all;
    format = f;
    exportRate = ctx.settings.mixRate ? ctx.settings.mixRate : section->rate;
    exportBits = bitsFor(ctx.settings, draft);
    jobs->cancelExport = false;
    if (exportsFolder() == File{}) {
        auto self = SafePointer<HunYinQiPanel>(this);
        chooser = std::make_unique<juce::FileChooser>(displayText("Choose the parent output folder"));
        chooser->launchAsync(juce::FileBrowserComponent::openMode |
                                 juce::FileBrowserComponent::canSelectDirectories,
                             [self](const auto &fc) {
                                 if (self && fc.getResult().isDirectory()) {
                                     self->output = fc.getResult();
                                     auto cfg = self->draft["sessionOptions"]["render"].clone();
                                     if (!cfg.getDynamicObject())
                                         cfg = object();
                                     put(cfg, "destination", self->output.getFullPathName());
                                     self->write("sessionOptions", "render", cfg);
                                     self->sumExport();
                                 }
                             });
        return;
    }
    sumExport();
}
void HunYinQiPanel::sumExport() {
    inform("Exporting… · Cancel from the VU menu"_js);
    auto sr = section->rate;
    summing = background([jobs = jobs, s = ctx.session, r = review, d = desk, prefs = ctx.settings,
                                              loaded = published == generation ? section : nullptr, sr,
                                              all = whole, rate = exportRate] {
        auto stop = [&jobs] { return jobs->stopping.load() || jobs->cancelExport.load(); };
        Audio mix(2);
        bool same =
            loaded && loaded->stretch.start == d.stretch.start && loaded->stretch.length == d.stretch.length;
        if (!all && same && !loaded->preparingAfter && loaded->ready == (size_t)std::llround(d.stretch.length * sr))
            mix = mixSection(*loaded, d, prefs.panLaw, true, false, stop);
        else {
            auto length = all ? d.duration : d.stretch.length, start = all ? 0. : d.stretch.start;
            size_t frames = (size_t)std::llround(length * sr);
            for (auto &ch : mix)
                ch.reserve(frames);
            // Only two output channels accumulate for whole-song export. Desk sources are paged 12 seconds at a
            // time.
            auto audible = d;
            audible.reference = "-";
            std::vector<HunYinQiChannel> sounding;
            for (int i = 0; i < (int)d.channels.size(); ++i)
                if (d.audible(i))
                    sounding.push_back(d.channels[i]);
            audible.channels = std::move(sounding);
            for (size_t pos = 0; pos < frames; pos += 12 * sr) {
                if (stop())
                    throw std::runtime_error("Cancelled");
                auto n = std::min(frames - pos, (size_t)(12 * sr));
                auto part =
                    prepareSection(s, r, audible, prefs, sr, {start + pos / (double)sr, n / (double)sr}, {}, stop);
                auto a = mixSection(*part, audible, prefs.panLaw, true, false, stop);
                for (int c = 0; c < 2; ++c)
                    mix[c].insert(mix[c].end(), a[c].begin(), a[c].end());
            }
        }
        if (all)
            trimMix(mix, sr);
        if (sr != rate)
            mix = resample(mix, sr, rate);
        if (stop())
            throw std::runtime_error("Cancelled");
        auto peak = measure(mix, rate).peak;
        return std::pair{std::move(mix), peak};
    });
}
void HunYinQiPanel::writeExport(OverDecision choice) {
    if (choice == OverDecision::cancel) {
        pendingAudio.clear();
        inform("Export cancelled");
        return;
    }
    auto dir = exportsFolder();
    auto title = (ctx.session.archive ? ctx.session.source.getFileNameWithoutExtension()
                                      : ctx.session.source.getFileName()) +
                 (whole ? " - whole song" : " - section " + timeLabel(desk.stretch.start).replace(":", "-"));
    writing =
        background([jobs = jobs, a = std::move(pendingAudio), dir, title, f = format, b = exportBits,
                                        rate = exportRate, prefs = ctx.settings, g = exportGain(over, choice)] {
            return exportMix(a, rate, dir, title, f, b, rate, prefs, g,
                             [&jobs] { return jobs->cancelExport.load() || jobs->stopping.load(); });
        });
    pendingAudio.clear();
}
void HunYinQiPanel::workTick() {
    if (ready(refWork)) {
        try {
            auto [version, g] = refWork.get();
            if (version == refRevision) {
                monitor.refGain = g;
                refMatched = true;
                player.update(section, desk, ctx.settings.panLaw, monitor);
            }
        } catch (const std::exception &e) {
            inform(String::fromUTF8(e.what()));
        }
    }
    if (monitor.ref && !realReference && published == generation && section && !section->blocks.empty() &&
        (!section->blocks[0]->reference.empty() || section->referenceInfo.isNotEmpty()) && !refWork.valid() && refDue > 0 && lastTick >= refDue) {
        refDue = 0;
        refWork = background([jobs = jobs, version = refRevision, s = section, d = desk,
                                                  law = ctx.settings.panLaw]() mutable {
            return std::pair{version,referenceMatch(*s, std::move(d), law, [&jobs] { return jobs->stopping.load(); })};
        });
    }
    if (ready(summing))
        try {
            std::tie(pendingAudio, over) = summing.get();
            if (jobs->cancelExport) {
                writeExport(OverDecision::cancel);
                return;
            }
            if (over > 0) {
                auto self = SafePointer<HunYinQiPanel>(this);
                auto *dialog = new juce::AlertWindow(displayText("Mix exceeds 0 dBFS"), displayText("True peak " + unitLabel(over, " dBTP")),
                                                     juce::MessageBoxIconType::WarningIcon, this);
                dialog->addButton("Lower " + unitLabel(over, " dB") + " and export", 1,
                                  juce::KeyPress(juce::KeyPress::returnKey));
                dialog->addButton("Export as is", 2);
                dialog->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
                dialog->enterModalState(true, juce::ModalCallbackFunction::create([self](int n) {
                                            if (self)
                                                self->writeExport(n == 1   ? OverDecision::lower
                                                                  : n == 2 ? OverDecision::asIs
                                                                           : OverDecision::cancel);
                                        }),
                                        true);
            } else
                writeExport(OverDecision::asIs);
        } catch (const std::exception &e) {
            inform(String::fromUTF8(e.what()));
        }
    if (ready(writing))
        try {
            lastFile = writing.get();
            inform("Exported " + lastFile.getFullPathName());
            showFile.setVisible(true);
        } catch (const std::exception &e) {
            inform(String::fromUTF8(e.what()));
        }
}
void HunYinQiPanel::exportOptions() {
    auto *dialog = new juce::AlertWindow(displayText("Export options"), "", juce::MessageBoxIconType::NoIcon, this);
    StringArray bits{"As render", "32", "24", "16"}, rates{"Session", "44100", "48000", "88200", "96000"},
        kbps{"320", "256", "192", "128"};
    auto field = [&](String key, String title, StringArray vals, int value) {
        dialog->addComboBox(key, vals, displayText(title));
        dialog->getComboBoxComponent(key)->setSelectedId(std::max(0, vals.indexOf(String(value))) + 1);
    };
    field("bits", "PCM bit depth", bits, ctx.settings.mixBits);
    field("rate", "Sample rate", rates, ctx.settings.mixRate);
    field("kbps", "MP3 bitrate", kbps, ctx.settings.mp3Kbps);
    dialog->addButton("Cancel", 0);
    dialog->addButton("Save", 1);
    auto self = SafePointer<HunYinQiPanel>(this);
    dialog->enterModalState(true, juce::ModalCallbackFunction::create([self, dialog](int ok) {
                                if (self && ok) {
                                    auto read = [&](String k) {
                                        return dialog->getComboBoxComponent(k)->getText().getIntValue();
                                    };
                                    self->ctx.settings.mixBits = read("bits");
                                    self->ctx.settings.mixRate = read("rate");
                                    self->ctx.settings.mp3Kbps = read("kbps");
                                    self->savePrefs();
                                }
                            }),
                            true);
}
} // namespace qianzou::ui
