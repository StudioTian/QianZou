#pragma once
#include "ResponsePlot.h"
#include "Editors.h"
#include "HunYinQiPlayer.h"
#include <deque>

namespace qianzou::ui {
class HunYinQiPanel final : public EditorPanel, private juce::Timer {
  public:
    explicit HunYinQiPanel(EditorContext,Page = Page::hunYinQi);
    bool apply() override;
    ~HunYinQiPanel() override;
    bool preparing() const override { return initial || !section; }
    bool filling() const;
    void openExportMenu();
    bool keyPressed(const juce::KeyPress &) override;
    void paint(Graphics &) override;
    void paintOverChildren(Graphics &) override;
    void layout(Rectangle<int>) override;

  private:
    class Strip;
    class Master;
    class Overview;
    class Menu;
    HunYinQiDesk desk;
    bool cuHun=false; var manifest;
    juce::TextButton sendDesk{"Send to DAW projects"};
    MonitorSettings monitor;
    HunYinQiPlayer player;
    Review review;
    std::unique_ptr<Master> master;
    std::unique_ptr<Overview> overview;
    juce::Component rack;
    juce::Viewport viewport;
    juce::OwnedArray<Strip> strips;
    juce::TextButton loop{"LOOP"}, before{"BEFORE"}, after{"AFTER"}, yinLiangPiPei{"GAIN MATCH"}, play{"Play"},
        cancel{"Cancel"}, showFile{"Show in Explorer"};
    juce::OwnedArray<ProcessCard> cards;
    juce::OwnedArray<juce::TextButton> bypass;
    std::unique_ptr<EditorWindow> quChuJingYinEditor;
    std::unique_ptr<juce::Component> menu;
    std::unique_ptr<juce::FileChooser> chooser;
    std::unique_ptr<juce::TextEditor> rename;
    std::unique_ptr<ResponsePlot> response;
    juce::TextButton curveSolo{"SOLO"};
    juce::Label progressDot;
    juce::Component shield;
    Rectangle<int> curve, controls, waitBox,imageBox;
    void paintStereo(Graphics&);
    double lastTick = 0, refDue = 0;
    std::shared_ptr<const HunYinQiSection> section;
    std::mutex updatesMutex;
    std::deque<std::pair<unsigned, std::shared_ptr<const HunYinQiSection>>> updates;
    std::future<std::vector<double>> overviewWork;
    bool needsProposal = false;
    std::future<void> preparation;
    std::atomic<unsigned> generation{0};
    unsigned launched = 0, published = 0;
    std::atomic<bool> stopping{false}, memoryPaused{false}, cancelExport{false};
    bool realReference=false,referenceEdited=false;
    bool initial = true, liveEdits = false, refMatched = false;
    std::future<std::pair<unsigned, double>> refWork;
    unsigned refRevision = 0;
    std::future<std::pair<Audio, double>> summing;
    std::future<File> writing;
    File output, lastFile;
    String format;
    bool whole = false;
    int exportRate = 48000, exportBits = 32;
    double over = 0;
    Audio pendingAudio;
    const Track *track(int i) const;
    void startPrepare();
    void request();
    void sync(bool persist = true);
    void select(int, const juce::ModifierKeys &, bool pass = true);
    void updateCards();
    void modify(String id, String op, var value);
    void refreshReview();
    void buildStrips();
    void nameAt(Rectangle<int>, String, std::function<void(String)>);
    void trackMenu(int);
    void refMenu();
    void chooseRef();
    void togglePlay();
    void quChuJingYinDetails(Page page = Page::quChuJingYin);
    void chooseExport(bool, String);
    void sumExport();
    void writeExport(OverDecision);
    void exportOptions();
    void savePrefs();
    File exportsFolder() const;
    void workTick();
    void timerCallback() override;
    friend class SnapshotCapture;
};
} // namespace qianzou::ui
