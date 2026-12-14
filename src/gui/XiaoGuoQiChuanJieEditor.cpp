#include "Editors.h"
#include "OriginalPlayer.h"
#include "core/XiaoGuoQiChuanJieFilters.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <future>
#include <thread>

namespace qianzou::ui {
namespace {
const auto silent = juce::dontSendNotification;
struct Group {
    String title;
    Rectangle<int> box;
    std::vector<std::pair<String, juce::Component *>> fields;
};

class Plugins final : public EditorPanel, private juce::Timer {
  public:
    explicit Plugins(EditorContext c) : EditorPanel(std::move(c), Page::plugins) {
        for (juce::Component *p :
             std::initializer_list<juce::Component *>{&folders, &add, &remove, &scan, &results})
            addAndMakeVisible(p);
        auto config = juce::JSON::parse(folderFile());
        if (config.isArray()) {
            for (int i = 0; i < config.size(); ++i)
                paths.add(config[i].toString());
        } else {
#if JUCE_WINDOWS
            paths.add(juce::SystemStats::getEnvironmentVariable("CommonProgramFiles",
                                                                "C:\\Program Files\\Common Files") +
                      "\\VST3");
#elif JUCE_MAC
            paths.add(File::getSpecialLocation(File::userHomeDirectory).getChildFile("Library/Audio/Plug-Ins/VST3").getFullPathName());
            paths.add("/Library/Audio/Plug-Ins/VST3");
#else
            paths.add(File::getSpecialLocation(File::userHomeDirectory).getChildFile(".vst3").getFullPathName());
            paths.add("/usr/local/lib/vst3");
            paths.add("/usr/lib/vst3");
#endif
        }
        results.setMultiLine(true);
        results.setReadOnly(true);
        results.setFont(font(14));
        add.onClick = [this] {
            chooser = std::make_unique<juce::FileChooser>(displayText("Add VST3 folder"));
            chooser->launchAsync(juce::FileBrowserComponent::openMode |
                                     juce::FileBrowserComponent::canSelectDirectories,
                                 [p = SafePointer<Plugins>(this)](auto &fc) {
                                     if (p && fc.getResult().isDirectory()) {
                                         p->paths.addIfNotAlreadyThere(fc.getResult().getFullPathName());
                                         p->refresh(true);
                                     }
                                 });
        };
        remove.onClick = [this] {
            paths.removeString(folders.getText());
            refresh(true);
        };
        scan.onClick = [this] {
            if (job.valid()) {
                cancel = true;
                return;
            }
            var dirs(paths);
            auto prefs = ctx.settings;
            cancel = false;
            scan.setButtonText("Cancel");
            inform("Scanning VST3 effects…"_js);
            job = std::async(std::launch::async, [this, dirs, prefs] {
                for (auto &f : vstBundles(dirs)) {
                    if (cancel)
                        break;
                    scanVst(f, prefs);
                }
            });
            startTimerHz(5);
        };
        discard.setVisible(false);
        accept.setButtonText("Close");
        refresh(false);
    }
    ~Plugins() override {
        cancel = true;
        if (job.valid())
            job.wait();
    }
    void layout(Rectangle<int> a) override {
        auto row = a.removeFromTop(34);
        scan.setBounds(row.removeFromRight(105));
        remove.setBounds(row.removeFromRight(90).reduced(2, 0));
        add.setBounds(row.removeFromRight(110).reduced(2, 0));
        folders.setBounds(row.reduced(2, 0));
        results.setBounds(a.reduced(0, 10));
    }

