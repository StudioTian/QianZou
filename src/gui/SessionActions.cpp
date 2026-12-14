#include "Workbench.h"

namespace qianzou::ui {
namespace {
class NameDialog final : public juce::AlertWindow {
  public:
    NameDialog(const Session &session, bool rename, String suggestion, juce::Component *parent)
        : AlertWindow(displayText(rename ? "Rename…"_js : "New alternative…"_js),
                      rename ? suggestion.isNotEmpty() ? displayMessage("Suggested name: {0}", {suggestion})
                                                       : TRANS("No title found in the notes, WAVs, reference mix or package.")
                             : session.title(true), juce::MessageBoxIconType::NoIcon, parent) {
        addTextEditor("name", rename ? (session.alias.isEmpty() ? session.source.getFileName() : session.alias) : String{},
                      displayText(rename ? "Session name" : "Alternative name"));
        if (suggestion.isNotEmpty()) {
            use.setSize(75, 26);
            use.onClick = [this, suggestion] { getTextEditor("name")->setText(suggestion); };
            addCustomComponent(&use);
        }
        addButton(displayText(rename ? "Rename" : "Create"), 1, juce::KeyPress(juce::KeyPress::returnKey));
        if (rename && session.alias.isNotEmpty()) addButton(TRANS("Back to the original name"), 2);
        addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    }
    ~NameDialog() override { if (getNumCustomComponents()) removeCustomComponent(0); }
  private:
    juce::TextButton use{TRANS("Use")};
};
}
bool Workbench::readyForSessionChange() {
    if (busy() || exporting.valid()) return false;
    if (editor && editor->panel->dirty()) {
        editor->toFront(true);
        editor->closeButtonPressed();
        return false;
    }
    saves.flush();
    if (hasSession() && opened.state.isObject() && !saveState(stateFile(settings, opened.session), opened.state)) {
        message = "Could not save session state";
        repaint(statusBox);
        return false;
    }
    return true;
}
void Workbench::manageSession(Session session, SessionAction action, int index) {
    if (!readyForSessionChange()) return;
    auto self = SafePointer<Workbench>(this);
    if (action == SessionAction::rename || action == SessionAction::create) {
        bool rename = action == SessionAction::rename;
        auto *dialog = new NameDialog(session, rename, rename ? suggestSessionName(settings, session) : String{}, this);
        dialog->enterModalState(true, juce::ModalCallbackFunction::create(
            [self, dialog, session, action, index](int result) {
                if (self && result) self->applySessionAction(session, action, index,
                    result == 2 ? String{} : dialog->getTextEditorContents("name"));
            }), true);
    } else if (action == SessionAction::remove) {
        juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::WarningIcon, TRANS("Remove from QianZou…"_js),
            displayMessage("Remove decisions, measurements and extracted audio for {0}? A backup of the decisions will be saved.", {session.title(true)}),
            TRANS("Remove"), TRANS("Cancel"), this, juce::ModalCallbackFunction::create([self, session, action](int result) {
                if (self && result) self->applySessionAction(session, action, 0);
            }));
    } else applySessionAction(session, action, index);
}
void Workbench::applySessionAction(const Session &session, SessionAction action, int index, String name) {
    if (!readyForSessionChange()) return;
    auto result = juce::Result::ok();
    bool current = opened.session.source == session.source;
    bool visibility = action == SessionAction::hide || action == SessionAction::restore;
    if (current && !visibility) editor.reset();
    switch (action) {
        case SessionAction::rename: result = renameSession(settings, session, name); break;
        case SessionAction::select: result = selectAlternative(settings, session, index); break;
        case SessionAction::create: result = newAlternative(settings, session, name); break;
        case SessionAction::restart: result = restartAlternative(settings, session); break;
        case SessionAction::hide:
        case SessionAction::restore: result = hideSession(settings, session, action == SessionAction::hide); break;
        case SessionAction::remove: {
            if (current) {
                currentPlan = ++revision;
                replanPending = false;
                selectTrack({});
                if (planning.valid()) planning.wait();
                if (stripCounts.valid()) stripCounts.wait();
                if (audition.valid()) audition.wait();
            }
            juce::int64 freed;
            File backup;
            result = removeSession(settings, session, freed, backup);
            if (result.wasOk()) {
                if (current) {
                    if (aiWindow) delete aiWindow.getComponent();
                    aiHistory.clear();
                    warningsWindow.reset();
                    opened = {};
                    lastOutput = File{};
                    analysed = false;
                }
                for (auto &item : library) if (item.source == session.source) item.musicalAnalysis = var{};
                if (settings.lastSession == session.source) { settings.lastSession = File{}; saveSettings(); }
                message = displayMessage("Freed {0}", {File::descriptionOfSizeInBytes(freed)});
                if (backup != File{}) message += " · "_js + displayMessage("Backup: {0}", {backup.getFullPathName()});
                rebuild(selectedName);
            }
            break;
        }
    }
    if (result.failed()) {
        message = result.getErrorMessage();
        repaint(statusBox);
    } else if (current && !visibility && action != SessionAction::remove) open(session.source, analysed);
    else if (action != SessionAction::remove) showPicker();
}
void Workbench::portableSession(bool saveFile) {
    if (!readyForSessionChange() || (saveFile && !hasSession())) return;
    auto initial = saveFile ? File::getSpecialLocation(File::userDocumentsDirectory)
                                    .getChildFile(renderTitle(opened.session) + ".qianzou") : File{};
    chooser = std::make_unique<juce::FileChooser>(displayText(saveFile ? "Save session…"_js : "Open session…"_js),
                                                  initial, "*.qianzou");
    using Browser = juce::FileBrowserComponent;
    auto mode = saveFile ? Browser::saveMode | Browser::warnAboutOverwriting : Browser::openMode;
    chooser->launchAsync(mode | Browser::canSelectFiles, [self = SafePointer<Workbench>(this), saveFile](auto &fc) {
        auto file = fc.getResult();
        if (!self || file == File{} || !self->readyForSessionChange()) return;
        if (saveFile && !file.hasFileExtension("qianzou")) {
            file = file.getSiblingFile(file.getFileName() + ".qianzou");
            if (file.exists()) {
                self->message = displayMessage("Select {0} in Save session to replace it.", {file.getFileName()});
                self->repaint();
                return;
            }
        }
        File root, source;
        auto result = saveFile ? savePortableSession(file, self->settings, self->opened.session)
                               : openPortableSession(file, self->settings, root, source);
        if (result.failed()) self->message = result.getErrorMessage();
        else if (saveFile) self->message = displayMessage("Saved {0}", {file.getFileName()});
        else {
            self->editor.reset();
            self->settings.library = root;
            self->saveSettings();
            self->startScan(false);
            self->reopen = source;
        }
        self->repaint();
    });
}
}
