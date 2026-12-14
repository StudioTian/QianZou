#include "Workbench.h"
#include "Version.h"
#include "core/Platform.h"
#include "AiPanel.h"
#include <functional>
#include <set>

namespace qianzou::ui {
using Safe = juce::Component::SafePointer<Workbench>;
void Workbench::libraryMenu() {
    juce::PopupMenu menu;
    Safe self(this);
    menu.addItem("Open library…"_js, [self] {
        if (self) self->chooseLibrary();
    });
    menu.addItem("Rescan", settings.library != File{}, false, [self] {
        if (self) self->startScan(false);
    });
    menu.addSeparator();
    menu.addItem(TRANS("Open session…"_js), [self] { if (self) self->portableSession(false); });
    menu.addItem(TRANS("Save session…"_js), hasSession(), false, [self] { if (self) self->portableSession(true); });
    juce::PopupMenu restore;
    auto source = opened.session.source;
    for (auto &t : opened.result.tracks)
        if (t.hidden || t.removed)
            restore.addItem(t.name, [self, source, name = t.name] {
                if (self && self->opened.session.source == source)
                    self->save(name, {{"hidden", false}, {"removed", false}});
            });
    if (restore.getNumItems()) menu.addSubMenu("Restore tracks", restore);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&libraryButton));
}
void Workbench::setTheme(const String &name) {
    settings.theme = name;
    style.apply(name);
    getTopLevelComponent()->sendLookAndFeelChange();
    files.applyColourToAllText(style.ink);
    if (warningsWindow) warningsWindow->sendLookAndFeelChange();
    if (editor) {editor->sendLookAndFeelChange();editor->repaint();}
    saveSettings();
    refresh();
}
void Workbench::settingsMenu() {
    juce::PopupMenu menu, themes;
    Safe self(this);
    for (String name : {"Ink", "Cream", "Air", "Graphite"})
        themes.addItem(name, true, settings.theme == name, [self, name] {
            if (self) self->setTheme(name);
        });
    menu.addItem("Installed plugins…"_js,[self]{if(self)self->showEditor(Page::plugins);});
    menu.addSubMenu(TRANS("Theme"), themes);
    juce::PopupMenu assistant;
    assistant.addItem(TRANS("AI settings"),[self]{if(self)self->showAi(ai::Task::command,true);});
    if(ai::preferences(settings).enabled && analysed){
        assistant.addItem(TRANS("AI command"),[self]{if(self)self->showAi(ai::Task::command,false);});
        assistant.addItem(TRANS("Session summary"),[self]{if(self)self->showAi(ai::Task::summary,false);});
        assistant.addItem(TRANS("Request missing files email"),[self]{if(self)self->showAi(ai::Task::email,false);});
        assistant.addItem(TRANS("Undo AI changes"),!aiHistory.empty(),false,[self]{if(self)self->undoAi();});
    }
    menu.addSubMenu("AI",assistant);
    if(analysed) menu.addItem(TRANS("Session bleed reduction"),true,opened.state["sessionOptions"]["quLouYin"],[self] {
        if(!self) return;
        auto next=self->opened.state.clone(), opts=next["sessionOptions"].clone();
        if(!opts.getDynamicObject()) opts=object();
        put(opts,"quLouYin",!static_cast<bool>(opts["quLouYin"]));put(next,"sessionOptions",opts);
        self->commitDraft(self->opened.state,next);
    });
    juce::PopupMenu languages,colours,about;
    for(auto [id,label]:{std::pair{"en","English"},{"es","Español"},{"zh-Hant","繁體中文"},{"auto","System"}})
        languages.addItem(String(id) == "auto" ? TRANS("System") : String::fromUTF8(label),true,settings.language==id,[self,id]{
            if(self){self->settings.language=id;self->saveSettings();self->message=TRANS("Language changes after restart.");self->repaint();}
        });
    menu.addSubMenu(TRANS("Language"),languages);
    StringArray families;for(auto& t:types())families.addIfNotAlreadyThere(t.family);
    for(auto f:families)colours.addItem(f,[self,f]{if(self)self->editFamilyColour(f);});
    menu.addSubMenu(TRANS("Instrument colors")+"…"_js,colours);
    auto model=Yamnet::installed(settings);
    juce::PopupMenu sound;sound.addItem(1,displayText(model->status),false);
    menu.addSubMenu(TRANS("Sound classification"),sound);
    about.addItem(1,activeLanguage()=="zh-Hant" ? "前奏 · "_js + releaseTitle : String(releaseTitle),false);
    about.addItem(2, "Copyright (C) 2026 StudioTian · AGPL-3.0-or-later"_js, false);
    about.addItem("https://github.com/StudioTian/QianZou", [] {
        juce::URL("https://github.com/StudioTian/QianZou").launchInDefaultBrowser();
    });
    if(!model->layers.empty())
        about.addItem(TRANS("Licence notices"),[self]{
            if(!self)return;
            auto text=std::make_unique<juce::TextEditor>();text->setMultiLine(true);text->setReadOnly(true);
            text->setText(modelNotice(),false);text->setSize(660,440);
            juce::DialogWindow::LaunchOptions dlg;dlg.dialogTitle=TRANS("Licence notices");dlg.dialogBackgroundColour=self->style.bg;
            dlg.content.setOwned(text.release());dlg.componentToCentreAround=self.getComponent();dlg.launchAsync();
        });
    menu.addSubMenu(TRANS("About"),about);
    juce::PopupMenu pan;
    for (double db : {-3., 0., -4.5, -6.})
        pan.addItem(String(db, 1) + " dB" + (db == -3 ? " · Equal power"_js : String{}), true,
                    settings.panLaw == db, [self, db] {
                        if (self) {
                            self->settings.panLaw = db;
                            self->saveSettings();
                        }
                    });
    menu.addSubMenu("Pan law", pan);
    menu.addItem("Choose LAME encoder…"_js, [self] {
        if (!self)
            return;
        self->chooser = std::make_unique<juce::FileChooser>(displayText("Choose LAME encoder"), self->settings.lame, executableName("lame"));
        self->chooser->launchAsync(
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [self](auto &fc) {
                if (self && fc.getResult().existsAsFile()) {
                    self->settings.lame = fc.getResult();
                    self->saveSettings();
                }
            });
    });
    menu.addSubMenu("Table columns", table.columnMenu());
    menu.addItem("Summary above the table", true, settings.summary, [self] {
        if (self) {
            self->settings.summary = !self->settings.summary;
            self->saveSettings();
            self->refresh();
        }
    });
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&settingsButton));
}
void Workbench::editFamilyColour(String family) {
    auto* prompt=new juce::AlertWindow(TRANS("Instrument colors"),displayText(family)+" · "_js+TRANS("Enter a six-digit RGB colour."),
        juce::MessageBoxIconType::NoIcon,this);
    prompt->addTextEditor("rgb",style.family(family).toDisplayString(false),TRANS("Colour"));
    prompt->addButton(TRANS("Save"),1);prompt->addButton(TRANS("Use theme default"),2);prompt->addButton(TRANS("Cancel"),0);
    prompt->enterModalState(true,juce::ModalCallbackFunction::create([self=Safe(this),family,
        dialog=juce::Component::SafePointer<juce::AlertWindow>(prompt)](int result){
        if(!self||!dialog||!result)return;
        auto colour=dialog->getTextEditorContents("rgb").trim().trimCharactersAtStart("#").toLowerCase();
        if(result==2)self->settings.familyColours.erase(family);
        else if(colour.length()==6 && colour.containsOnly("abcdef0123456789"))self->settings.familyColours[family]=colour;
        else {self->message=TRANS("Enter a six-digit RGB colour.");self->repaint();return;}
        self->style.familyColours=self->settings.familyColours;self->saveSettings();
        self->getTopLevelComponent()->repaint();if(self->editor)self->editor->repaint();
    }),true);
}
bool Workbench::undoAi(){
    return aiHistory.undo([this](const var& base,const var& edit){return commitDraft(base,edit);});
}
void Workbench::showAi(ai::Task task,bool settingsPage,String selected){
    if(!settingsPage && (!analysed || !ai::preferences(settings).enabled))return;
    if(aiWindow)delete aiWindow.getComponent();
    auto context=editorContext();if(selected.isNotEmpty())context.selected=selected;
    auto id=opened.session.source;Safe self(this);AiServices services;
    services.available=[self,id]{return self && self->opened.session.source==id;};
    services.commit=[self,id](const var& original,const var& proposed){
        if(!self || self->opened.session.source!=id || !ai::preferences(self->settings).enabled)return false;
        auto before=self->opened.state.clone();
        if(!self->commitDraft(original,proposed))return false;
        self->aiHistory.record(before,self->opened.state);return true;
    };
    auto content=std::make_unique<AiPanel>(std::move(context),task,settingsPage,std::move(services));
    content->setSize(820,620);juce::DialogWindow::LaunchOptions dialog;
    dialog.dialogTitle=settingsPage?TRANS("AI settings"):String("QianZou AI");
    dialog.dialogBackgroundColour=style.bg;dialog.componentToCentreAround=this;
    dialog.content.setOwned(content.release());aiWindow=dialog.launchAsync();
}
bool Workbench::save(const String &name, std::initializer_list<std::pair<juce::Identifier, var>> changes,
                     const String &partner) {
    if (!analysed || busy() || !track(name)) return false;
    auto before = opened.state;
    return finishEdit(saveDecisions({}, opened.state, name, changes, partner), before);
}
bool Workbench::finishEdit(bool ok, const var &before) {
    if (!ok) return false;
    reflectReview(opened.result, before, opened.state);
    saves.submit(stateFile(settings, opened.session), opened.state);
    table.rebuild(hideInactive, selectedName);
    if (warningsWindow) warningsWindow->content->update(opened.result);
    requestPlan();
    return true;
}
void Workbench::changeSwitch(const String &name, Column id, bool on) {
    auto *t = track(name);
    if (!t || busy()) return;
    if (id == hunYinQi) {
        save(name, {{"hunYinQi", on}});
        return;
    }
    auto before = opened.state;
    finishEdit(saveInclusion({}, opened.state, *t, on), before);
}
void Workbench::toggleWarning(const WarningRow &row, bool on) {
    auto *t = track(row.track);
    if (!t || busy() || !row.warning.selectable) return;
    auto before = opened.state;
    finishEdit(saveWarning({}, opened.state, *t, row.warning, on), before);
}
void Workbench::trackMenu(const String &name) {
    if(busy())return;
    makeTrackMenu(name).showMenuAsync(juce::PopupMenu::Options().withMousePosition());
}
juce::PopupMenu Workbench::makeTrackMenu(const String& name){
    Safe self(this);
    juce::PopupMenu menu;
    auto source = opened.session.source;
    if(auto* row=track(name);row && row->parent.isEmpty()){
        if(ai::preferences(settings).enabled){
            menu.addItem(TRANS("Ask AI about this track"),[self,name]{if(self)self->showAi(ai::Task::track,false,name);});
            if(ai::pairCandidate(*row,opened.result).isNotEmpty())menu.addItem(TRANS("Ask AI about this pair"),[self,name]{if(self)self->showAi(ai::Task::pair,false,name);});
        }
        auto choose=[self,source,name](String type,String version){
            if(self && self->opened.session.source==source && self->track(name))
                self->changeType(name, findType(type), version);
        };
        auto current=types()[row->classification.type].name,version=row->classification.version;
        auto heard=row->data["heard"];
        if(warningOf(*row,"Type") || warningOf(*row,"Sample?") || row->heardVersion.isNotEmpty())
            menu.addItem(TRANS("Keep it as")+" "+displayText(row->classification.label()),[=]{choose(current,version);});
        if(auto proposed=row->heardVersion;proposed.isNotEmpty())
            menu.addItem(TRANS("Change to")+" "+displayText(current+" · "_js+proposed),[=]{choose(current,proposed);});
        if(warningOf(*row,"Sample?"))menu.addItem(TRANS("Make it Sample"),[=]{choose(current,"Sample");});
        if(heard.size()){
            menu.addSectionHeader(TRANS("Heard"));
            for(int i=0;i<heard.size();++i){
                String type=heard[i]["type"].toString();
                auto label=displayText(type)+"   "+String(juce::roundToInt(100.*(double)heard[i]["score"]))+"%";
                if(i==0 && warningOf(*row,"Type"))label=TRANS("Change to")+" "+label;
                menu.addItem(label,[=]{choose(type,type==current?version:String{});});
            }
            menu.addSeparator();
        }
    }
    juce::PopupMenu restore;
    for(auto& t:opened.result.tracks)if(t.removed)restore.addItem(t.copyTag.isEmpty()?t.name:t.output,[self,source,id=t.name]{
        if(self&&self->opened.session.source==source)self->save(id,{{"removed",false}});
    });
    if(restore.getNumItems())menu.addSubMenu("Restore removed track",restore);
    if(!track(name))return menu;
    for(bool fxCopy:{false,true})for(bool stereo:{true,false}){
        menu.addItem(String(fxCopy?"FX ":"Duplicate ")+(stereo?"stereo":"mono"),[self,source,name,fxCopy,stereo]{
            if(!self || self->opened.session.source!=source)return;
            auto* t=self->track(name);if(!t)return;
            auto next=self->opened.state.clone();auto id=addCopy(next,self->opened.result,*t,fxCopy,stereo);
            if(self->commitDraft(self->opened.state,next))self->selectedName=id;
        });
    }
    menu.addSeparator();
    menu.addItem("Change type…"_js, [self, source, name] {
        if (self && self->opened.session.source == source)
            self->editType(name);
    });
    juce::PopupMenu mix;
    auto picked = table.pickedForMenu(name);
    const std::set<String> selection(picked.begin(), picked.end());
    for (String action : {"Only these tracks", "Add", "Remove", "The ones the program proposes"})
        mix.addItem(action, [self, source, selection, action] {
            if (!self || self->opened.session.source != source)
                return;
            auto next = copyObject(self->opened.state);
            for (auto &t : self->opened.result.tracks) {
                bool selected = selection.contains(t.name);
                if (!selected && (action == "Add" || action == "Remove"))
                    continue;
                auto entry = copyObject(next.getProperty(t.name, {}));
                if (!entry.isObject())
                    entry = object();
                if (action == "The ones the program proposes")
                    entry.getDynamicObject()->removeProperty("hunYinQi");
                else
                    put(entry, "hunYinQi", selected && action != "Remove");
                put(next, t.name, entry);
            }
            self->commitDraft(self->opened.state, next);
        });
    menu.addSubMenu("Mixer", mix);
    juce::PopupMenu xiaoGuoQiChuanJieList;auto names=xiaoGuoQiChuanJieNames(settings);names.insert(0,"None");names.insert(0,"By track type");
    for(auto choice:names)xiaoGuoQiChuanJieList.addItem(choice,[self,source,picked,choice]{
        if(!self||self->opened.session.source!=source)return;
        auto next=copyObject(self->opened.state);resolveChains(next,self->settings);
        for(auto& id:picked){auto entry=copyObject(next.getProperty(id,{}));if(!entry.isObject())entry=object();
            if(choice=="By track type")entry.getDynamicObject()->removeProperty("xiaoGuoQiChuanJie");
            else{auto use=choice=="None"?xiaoGuoQiChuanJieDefaults():object();put(use,"preset",choice);put(entry,"xiaoGuoQiChuanJie",use);}put(next,id,entry);}
        self->commitDraft(self->opened.state,next);
    });menu.addSubMenu("FX chain",xiaoGuoQiChuanJieList);
    menu.addItem("Hide track", [self, source, name] {
        if (self && self->opened.session.source == source) self->save(name, {{"hidden", true}});
    });
    menu.addItem(track(name)->parent.isEmpty()?"Remove track":"Remove this copy", [self, source, name] {
        if (self && self->opened.session.source == source) self->save(name, {{"removed", true}});
    });
    return menu;
}
juce::PopupMenu typeMenu(const Classification &current, std::function<void(int, String)> choose) {
    juce::PopupMenu menu;
    StringArray families;
    for (auto &type : types())
        families.addIfNotAlreadyThere(type.family);
    for (auto &family : families) {
        juce::PopupMenu items;
        for (int i = 0; i < (int)types().size(); ++i) {
            const auto &kind = types()[i];
            if (kind.family != family)
                continue;
            auto add = [&, i](juce::PopupMenu &sub, const String &version) {
                sub.addItem(version.isEmpty() ? kind.name : kind.name + " · "_js + version, true,
                            current.type == i && current.version == version,
                            [choose, i, version] { choose(i, version); });
            };
            if (kind.versions.isEmpty())
                add(items, {});
            else {
                juce::PopupMenu versions;
                add(versions, {});
                for (auto &v : kind.versions)
                    add(versions, v);
                items.addSubMenu(kind.name, versions);
            }
        }
        menu.addSubMenu(family, items);
    }
    return menu;
}
bool Workbench::changeType(const String &name, int type, const String &version) {
    auto *t = track(name);
    if (!t || type < 0 || busy()) return false;
    auto before = opened.state;
    setTrackType(opened.state, *t, type, version);
    return finishEdit(true, before);
}
void Workbench::editType(const String &name) {
    auto *t = track(name);
    if (!t || busy())
        return;
    Safe self(this);
    auto source = opened.session.source;
    if(t->parent.isNotEmpty()){editType(t->parent);return;}
    auto current = t->classification;
    auto menu = typeMenu(current, [self, source, name](int i, String version) {
        if (!self || self->opened.session.source != source)
            return;
        auto *t = self->track(name);
        if (!t)
            return;
        bool changed=t->classification.type!=i;
        auto kind = types()[i].name;
        if(self->changeType(name, i, version) && changed)
            self->learnWord(name, kind);
    });
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&table).withMousePosition());
}
void Workbench::learnWord(const String &name, const String &kind) {
    auto words = learnableWords(name);
    if (words.isEmpty()) return;
    auto *prompt =
        new juce::AlertWindow(displayText("Remember a word?"), displayText("Use this word to recognize " + kind + " in future sessions."),
                              juce::MessageBoxIconType::QuestionIcon, this);
    prompt->addComboBox("word", words, displayText("Word from") + " " + name);
    prompt->getComboBoxComponent("word")->setSelectedId(1, juce::dontSendNotification);
    prompt->addButton("Just this track", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    prompt->addButton("Remember word", 1, juce::KeyPress(juce::KeyPress::returnKey));
    auto safePrompt = juce::Component::SafePointer<juce::AlertWindow>(prompt);
    prompt->enterModalState(
        true, juce::ModalCallbackFunction::create([self = Safe(this), safePrompt, kind](int choice) {
            if (!self || !safePrompt || choice != 1) return;
            auto word = safePrompt->getComboBoxComponent("word")->getText().trim();
            if (word.isEmpty()) return;
            auto prefs = self->settings;
            prefs.aliases[normaliseAlias(word)] = kind;
            if (!prefs.save()) {
                self->message = "Could not save learned word";
                self->repaint();
                return;
            }
            self->settings = std::move(prefs);
            self->requestPlan();
            self->message = displayMessage("Remembered “{0}” for {1}"_js, {word, displayText(kind)});
            self->rebuild(self->selectedName);
        }),
        true);
}
void Workbench::showWarnings() {
    if (!analysed || busy()) return;
    if (!warningsWindow)
        warningsWindow = std::make_unique<WarningsWindow>(
            style,
            [self = Safe(this)](const WarningRow &w, bool on) {
                if (self) self->toggleWarning(w, on);
            },
            [self = Safe(this)](String name) {
                if (self) {
                    auto *target = self->track(name);
                    if (!target || self->busy()) return;
                    if (target->hidden && !self->save(name, {{"hidden", false}})) return;
                    self->hideInactive = false;
                    self->rebuild(name);
                    self->warningsWindow->setVisible(false);
                }
            });
    warningsWindow->content->update(opened.result);
    warningsWindow->setVisible(true);
    warningsWindow->toFront(true);
}
} // namespace qianzou::ui