  private:
    juce::ComboBox folders;
    juce::TextButton add{"Add folder…"_js}, remove{"Remove"}, scan{"Scan"};
    juce::TextEditor results;
    StringArray paths;
    std::unique_ptr<juce::FileChooser> chooser;
    std::future<void> job;
    std::atomic<bool> cancel{false};
    File folderFile() const { return ctx.settings.home.getChildFile("plugin-folders.json"); }
    void refresh(bool save) {
        if (save && !saveJson(folderFile(), var(paths)))
            inform("Could not save scan folders");
        folders.clear(silent);
        folders.addItemList(paths, 1);
        folders.setSelectedId(1, silent);
        auto cat = pluginCatalogue(ctx.settings);
        StringArray lines;
        for (auto &p : cat.getDynamicObject()->getProperties()) {
            auto v = p.value;
            if (v["error"].toString().isNotEmpty())
                lines.add((displayText(v["blacklisted"] ? "Blacklisted" : "Unavailable") + "   ") +
                          v["path"].toString() + "   " + v["error"].toString());
            for (int i = 0; i < v["entries"].size(); ++i) {
                auto e = v["entries"][i];
                lines.add(e["name"].toString() + "    ·    "_js + e["maker"].toString() + "    ·    VST3"_js);
            }
        }
        results.setText(lines.isEmpty() ? displayText("No scanned plugins") : lines.joinIntoString("\n"), false);
    }
    void timerCallback() override {
        if (job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        try {
            job.get();
            inform(cancel ? "Scan cancelled" : "Scan complete");
        } catch (const std::exception &e) {
            inform(String::fromUTF8(e.what()));
        }
        stopTimer();
        scan.setButtonText("Scan");
        refresh(false);
    }
};

class Chains final : public EditorPanel, private juce::Timer {
  public:
    explicit Chains(EditorContext c) : EditorPanel(std::move(c), Page::xiaoGuoQiChuanJie) {
        groups = {{"Track and chain"}, {"Plugins"}, {"Emphasis"}, {"Macros"}, {"Listen"}, {"SATURATION SWEET SPOT"},{"Saturation"}};
        auto group = [this](int i, String label, juce::Component &control) {
            groups[i].fields.emplace_back(label, &control);
            addAndMakeVisible(control);
            control.setName(label);
        };
        group(0, "Track", tracks);
        group(0, "Chain", library);
        group(0, "Name", name);
        group(0, "", store);
        group(0, "", rename);
        group(0, "", del);
        group(1, "Slot", slots);
        group(1, "Find", search);
        search.setTextToShowWhenEmpty(displayText("Name, maker or category"), ctx.style.muted);
        search.onTextChange = [this] { filterCatalogue(); };
        group(1, "Available", available);
        group(1, "", add);
        group(1, "", remove);
        group(1, "", up);
        group(1, "", down);
        group(1, "", skip);
        group(1, "Oversampling", os);
        group(1, "", editor);
        group(1, "Tail", tail);
        group(2, "Band", band);
        group(2, "Around", around);
        group(2, "Frequency", freq);
        group(2, "Q", q);
        group(2, "Gain", boost);
        group(2, "", bandMatch);
        bandMatch.setClickingTogglesState(true);
        bandMatch.onClick = [this] { bandEdit(); };
        group(3, "Macro", macro);
        group(3, "Destination", param);
        group(3, "Low", lo);
        group(3, "High", hi);
        group(3, "", assign);
        group(3, "", learn);
        group(3, "", suggest);
        group(3, "Value", amount);
        group(3, "", clear);
        group(4, "Section", span);
        group(4, "Input level", inputMode);
        group(4, "Reference", inputDb);
        group(4, "Gain in", drive);
        group(4, "Mix", mix);
        group(4, "Monitor out", monitor);
        group(4, "", play);
        group(4, "", before);
        group(4, "", yinLiangPiPei);
        group(4, "VU reference", vuZero);
        vuZero.addItemList({"Auto", "−20 dBFS"_js, "−18 dBFS"_js, "−14 dBFS"_js, "−12 dBFS"_js}, 1);
        vuZero.setSelectedId(1, silent);
        vuZero.onChange = [this] { repaint(); };
        group(5, "", measure);
        group(5, "View", view);
        group(5, "Bands", resolution);
        group(5, "Fall", fall);
        group(5, "", hold);
        resolution.addItemList({"1/3 octave", "1/6 octave", "1/12 octave"}, 1);
        resolution.setSelectedId(1, silent);
        resolution.onChange = [this] {
            bars.clear();
            peaks.clear();
            updateHost();
        };
        fall.addItemList({"Slow", "Medium", "Fast"}, 1);
        fall.setSelectedId(2, silent);
        hold.setClickingTogglesState(true);
        group(5, "", autoBaoHeTianMiDian);
        group(5, "", useBaoHeTianMiDian);
        group(5, "Target", baoHeTianMiDianMode);
        baoHeTianMiDianMode.addItemList({"Harmonic colour", "Peak reduction"}, 1);
        group(5, "Amount", baoHeTianMiDianTarget);
        for (auto &t : ctx.review.tracks)
            tracks.addItem(t.copyTag.isEmpty() ? t.name : t.output, tracks.getNumItems() + 1);
        for (int i = 0; i < (int)ctx.review.tracks.size(); ++i)
            if (ctx.review.tracks[i].name == ctx.selected)
                tracks.setSelectedId(i + 1, silent);
        if (!tracks.getSelectedId())
            tracks.setSelectedId(1, silent);
        auto cat = pluginCatalogue(ctx.settings);
        catalogue.push_back(baoHeQiSlot());
        available.addItem("Saturation",1);
        for (auto &p : cat.getDynamicObject()->getProperties())
            for (int i = 0; i < p.value["entries"].size(); ++i) {
                auto e = p.value["entries"][i];
                catalogue.push_back(e);
                available.addItem(e["name"].toString(), (int)catalogue.size());
            }
        available.setSelectedId(1, silent);
        available.setTextWhenNothingSelected("Scan in Installed plugins");
        os.addItemList({"1×"_js, "2×"_js, "4×"_js}, 1);
        band.addItemList({"Band 1", "Band 2"}, 1);
        band.setSelectedId(1, silent);
        macro.addItemList({"Macro 1", "Macro 2", "Macro 3", "Macro 4", "Switch 1", "Switch 2"}, 1);
        macro.setSelectedId(1, silent);
        inputMode.addItemList({"Track level", "Auto drum hits", "Custom RMS", "By hits"}, 1);
        auto slider = [](juce::Slider &s, double min, double max, double step, String suffix) {
            s.setSliderStyle(juce::Slider::LinearHorizontal);
            s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 72, 22);
            s.setRange(min, max, step);
            s.setTextValueSuffix(suffix);
        };
        slider(tail, 0, 20, .1, " s");
        tail.onValueChange = [this] { set("tail", tail.getValue()); };
        slider(span, 3, 40, 1, " s");
        span.setValue(12, silent);
        span.onValueChange = [this] { locateSection(sectionStart); };
        span.onDragEnd = [this] {
            if (playing)
                prepareSection();
        };
        slider(inputDb, -40, 0, .1, " dB");
        slider(drive, -48, 24, .5, " dB");
        slider(mix, 0, 100, 1, " %");
        slider(freq, 20, 20000, 1, " Hz");
        freq.setSkewFactorFromMidPoint(1200.);
        slider(q, .2, 8, .05, "");
        slider(boost, -18, 18, .5, " dB");
        slider(lo, 0, 1, .01, "");
        slider(hi, 0, 1, .01, "");
        hi.setValue(1, silent);
        slider(amount, 0, 1, .01, "");
        slider(monitor, -24, 12, .5, " dB");
        slider(baoHeTianMiDianTarget, .1, 12, .1, " %");
        group(6,"",bankA); group(6,"",bankB); group(6,"",copyBank);
        group(6,"Character",character);
        character.addItemList({"Soft","Firm"},1);
        for(auto [key,label,dial,lo,hi]:std::initializer_list<std::tuple<String,String,juce::Slider*,double,double>>{
                {"drive","Drive",&satDrive,0.,30.},{"tone","Tone",&satTone,-12.,12.},
                {"mix","Mix",&satMix,0.,100.},{"output","Output",&satOut,-24.,12.}}) {
            slider(*dial,lo,hi,.1,key=="mix"?" %":" dB");group(6,label,*dial);
            dial->onValueChange=[this,key,dial]{auto v=bank();if(v.isObject()){put(v,key,dial->getValue());edited();}};
        }
        character.onChange=[this]{auto v=bank();if(v.isObject()){put(v,"character",character.getText());edited();}};
        bankA.onClick=[this]{selectBank("A");};bankB.onClick=[this]{selectBank("B");};
        copyBank.onClick=[this]{auto e=slot();put(e,"B",e["A"].clone());edited();showSlot();};
        tracks.onChange = [this] { selectTrack(); };
        library.onChange = [this] {
            shutdown();
            chain = library.getSelectedId() == 1 ? xiaoGuoQiChuanJieDefaults() : readXiaoGuoQiChuanJie(ctx.settings, library.getText());
            put(chain, "preset", library.getText());
            syncControls();
            auto ref = library.getText() == "None" ? xiaoGuoQiChuanJieDefaults() : object();
            put(ref, "preset", library.getText());
            write(editingTrack, "xiaoGuoQiChuanJie", ref);
        };
        store.onClick = [this] { saveLibrary(false); };
        rename.onClick = [this] { saveLibrary(true); };
        del.onClick = [this] {
            auto n = library.getText();
            if (n != "None" && library.getSelectedId() > 1 && file(n).deleteFile()) {
                refreshLibrary();
                inform("Removed " + n + " from library");
            }
        };
        slots.onChange = [this] { if(watchEditor)shutdown();showSlot();if(playing && hasBaoHeQi(chain))prepareBanks(); };
        available.onChange = [this] {
            add.setEnabled(available.getSelectedId() > 0 && chain["plugins"].size() < 4);
        };
        add.onClick = [this] {
            int i = available.getSelectedId() - 1;
            if (i < 0 || i >= (int)catalogue.size())
                return;
            shutdown();
            if (chain["name"].toString() == "None") {
                put(chain, "name", catalogue[i]["name"]);
                name.setText(chain["name"].toString(), false);
            }
            chain["plugins"].getArray()->add(catalogue[i].clone());
            reorder(chain["plugins"].size());
        };
        remove.onClick = [this] {
            if (slots.getSelectedId() > 0) {
                shutdown();
                int removed = slots.getSelectedId() - 1;
                chain["plugins"].getArray()->remove(removed);
                for (int i = 0; i < chain["macros"].size(); ++i)
                    if (auto *maps = chain["macros"][i]["maps"].getArray())
                        for (int k = maps->size(); k-- > 0;) {
                            auto v = maps->getReference(k);
                            int at = v["slot"];
                            if (at == removed)
                                maps->remove(k);
                            else if (at > removed)
                                put(v, "slot", at - 1);
                        }
                for (int i = 0; i < chain["bands"].size(); ++i) {
                    auto b = chain["bands"][i];
                    int at = b.getProperty("slot", -1);
                    if (at == removed) {
                        put(b, "slot", -1);
                        put(b, "db", 0.);
                    } else if (at > removed)
                        put(b, "slot", at - 1);
                }
                reorder(1);
            }
        };
        up.onClick = [this] { move(-1); };
        down.onClick = [this] { move(1); };
        skip.onClick = [this] {
            auto e = slot();
            if (e.isObject()) {
                put(e, "bypass", !static_cast<bool>(e["bypass"]));
                skip.setToggleState(e["bypass"], silent);
                edited();
            }
        };
        os.onChange = [this] {
            if (slot().isObject()) {
                shutdown();
                auto e = slot();
                put(e, "os", 1 << (os.getSelectedId() - 1));
                edited();
            }
        };
        editor.onClick = [this] {
            action([&] {
                ensureHost();
                finishSettings();
                capture();
                nativeState = juce::JSON::toString(host->state()["plugins"], true);
                host->editor(nativeIndex>=0?0:slots.getSelectedId()-1);
                watchEditor = true;
            });
        };
        name.onReturnKey = [this] { markName(); };
        name.onFocusLost = name.onReturnKey;
        for (auto *b : {&before, &yinLiangPiPei}) {
            b->setClickingTogglesState(true);
            b->onClick = [this] { updateHost(); };
        }
        play.onClick = [this] {
            if (playing) {
                shutdown();
                return;
            }
            prepareSection();
        };
        drive.onValueChange = [this] { set("gainIn", drive.getValue()); };
        mix.onValueChange = [this] { set("mix", mix.getValue()); };
        inputMode.onChange = [this] { set("inputMode", inputMode.getText()); };
        inputDb.onValueChange = [this] { set("inputDb", inputDb.getValue()); };
        monitor.onValueChange = [this] {
            if (playing && hasBaoHeQi(chain)) localPlayer.setGain(monitor.getValue());
            else updateHost();
        };
        band.onChange = [this] { showBand(); };
        around.onChange = [this] { bandEdit(); };
        for (auto *s : {&freq, &q, &boost})
            s->onValueChange = [this] { bandEdit(); };
        macro.onChange = [this] { showMacro(); };
        amount.onValueChange = [this] {
            auto m = arrayEntry("macros", macro.getSelectedId() - 1);
            put(m, "value", amount.getValue());
            put(chain, "macro" + String(macro.getSelectedId()), amount.getValue());
            edited();
        };
        assign.onClick = [this] {
            auto m = arrayEntry("macros", macro.getSelectedId() - 1);
            auto maps = m["maps"].clone();
            if (!maps.isArray())
                maps = juce::Array<var>{};
            int i = param.getSelectedId() - 1;
            if (i < 0 || i >= parameterIds.size())
                return;
            auto v = object();
            put(v, "slot", slots.getSelectedId() - 1);
            put(v, "param", parameterIds[i]);
            put(v, "min", lo.getValue());
            put(v, "max", hi.getValue());
            maps.append(v);
            put(m, "maps", maps);
            edited();
            showMacro();
        };
        learn.onClick = [this] {
            action([&] {
                ensureHost();
                int index = slots.getSelectedId() - 1;
                if (index < 0)
                    return;
                finishSettings();
                host->editor(nativeIndex>=0?0:index);
                auto snapshot = host->state()["plugins"];
                nativeState = juce::JSON::toString(snapshot, true);
                lastParams = snapshot[nativeIndex>=0?0:index]["values"].clone();
                watchEditor = learning = true;
                inform("Move a plugin parameter to assign it");
            });
        };
        param.onChange = [this] {
            String id = parameterIds[param.getSelectedId() - 1];
            bool gain = id == "$gain", blend = id == "$mix";
            for (auto *s : {&lo, &hi})
                s->setRange(gain ? -48. : 0., blend ? 100. : gain ? 24. : 1., gain || blend ? .1 : .01);
            lo.setValue(lo.getMinimum(), silent);
            hi.setValue(hi.getMaximum(), silent);
        };
        suggest.onClick = [this] {
            action([&] {
                finishSettings();
                auto captured = host ? host->state() : chain;
                juce::Array<var> macros;
                for (int m = 0; m < 6; ++m) {
                    auto macro = object();
                    juce::Array<var> maps;
                    double initial = 0;
                    String word = StringArray{"drive", "mix", "tone", "output", "bypass", "bypass"}[m];
                    for (int s = 0; s < captured["plugins"].size() && maps.isEmpty(); ++s) {
                        auto slot = captured["plugins"][s];
                        auto map = object();
                        put(map, "slot", s);
                        if (m >= 4) {
                            if (s != (m == 4 ? 0 : captured["plugins"].size() - 1))
                                continue;
                            put(map, "param", "$bypass");
                            initial = slot["bypass"] ? 1. : 0.;
                            maps.add(map);
                        } else
                            for (int j = 0; j < slot["parameters"].size(); ++j) {
                                auto p = slot["parameters"][j];
                                if (!p["name"].toString().containsIgnoreCase(word))
                                    continue;
                                put(map, "param", p["id"]);
                                initial = slot["values"].getProperty(p["id"].toString(), p["value"]);
                                maps.add(map);
                                break;
                            }
                    }
                    put(macro, "maps", maps);
                    put(macro, "value", initial);
                    put(chain, "macro" + String(m + 1), initial);
                    macros.add(macro);
                }
                put(chain, "macros", macros);
                showMacro();
                edited();
            });
        };
        clear.onClick = [this] {
            auto m = arrayEntry("macros", macro.getSelectedId() - 1);
            put(m, "maps", juce::Array<var>{});
            edited();
            showMacro();
        };
        baoHeTianMiDianTarget.onValueChange = [this] {
            set(baoHeTianMiDianMode.getSelectedId() == 2 ? "baoHeTianMiDianLoss" : "baoHeTianMiDianThd", baoHeTianMiDianTarget.getValue());
        };
        baoHeTianMiDianMode.onChange = [this] {
            set("baoHeTianMiDianMode", baoHeTianMiDianMode.getText());
            refreshTarget();
        };
        view.addItemList({"Distortion and peak reduction", "Frequency response", "Live spectrum"}, 1);
        view.setSelectedId(1, silent);
        view.onChange = [this] { repaint(); };
        autoBaoHeTianMiDian.setClickingTogglesState(true);
        autoBaoHeTianMiDian.onClick = [this] { set("autoBaoHeTianMiDian", autoBaoHeTianMiDian.getToggleState()); };
        measure.onClick = [this] {
            if (baoHeTianMiDianJob.valid() || !track())
                return;
            auto s = ctx.session;
            auto r = ctx.review;
            auto t = *track();
            auto prefs = ctx.settings;
            auto cfg = chain.clone();
            measuredId = editingTrack;
            inform("Measuring harmonic colour and peak reduction…"_js);
            baoHeTianMiDianJob = std::async(std::launch::async,
                                  [this, cfg, s, r, t, prefs, duration = span.getValue(), start = sectionStart] {
                                      auto a = xiaoGuoQiChuanJieListeningSection(s, r, t, prefs, 48000, duration, start);
                                      return baoHeTianMiDian(cfg, a, 48000, [this] { return stopping.load(); });
                                  });
        };
        useBaoHeTianMiDian.onClick = [this] { drive.setValue(reading.proposal); };
        refreshLibrary();
        selectTrack();
        if (chain["plugins"].size())
            measure.onClick();
        startTimerHz(4);
    }
    bool preparing() const override { return baoHeTianMiDianJob.valid(); }
    ~Chains() override {
        stopping = true;
        if (audioJob.valid())
            audioJob.wait();
        if (baoHeTianMiDianJob.valid())
            baoHeTianMiDianJob.wait();
        host.reset();
    }
    void paint(Graphics &g) override {
        EditorPanel::paint(g);
        for (auto &group : groups) {
            if(group.box.isEmpty())continue;
            auto a = group.box;
            g.setColour(ctx.style.panel);
            g.fillRoundedRectangle(a.toFloat(), 6);
            caption(g, group.title, a.reduced(12, 4).withHeight(26), ctx.style.accent, 15, true);
            for (auto &[s, c] : group.fields)
                if (s.isNotEmpty()) {
                    auto b = c->getBounds();
                    caption(g, s, b.withX(a.getX() + 12).withWidth(std::max(0, b.getX() - a.getX() - 17)),
                            ctx.style.muted, 12);
                }
        }
        if (auto *t = track(); t && !waveBox.isEmpty()) {
            paintWave(g, waveBox, t->data, ctx.style);
            double duration = trackDuration();
            double scale = waveBox.getWidth() / duration;
            auto selected =
                Rectangle<float>(waveBox.getX() + (float)(sectionStart * scale), (float)waveBox.getY(),
                                 (float)(std::min(duration, span.getValue()) * scale), (float)waveBox.getHeight());
            g.setColour(ctx.style.selection.withAlpha(.55f));
            g.fillRect(selected);
            g.setColour(ctx.style.accent);
            g.drawRect(selected, 1.f);
        }
        if (!vuBox.isEmpty()) {
            auto b = vuBox;
            auto meter = b.removeFromLeft(std::min(155, b.getWidth() / 2)).toFloat().reduced(5, 0);
            auto centre = juce::Point<float>(meter.getCentreX(), meter.getBottom());
            float radius = std::min(meter.getWidth() * .48f, meter.getHeight());
            double zero = vuZero.getSelectedId() == 1
                              ? (reading.available ? std::clamp(-18. - reading.proposal, -24., -10.) : -18.)
                              : std::array{-20., -18., -14., -12.}[vuZero.getSelectedId() - 2];
            auto tip = [&](double vu, float radius) {
                double theta = (std::clamp(vu, -20., 3.) + 20) / 23. * 2. - 1.;
                return centre +
                       juce::Point<float>(radius * (float)std::sin(theta), -radius * (float)std::cos(theta));
            };
            for (int v : {-20, -10, -5, 0, 3}) {
                g.setColour(v > 0 ? ctx.style.amber : ctx.style.line);
                g.drawLine({tip(v, radius * .83f), tip(v, radius)}, 1.5f);
            }
            for (bool output : {false, true}) {
                double db = meters.getProperty(output ? "rmsOut" : "rmsIn", silenceDb);
                g.setColour(output ? ctx.style.accent : ctx.style.muted);
                g.drawLine({centre, tip(db - zero, radius * .88f)}, output ? 2.5f : 1.f);
            }
            for (bool output : {false, true}) {
                auto k = output ? "rmsOut" : "rmsIn", pk = output ? "tpOut" : "tpIn";
                double rms = meters.getProperty(k, silenceDb), tp = meters.getProperty(pk, silenceDb);
                caption(g,
                        String(output ? "OUT  " : "IN     ") + dbLabel(rms) + " RMS    " + dbLabel(tp) +
                            " dBTP    Crest " + String(tp - rms, 1) + " dB",
                        b.removeFromTop(18), output ? ctx.style.accent : ctx.style.muted, 12);
            }
        }
        auto graphArea = graph;
        if (view.getSelectedId() == 1 && reading.figures.isNotEmpty()) {
            if (reading.warnings.isNotEmpty())
                caption(g, reading.warnings, graphArea.removeFromBottom(17), ctx.style.amber, 11);
            caption(g, reading.figures, graphArea.removeFromBottom(17), ctx.style.ink, 12);
        }
        auto a = graphArea.toFloat();
        g.setColour(ctx.style.line);
        for (int i = 0; i <= 4; ++i)
            g.drawHorizontalLine((int)(a.getY() + i * a.getHeight() / 4), a.getX(), a.getRight());
        bool response = view.getSelectedId() == 2;
        auto graphLine = [&](const std::vector<double> &points, Colour colour, auto normalize) {
            if (points.size() < 2)
                return;
            juce::Path path;
            for (size_t i = 0; i < points.size(); ++i) {
                float x = a.getX() + a.getWidth() * i / (points.size() - 1);
                float y = a.getBottom() - a.getHeight() * (float)std::clamp(normalize(points[i]), 0., 1.);
                if (i)
                    path.lineTo(x, y);
                else
                    path.startNewSubPath(x, y);
            }
            g.setColour(colour);
            g.strokePath(path, juce::PathStrokeType(2));
        };
        if (view.getSelectedId() == 3) {
            auto after = meters["outputSpectrum"], before = meters["inputSpectrum"];
            std::vector<double> line;
            for (int i = 0; i < after.size(); ++i) {
                float step = a.getWidth() / after.size(),
                      h = a.getHeight() *
                          (float)std::clamp(((i < (int)bars.size() ? bars[i] : (double)after[i]) + 84) / 84., 0.,
                                            1.);
                g.setColour(ctx.style.selection);
                g.fillRect(a.getX() + step * i, a.getBottom() - h, std::max(1.f, step - 1), h);
                if (hold.getToggleState() && i < (int)peaks.size()) {
                    g.setColour(ctx.style.amber);
                    g.drawHorizontalLine(
                        (int)(a.getBottom() - a.getHeight() * std::clamp((peaks[i] + 84) / 84., 0., 1.)),
                        a.getX() + step * i, a.getX() + step * (i + 1) - 1);
                }
                line.push_back(before[i]);
            }
            graphLine(line, ctx.style.accent, [](double v) { return (v + 84) / 84.; });
        } else if (response)
            graphLine(reading.response, ctx.style.accent, [](double v) { return .5 + v / 36.; });
        else {
            graphLine(reading.distortion, ctx.style.accent,
                      [](double v) { return std::log1p(v) / std::log(41.); });
            graphLine(reading.crestLoss, ctx.style.amber, [](double v) { return v / 18.; });
            if (!reading.drive.empty()) {
                auto position = [&](double db) { return a.getX() + a.getWidth() * (float)((db + 48) / 72.); };
                g.setColour(ctx.style.red);
                g.drawVerticalLine((int)position(drive.getValue()), a.getY(), a.getBottom());
                if (reading.available) {
                    g.setColour(ctx.style.accent.withAlpha(.16f));
                    g.fillRect(position(reading.proposal - 1.5), a.getY(), a.getWidth() / 24, a.getHeight());
                }
            }
        }
        caption(g,
                view.getSelectedId() != 1 ? "20 Hz                                              20 kHz"
                                          : "Gain in    −48 dB                                +24 dB"_js,
                graphArea.withTrimmedTop(std::max(0, graphArea.getHeight() - 21)), ctx.style.muted, 11);
        caption(g, view.getSelectedId() == 3 ? String("Input / Output") : reading.kind, graph.withHeight(22),
                ctx.style.ink, 13);
    }
    void mouseDown(const juce::MouseEvent &e) override {
        if (waveBox.contains(e.getPosition())) {
            locateSection((e.x - waveBox.getX()) * trackDuration() / std::max(1, waveBox.getWidth()));
            if (playing)
                prepareSection();
        }
    }
    void layout(Rectangle<int> a) override {
        int col = a.getWidth() / 3;
        for (int i = 0; i < 7; ++i) {
            auto &group = groups[i];
            bool sat=slot()["builtin"].toString()=="baoHeQi";
            bool visible=(i!=3 || !sat) && (i!=6 || sat);
            for(auto& field:group.fields)field.second->setVisible(visible);
            if(!visible){group.box={};continue;}
            int row = i >= 3 ? 1 : 0;
            // Stack the listening controls opposite the ordered plugin rack.
            int c = i == 0 || i == 4 ? 0 : i == 1 || i == 3 || i==6 ? 1 : 2;
            group.box =
                Rectangle<int>(a.getX() + c * col, a.getY() + row * a.getHeight() / 2, col, a.getHeight() / 2)
                    .reduced(4);
            auto b = group.box.reduced(12, 8);
            b.removeFromTop(27);
            if (i == 4) {
                vuBox = b.removeFromBottom(std::clamp(b.getHeight() / 6, 36, 58)).reduced(2);
                waveBox = b.removeFromTop(std::clamp(b.getHeight() / 8, 20, 46)).reduced(2);
            }
            if (i == 5)
                graph = b.removeFromBottom(std::max(45, b.getHeight() / 3)).reduced(4);
            int h = std::clamp(b.getHeight() / (int)group.fields.size(), 12, 34);
            for (auto &[label, ctl] : group.fields) {
                auto line = b.removeFromTop(h).reduced(0, 2);
                if (label.isNotEmpty())
                    line.removeFromLeft(std::min(96, b.getWidth() / 3));
                ctl->setBounds(line);
            }
        }
    }

