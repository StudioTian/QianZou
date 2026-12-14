#pragma once
#include "Inspector.h"
#include "SessionPanels.h"
#include "TrackTable.h"
#include "Editors.h"
#include "core/Ai.h"
#include <atomic>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <condition_variable>

namespace qianzou::ui {
class Workbench final : public juce::Component, private juce::Timer {
  public:
    Workbench(Style &, Settings);
    ~Workbench() override;
    void resized() override;
    void paint(Graphics &) override;
    void paintOverChildren(Graphics &) override;
    bool keyPressed(const juce::KeyPress &) override;

  private:
    friend class SnapshotCapture;
    friend class MixerStress;
    struct StateWriter {
        std::mutex mutex;
        std::condition_variable wake;
        std::map<String, var> pending;
        bool stopping = false, writing = false;
        std::atomic<bool> error{false};
        std::thread worker;
        StateWriter();
        ~StateWriter();
        void submit(const File &, var state);
        void flush();
    } saves;
    double planDue = 0;
    std::atomic<unsigned> currentPlan{0};
    Style &style;
    Settings settings;
    std::vector<Session> library;
    OpenedSession opened;
    OriginalPlayer player;
    std::unique_ptr<AnalysisJob> job;
    std::atomic<bool> stopping{false};
    std::future<std::vector<Session>> scan;
    std::future<OpenedSession> opening;
    bool pickAfterScan = false, hideInactive = false, analysed = false, compact = false;
    File reopen;
    String selectedName, message, xiaoGuoQiChuanJieNotice, openNotice, detailsText, summaryText;
    juce::Component surface;
    ToolButton picker, libraryButton, analyze, duiQiButton, presets, fx, hunYinQiButton, render, cuHun, settingsButton,
        overflow, play;
    juce::TextButton before{"BEFORE"}, after{"AFTER"}, yinLiangPiPei{"GAIN MATCH"};
    juce::TextButton notes{"Notes…"_js}, warningsButton, hideButton, closeSummary{"×"_js};
    struct TempoLabel final : juce::Label {
        std::function<void()> menu;
        void mouseDown(const juce::MouseEvent &e) override {
            if (menu)
                menu();
            else
                juce::Label::mouseDown(e);
        }
        bool keyPressed(const juce::KeyPress &k) override {
            if (menu && (k == juce::KeyPress::returnKey || k == juce::KeyPress::spaceKey)) {
                menu();
                return true;
            }
            return juce::Label::keyPressed(k);
        }
    } tempo, key;
    void setTiming(bool isTempo, String source, var setting = {});
    juce::Label headerSummary, preset, summary;
    juce::Label cardTitle, cardMessage;
    juce::TextEditor files;
    juce::TextButton cardAction, cardSecond;
    TrackTable table;
    Inspector inspector;
    AnalysisOverlay overlay;
    std::unique_ptr<WarningsWindow> warningsWindow;
    std::unique_ptr<EditorWindow> editor;
    std::future<std::pair<Review,var>> planning;
    std::future<Audition> audition;
    std::future<std::map<String, int>> stripCounts;
    std::optional<unsigned> stripRevision;
    std::function<void()> pendingAudition;
    std::future<RenderResult> exporting;
    std::atomic<double> renderProgress{};
    std::atomic<bool> cancelRender{};
    unsigned revision = 0, planningRevision = 0, activeAudition = 0;
    std::atomic<unsigned> auditionRevision{0};
    double auditionDue = 0;
    bool previewSectionReady = false;
    juce::Component::SafePointer<juce::DialogWindow> progressDialog;
    bool replanPending = false, wantAfter = false, wantYinLiangPiPei = true, listenOnReady = false, loopPreview = false;
    String auditionTrack;
    String previewKey, queuedPreviewKey;
    File lastOutput;
    juce::TextButton openOutput{"Open output folder"}, abortRender{"Cancel render"};
    void requestPlan();
    void pollProcessing();
    void editOperation(String, String, var);
    bool commitDraft(const var &, const var &);
    EditorContext editorContext();
    void showEditor(Page);
    void prepareListen(const Track &, const Review &, bool, bool, bool, bool);
    void startRender(const RenderOptions &);
    std::unique_ptr<juce::FileChooser> chooser;
    juce::TooltipWindow tips{nullptr, 650};
    Rectangle<int> toolbarBox, headerBox, summaryBox, cardBox, statusBox;
    bool busy() const;
    String statusText() const { return displayText(message.isEmpty() ? String("Ready") : message); }
    bool hasSession() const { return opened.session.source != File{}; }
    const Track *track(const String &) const;
    void saveSettings();
    void startScan(bool showPicker);
    void chooseLibrary();
    void showPicker();
    bool readyForSessionChange();
    void manageSession(Session, SessionAction, int);
    void applySessionAction(const Session &, SessionAction, int, String = {});
    void portableSession(bool saveFile);
    void open(const File &, bool refreshMusic = false);
    void openLast();
    void startAnalysis();
    void selectTrack(const String &);
    void playOriginal();
    void rebuild(const String &);
    void refresh();
    void timerCallback() override;
    void libraryMenu();
    void settingsMenu();
    void showAi(ai::Task, bool settingsPage, String selected = {});
    bool undoAi();
    ai::EditHistory aiHistory;
    juce::Component::SafePointer<juce::DialogWindow> aiWindow;
    void setTheme(const String &name);
    void editType(const String &);
    bool changeType(const String &, int, const String &);
    void learnWord(const String &, const String &);
    juce::PopupMenu makeTrackMenu(const String&);
    void trackMenu(const String &);
    void editFamilyColour(String family);
    void changeSwitch(const String &, Column, bool);
    void toggleWarning(const WarningRow &, bool);
    bool save(const String &, std::initializer_list<std::pair<juce::Identifier, var>>, const String &partner = {});
    bool finishEdit(bool saved, const var &before);
    void showWarnings();
    void updateSummary();
};
} // namespace qianzou::ui