  private:
    String editingTrack, listeningId, measuredId;
    std::vector<Group> groups;
    Rectangle<int> graph, vuBox, waveBox;
    double sectionStart = 0.;
    std::vector<double> bars, peaks;
    juce::ComboBox vuZero, resolution, fall;
    juce::TextButton hold{"Peak hold"}, bandMatch{"Band match"};
    std::vector<var> catalogue;
    StringArray parameterIds;
    var chain, meters;
    juce::ComboBox tracks, library, slots, available, os, band, around, macro, param, inputMode, view, baoHeTianMiDianMode;
    juce::TextEditor name, search;
    juce::Slider span, drive, mix, tail, freq, q, boost, lo, hi, amount, monitor, baoHeTianMiDianTarget, inputDb;
    juce::TextButton store{"Save FX chain / Save as"}, rename{"Rename library chain"}, del{"Delete library chain"},
        add{"Add plugin"}, remove{"Remove plugin"}, up{"Move up"}, down{"Move down"}, skip{"Bypass"},
        editor{"Open plugin editor"}, play{"Play section"}, before{"BEFORE"}, yinLiangPiPei{"GAIN MATCH"},
        assign{"Map parameter"}, learn{"Learn from editor"}, suggest{"Auto mappings"}, clear{"Clear mappings"},
        measure{"Measure chain"}, autoBaoHeTianMiDian{"Use recommended drive"}, useBaoHeTianMiDian{"Apply proposed gain"};
    std::shared_ptr<const Audio> listeningInput = std::make_shared<Audio>();
    OriginalPlayer localPlayer;
    std::shared_ptr<const Audition> localBuffers;
    var localMeters() const {
        auto& pair=*localBuffers;
        bool b=slot()["bank"].toString()=="B";
        auto& wet=b?pair.after:pair.before;
        auto end=std::max<int64_t>(0,std::llround((localPlayer.position()-pair.start)*pair.rate));
        auto meter=object();
        for(bool output:{false,true}){
            auto& source=output?wet:*listeningInput;
            if(source.empty() || source.front().empty())continue;
            double amp=output && b?pair.yinLiangPiPeiGain:1.;
            Audio segment(source.size(),std::vector<double>(2048));
            for(size_t c=0;c<source.size();++c)
                for(int i=0;i<2048;++i){auto pos=end-2048+i;if(pos>=0 && pos<(int64_t)source[c].size())segment[c][i]=source[c][pos]*amp;}
            auto levels=qianzou::measure(segment,pair.rate);
            put(meter,output?"rmsOut":"rmsIn",levels.rms);
            put(meter,output?"tpOut":"tpIn",levels.peak);
            put(meter,output?"outputSpectrum":"inputSpectrum",filters::meterSpectrum([&](int i){return segment[0][i];},
                 pair.rate,3 << std::max(0,resolution.getSelectedId()-1)));
        }
        return meter;
    }
    juce::Slider satDrive,satTone,satMix,satOut;
    juce::TextButton bankA{"A"},bankB{"B"},copyBank{TRANS("Copy A to B")};
    juce::ComboBox character;
    std::future<std::shared_ptr<Audition>> localJob;
    unsigned localRevision=0, preparingRevision=0;
    var bank() const {auto e=slot();return e.getProperty(e["bank"].toString(),{});}
    void selectBank(String id) {
        auto e=slot();put(e,"bank",id);record();showSlot();
        localPlayer.compare(id=="B",true);
    }
    void prepareBanks() {
        ++localRevision;
        if(localJob.valid() || listeningInput->empty())return;
        preparingRevision=localRevision;
        localJob=std::async(std::launch::async,[input=listeningInput,c=chain.clone(),i=slots.getSelectedId()-1,
                                                bypass=before.getToggleState(),matched=yinLiangPiPei.getToggleState(),start=sectionStart]() mutable {
            auto p=std::make_shared<Audition>();p->rate=48000;p->start=start;p->before=*input;p->after=*input;
            if(!bypass){
                auto e=juce::isPositiveAndBelow(i,c["plugins"].size())?c["plugins"][i]:var{};
                bool sat=e["builtin"].toString()=="baoHeQi";
                if(sat)put(e,"bank","A");
                auto a=processXiaoGuoQiChuanJie(p->before,p->rate,c);if(a.notice.isNotEmpty())throw std::runtime_error(a.notice.toStdString());
                if(sat){put(e,"bank","B");auto b=processXiaoGuoQiChuanJie(p->after,p->rate,c);
                    if(b.notice.isNotEmpty())throw std::runtime_error(b.notice.toStdString());}else p->after=p->before;
                if (matched) {
                    auto loud = [&](const Audio &audio) { return qianzou::measure(audio, p->rate, false).integrated; };
                    auto first = loud(p->before), second = loud(p->after), original = loud(*input);
                    if (first > silenceDb && second > silenceDb)
                        p->yinLiangPiPeiGain = std::pow(10., std::clamp(first - second, -36., 36.) / 20.);
                    if (first > silenceDb && original > silenceDb) {
                        auto trim = std::pow(10., std::clamp(original - first, -36., 36.) / 20.);
                        for (auto *bank : {&p->before, &p->after})
                            for (auto &lane : *bank)
                                for (auto &x : lane) x *= trim;
                    }
                }
            }
            return p;
        });
    }
    std::shared_ptr<XiaoGuoQiChuanJieHost> host, configuring;
    std::future<void> settingsJob;
    bool settingsDirty = false;
    void finishSettings() {
        if (!settingsJob.valid()) return;
        auto previous = std::exchange(configuring, {});
        if (previous == host)
            settingsJob.get();
        else {
            try {
                settingsJob.get();
            } catch (const std::exception &) {
            }
        }
    }
    bool playing = false, watchEditor = false, learning = false;
    var lastParams;
    String nativeState;
    int hostChannels = 2;
    int nativeIndex = -1;
    std::atomic<bool> stopping{false};
    std::future<Audio> audioJob;
    std::future<BaoHeTianMiDianReading> baoHeTianMiDianJob;
    BaoHeTianMiDianReading reading;
    File file(String n) const {
        return ctx.settings.home.getChildFile("chains").getChildFile(safeName(n) + ".json");
    }
    const Track *track() const {
        int i = tracks.getSelectedId() - 1;
        return juce::isPositiveAndBelow(i, (int)ctx.review.tracks.size()) ? &ctx.review.tracks[i] : nullptr;
    }
    var item(String key, int i) const {
        auto a = chain.getProperty(key, {});
        return juce::isPositiveAndBelow(i, a.size()) ? a[i] : var{};
    }
    var slot() const { return item("plugins", slots.getSelectedId() - 1); }
    var arrayEntry(String key, int i) {
        auto a = chain.getProperty(key, {});
        if (!a.isArray()) {
            a = juce::Array<var>{};
            put(chain, key, a);
        }
        auto *arr = chain.getProperty(key, {}).getArray();
        while (arr->size() <= i)
            arr->add(object());
        return (*arr)[i];
    }
    double trackDuration() const {
        auto *t = track();
        return t && (double)t->data["rate"] > 0
                   ? std::max(.001, (double)t->data["samples"] / (double)t->data["rate"])
                   : .001;
    }
    void locateSection(double at) {
        sectionStart = std::clamp(at, 0., std::max(0., trackDuration() - span.getValue()));
        repaint(waveBox);
    }
    void prepareSection() {
        if (!track() || audioJob.valid())
            return;
        inform("Preparing the listening section…"_js);
        listeningId = editingTrack;
        audioJob = std::async(std::launch::async, [s = ctx.session, r = ctx.review, t = *track(), p = ctx.settings,
                                                   seconds = span.getValue(), start = sectionStart] {
            return xiaoGuoQiChuanJieListeningSection(s, r, t, p, 48000, seconds, start);
        });
    }
    void filterCatalogue() {
        available.clear(silent);
        auto words = StringArray::fromTokens(search.getText().trim(), " ", "");
        words.removeEmptyStrings();
        for (int i = 0; i < (int)catalogue.size(); ++i) {
            auto e = catalogue[i];
            auto text = e["name"].toString() + " " + e["maker"].toString() + " " + e["category"].toString();
            if (std::all_of(words.begin(), words.end(), [&](auto &w) { return text.containsIgnoreCase(w); }))
                available.addItem(e["name"].toString(), i + 1);
        }
        available.setSelectedItemIndex(0, silent);
        add.setEnabled(available.getSelectedId() > 0 && chain["plugins"].size() < 4);
    }
    void refreshLibrary() {
        auto n = library.getText();
        library.clear(silent);
        library.addItem("None", 1);
        library.addItemList(xiaoGuoQiChuanJieNames(ctx.settings), 2);
        library.setText(n, silent);
    }
    template <class F> void action(F f) {
        try {
            f();
        } catch (const std::exception &e) {
            localPlayer.stop();
            host.reset();
            playing = watchEditor = false;
            play.setButtonText("Play section");
            inform(String::fromUTF8(e.what()));
        }
    }
    void markName() {
        if (name.getText().trim().isNotEmpty() && name.getText() != chain["name"].toString())
            set("name", name.getText().trim());
    }
    void capture() {
        if (host && watchEditor) {
            finishSettings();
            auto v = host->state();
            auto changed = juce::JSON::toString(v["plugins"], true);
            if (changed == nativeState)
                return;
            nativeState = std::move(changed);
            int index = nativeIndex>=0?0:slots.getSelectedId()-1;
            if (learning && index >= 0 && index < v["plugins"].size()) {
                auto vs = v["plugins"][index]["values"];
                if (auto *obj = vs.getDynamicObject())
                    for (auto &p : obj->getProperties())
                        if (lastParams.getProperty(p.name, {}) != p.value) {
                            auto n = parameterIds.indexOf(p.name.toString());
                            if (n < 0)
                                continue;
                            param.setSelectedId(n + 1, silent);
                            learning = false;
                            amount.setValue((double)p.value, silent);
                            auto m = arrayEntry("macros", macro.getSelectedId() - 1);
                            put(m, "value", p.value);
                            put(chain, "macro" + String(macro.getSelectedId()), p.value);
                            assign.onClick();
                            inform("Mapped " + param.getText());
                            break;
                        }
            }
            if(nativeIndex>=0)chain["plugins"].getArray()->set(nativeIndex,v["plugins"][0]);
            else put(chain, "plugins", v["plugins"]);
            record();
            if(nativeIndex>=0 && playing)prepareBanks();
        }
    }
    void shutdown() {
        localPlayer.stop();localBuffers.reset();++localRevision;
        if (host)
            action([&] { capture(); });
        host.reset();
        settingsDirty=false;
        nativeIndex=-1;
        playing = watchEditor = learning = false;
        play.setButtonText("Play section");
    }
    var listeningChain(bool trim = true) const {
        auto v = chain.clone();
        put(v, "listenBefore", before.getToggleState());
        put(v, "listenMatch", yinLiangPiPei.getToggleState());
        put(v, "monitorDb", monitor.getValue());
        put(v, "resolution", 3 << (resolution.getSelectedId() - 1));
        if (trim) put(v, "referenceTrim", xiaoGuoQiChuanJieInputTrim(*listeningInput, chain));
        return v;
    }
    void ensureHost() {
        if (!host) {
            auto *t = track();
            hostChannels = !listeningInput->empty()            ? (int)listeningInput->size()
                           : !t                               ? 2
                           : t->parent.isNotEmpty()           ? (t->stereoCopy ? 2 : 1)
                           : t->plan.hasProperty("joinTrack") ? 2
                           : enabled(t->plan["mono"])         ? 1
                                                              : (int)t->data["channels"];
            hostChannels = std::clamp(hostChannels, 1, 2);
            auto layout=listeningChain();nativeIndex=-1;
            if(hasBaoHeQi(chain)){
                nativeIndex=slots.getSelectedId()-1;
                if(nativeIndex<0 || slot()["builtin"].toString()=="baoHeQi")throw std::runtime_error("Select a VST3 slot");
                layout=xiaoGuoQiChuanJieDefaults();put(layout,"plugins",juce::Array<var>{slot()});put(layout,"enabled",true);
            }
            host = std::make_shared<XiaoGuoQiChuanJieHost>(layout, 48000, hostChannels, nativeIndex<0);
        }
    }
    void updateHost() {
        if(playing && hasBaoHeQi(chain)){prepareBanks();return;}
        if (!host || nativeIndex >= 0) return;
        settingsDirty = true;
        if (settingsJob.valid()) return;
        settingsDirty = false;
        configuring = host;
        settingsJob = std::async(std::launch::async, [target = host, settings = listeningChain(false),
                                                      input = listeningInput]() mutable {
            put(settings, "referenceTrim", xiaoGuoQiChuanJieInputTrim(*input, settings));
            target->configure(settings);
        });
    }
    void record() {
        if (editingTrack.isNotEmpty())
            write(editingTrack, "xiaoGuoQiChuanJie", chain.clone());
    }
    void edited() {
        put(chain, "enabled", chain["plugins"].size() > 0);
        record();
        updateHost();
        repaint();
    }
    void set(String key, var v) {
        put(chain, key, v);
        edited();
    }
    void selectTrack() {
        shutdown();
        listeningInput = std::make_shared<Audio>();
        if (!track())
            return;
        editingTrack = track()->name;
        auto &peaks = track()->data["waveMax"];
        int count = peaks.size(),
            window = std::clamp((int)std::round(span.getValue() * count / trackDuration()), 1, std::max(1, count));
        int first = 0;
        double energy = 0, best = -1;
        for (int i = 0; i < count; ++i) {
            energy += std::pow((double)peaks[i], 2);
            if (i >= window)
                energy -= std::pow((double)peaks[i - window], 2);
            if (i + 1 >= window && energy > best) {
                best = energy;
                first = i + 1 - window;
            }
        }
        locateSection(first * trackDuration() / std::max(1, count));
        chain = value(track()->plan["xiaoGuoQiChuanJie"]).clone();
        if (!chain.isObject())
            chain = xiaoGuoQiChuanJieDefaults();
        auto own = draft.getProperty(track()->name, {})["xiaoGuoQiChuanJie"];
        if (own.hasProperty("preset"))
            chain = readXiaoGuoQiChuanJie(ctx.settings, own["preset"].toString());
        overlayProperties(chain, own);
        syncControls();
    }
    void refreshTarget() {
        bool loss = baoHeTianMiDianMode.getSelectedId() == 2;
        baoHeTianMiDianTarget.setTextValueSuffix(loss ? " dB" : " %");
        baoHeTianMiDianTarget.setValue(chain.getProperty(loss ? "baoHeTianMiDianLoss" : "baoHeTianMiDianThd", loss ? 1.2 : 1.5), silent);
    }
    void syncControls() {
        library.setText(chain.getProperty("preset", "None").toString(), silent);
        name.setText(chain["name"].toString(), false);
        drive.setValue(chain["gainIn"], silent);
        mix.setValue(chain["mix"], silent);
        tail.setValue(chain["tail"], silent);
        baoHeTianMiDianMode.setSelectedId(chain["baoHeTianMiDianMode"].toString() == "Peak reduction" ? 2 : 1, silent);
        refreshTarget();
        inputMode.setText(chain.getProperty("inputMode", "Track level").toString(), silent);
        inputDb.setValue(chain.getProperty("inputDb", -18.), silent);
        autoBaoHeTianMiDian.setToggleState(chain["autoBaoHeTianMiDian"], silent);
        reading = {};
        useBaoHeTianMiDian.setEnabled(false);
        rebuildSlots(1);
        showMacro();
        repaint();
    }
    void saveLibrary(bool moving) {
        action([&] {
            capture();
            auto previous = library.getText();
            auto n = name.getText().trim();
            auto saved = chain.clone();
            put(saved, "name", n);
            saved.getDynamicObject()->removeProperty("preset");
            if (moving && (previous == "None" || !file(previous).existsAsFile() || file(n).exists()))
                throw std::runtime_error("Choose an existing chain and an unused name");
            if (file(n).exists() && n != previous)
                throw std::runtime_error("A library chain already uses that name");
            if (!storeXiaoGuoQiChuanJie(ctx.settings, n, saved))
                throw std::runtime_error("Choose a writable chain name");
            if (moving && previous != n && !file(previous).deleteFile())
                inform("The previous library name remains");
            refreshLibrary();
            library.setText(n, silent);
            put(chain, "preset", n);
            resolveChains(draft, ctx.settings);
            auto ref = object();
            put(ref, "preset", n);
            write(editingTrack, "xiaoGuoQiChuanJie", ref);
            updateHost();
            inform("Saved " + n + " in the chain library");
        });
    }
    void rebuildSlots(int select) {
        slots.clear(silent);
        around.clear(silent);
        around.addItem("Whole chain", 1);
        for (int i = 0; i < chain["plugins"].size(); ++i) {
            auto n = String(i + 1) + "   " + chain["plugins"][i]["name"].toString();
            slots.addItem(n, i + 1);
            around.addItem(n, i + 2);
        }
        slots.setSelectedId(std::min(select, slots.getNumItems()), silent);
        slots.setTextWhenNothingSelected("Empty chain");
        showSlot();
        showBand();
    }
    void reorder(int index) {
        rebuildSlots(index);
        edited();
    }
    void move(int d) {
        int i = slots.getSelectedId() - 1, j = i + d;
        auto *arr = chain["plugins"].getArray();
        if (!arr || !juce::isPositiveAndBelow(j, arr->size()))
            return;
        shutdown();
        chain["plugins"].getArray()->move(i, j);
        for (int m = 0; m < chain["macros"].size(); ++m)
            for (int k = 0; k < chain["macros"][m]["maps"].size(); ++k) {
                auto v = chain["macros"][m]["maps"][k];
                int s = v["slot"];
                if (s == i || s == j)
                    put(v, "slot", s == i ? j : i);
            }
        for (int b = 0; b < chain["bands"].size(); ++b) {
            auto v = chain["bands"][b];
            int s = v.getProperty("slot", -1);
            if (s == i || s == j)
                put(v, "slot", s == i ? j : i);
        }
        reorder(j + 1);
    }
    void showSlot() {
        auto e = slot();
        bool has = e.isObject();
        for (juce::Component *c :
             std::initializer_list<juce::Component *>{&editor, &skip, &os, &remove, &up, &down})
            c->setEnabled(has);
        add.setEnabled(available.getSelectedId() > 0 && chain["plugins"].size() < 4);
        os.setSelectedId((int)e["os"] == 4 ? 3 : (int)e["os"] == 2 ? 2 : 1, silent);
        skip.setToggleState(e["bypass"], silent);
        bool native=has && e["builtin"].toString()!="baoHeQi";
        editor.setEnabled(native);learn.setEnabled(native);
        if(e["builtin"].toString()=="baoHeQi"){
            auto v=bank();
            satDrive.setValue(v["drive"],silent);satTone.setValue(v["tone"],silent);
            satMix.setValue(v["mix"],silent);satOut.setValue(v["output"],silent);
            character.setText(v["character"].toString(),silent);
            bankA.setToggleState(e["bank"].toString()=="A",silent);
            bankB.setToggleState(e["bank"].toString()=="B",silent);
        }
        resized();repaint();
        param.clear(silent);
        parameterIds.clear();
        for (int i = 0; i < e["parameters"].size(); ++i) {
            auto p = e["parameters"][i];
            param.addItem(p["name"].toString(), i + 1);
            parameterIds.add(p["id"].toString());
        }
        for (auto p : {"$mix", "$gain", "$bypass"}) {
            parameterIds.add(p);
            param.addItem(String(p).substring(1), parameterIds.size());
        }
        param.setSelectedId(1, silent);
        if (param.onChange)
            param.onChange();
    }
    void showBand() {
        auto b = item("bands", band.getSelectedId() - 1);
        freq.setValue(b.getProperty("hz", 1600.), silent);
        q.setValue(b.getProperty("q", 1.), silent);
        boost.setValue(chain.getProperty("bandDb" + String(band.getSelectedId()), b["db"]), silent);
        bandMatch.setToggleState(b.getProperty("match", true), silent);
        around.setSelectedId(2 + (int)b.getProperty("slot", -1), silent);
    }
    void bandEdit() {
        auto b = arrayEntry("bands", band.getSelectedId() - 1);
        put(b, "hz", freq.getValue());
        put(b, "q", q.getValue());
        chain.getDynamicObject()->removeProperty("bandDb" + String(band.getSelectedId()));
        put(b, "db", boost.getValue());
        put(b, "match", bandMatch.getToggleState());
        put(b, "slot", around.getSelectedId() - 2);
        edited();
    }
    void showMacro() {
        auto m = item("macros", macro.getSelectedId() - 1);
        amount.setRange(0, 1, macro.getSelectedId() > 4 ? 1 : .01);
        amount.setValue(chain.getProperty("macro" + String(macro.getSelectedId()), m["value"]), silent);
        clear.setButtonText("Clear mappings (" + String(m["maps"].size()) + ")");
    }
    bool apply() override {
        try {
            capture();
            return EditorPanel::apply();
        } catch (const std::exception &e) {
            inform(String::fromUTF8(e.what()));
            return false;
        }
    }
    void timerCallback() override {
        if (audioJob.valid() && audioJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            action([&] {
                listeningInput = std::make_shared<Audio>(audioJob.get());
                if (listeningId != editingTrack) {
                    listeningInput = std::make_shared<Audio>();
                    return;
                }
                if (host && !listeningInput->empty() && hostChannels != (int)listeningInput->size())
                    shutdown();
                if(hasBaoHeQi(chain)){
                    playing=true;play.setButtonText("Stop");prepareBanks();return;
                }
                ensureHost();
                updateHost();
                if (!host)
                    return;
                finishSettings();
                host->listen(*listeningInput);
                playing = true;
                play.setButtonText("Stop");
                inform("Real-time listening");
            });
        if(localJob.valid() && localJob.wait_for(std::chrono::seconds(0))==std::future_status::ready)
            action([&]{
                auto pair=localJob.get();if(!playing || !track())return;
                if(preparingRevision!=localRevision){prepareBanks();return;}
                if(!localPlayer.playing())localPlayer.select(ctx.session.trackRoot.getChildFile(track()->sourceName()));
                localBuffers=pair;localPlayer.install(pair,slot()["bank"].toString()=="B",true,true);
                localPlayer.setGain(monitor.getValue());
                if(!localPlayer.playing()){auto ok=localPlayer.toggle();if(ok.failed())inform(ok.getErrorMessage());}
            });
        if (baoHeTianMiDianJob.valid() && baoHeTianMiDianJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            action([&] {
                auto measured = baoHeTianMiDianJob.get();
                if (editingTrack != measuredId)
                    return;
                reading = std::move(measured);
                if (reading.available && autoBaoHeTianMiDian.getToggleState())
                    drive.setValue(reading.proposal);
                useBaoHeTianMiDian.setEnabled(reading.available);
                useBaoHeTianMiDian.setButtonText("Apply " + String(reading.proposal, 1) + " dB");
                inform(reading.kind);
                repaint();
            });
        if (settingsJob.valid()) {
            if (settingsJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            action([&] { finishSettings(); });
            if (settingsDirty) {
                updateHost();
                return;
            }
        }
        if (watchEditor)
            action([&] { capture(); });
        if (playing && (localBuffers || host))
            action([&] {
                auto meter = localBuffers?localMeters():host->health();
                meters = meter;
                auto samples = meter["outputSpectrum"];
                if ((int)bars.size() != samples.size()) {
                    bars.assign(samples.size(), silenceDb);
                    peaks = bars;
                }
                for (int i = 0; i < samples.size(); ++i) {
                    bars[i] = std::max((double)samples[i], bars[i] - 3 * fall.getSelectedId());
                    peaks[i] = hold.getToggleState() ? std::max(bars[i], peaks[i] - .25) : bars[i];
                }
                repaint(vuBox);
                repaint(graph);
                auto warning = meter["silent"].toString() + meter["restore"].toString();
                inform(warning.isNotEmpty() ? warning
                                            : "IN " + String((double)meter["rmsIn"], 1) + "   OUT " +
                                                  String((double)meter["rmsOut"], 1) + " dBFS" +
                                                  (localBuffers?String{}:"     "+meter["latency"].toString()+" samples"));
            });
    }
};
} // namespace
std::unique_ptr<EditorPanel> makeXiaoGuoQiChuanJieEditor(EditorContext c, Page p) {
    if (p == Page::plugins)
        return std::make_unique<Plugins>(std::move(c));
    return std::make_unique<Chains>(std::move(c));
}
} // namespace qianzou::ui
