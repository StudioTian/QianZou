#pragma once
#include "ResponsePlot.h"
#include <memory>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>
#include "Editors.h"
#include "HunYinQiPlayer.h"
#include "AudioSnapshot.h"
#include <atomic>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <set>

namespace qianzou::ui {
class HunYinQiPanel final : public EditorPanel, private juce::Timer {
  public:
    using Ask = std::function<void(const juce::MessageBoxOptions &, std::function<void(int)>)>;
    explicit HunYinQiPanel(EditorContext, Page = Page::hunYinQi,
        Ask = [](const juce::MessageBoxOptions &box, std::function<void(int)> answer) {
            juce::AlertWindow::showAsync(box, std::move(answer));
        });
    bool apply() override;
    void saveAndClose() override;
    ~HunYinQiPanel() override;
    bool preparing() const override { return initial; }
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
    std::future<std::tuple<var, Review, HunYinQiDesk>> renderedDesk;
    juce::TextButton sendDesk{"Send to DAW projects"};
    juce::TextButton addMarker{"Add marker"};
    var openedMix, diskManifest;
    Ask ask;
    void confirmCuHunSave(bool send, bool close);
    bool saveRough(bool send);
    MonitorSettings monitor;
    HunYinQiPlayer player;
    Review review;
    var reflected;
    std::vector<const Track *> stripTracks;
    std::unique_ptr<Master> master;
    std::unique_ptr<Overview> overview;
    juce::Component rack;
    juce::Viewport viewport;
    std::map<int, std::unique_ptr<Strip>> strips;
    int stripWidth = 87, minStripWidth = 87, stripSplit = 0, lastStripX = -1;
    double meterDecayUntil = 0;
    void layoutStrips();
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
    double openingFraction = -1.;
    juce::ProgressBar openingBar{openingFraction};
    Rectangle<int> curve, controls,imageBox;
    void paintStereo(Graphics&);
    double lastTick = 0, refDue = 0;
    double longestPreparationTickMs = 0, longestPublicationMs = 0;
    std::shared_ptr<const HunYinQiSection> section;
    struct Jobs {
        AudioSnapshot<StringArray> preferred;
        std::mutex updatesMutex;
        std::optional<unsigned> pendingVersion;
        std::shared_ptr<const HunYinQiSection> pendingSection;
        void publish(unsigned, std::shared_ptr<const HunYinQiSection>);
        bool take(unsigned, std::shared_ptr<const HunYinQiSection> &);
        std::atomic<unsigned> generation{0};
        std::atomic<int> channelsPrepared{0};
        std::atomic<bool> stopping{false}, cancelExport{false};
    };
    std::shared_ptr<Jobs> jobs = std::make_shared<Jobs>();
    const std::atomic<unsigned> &generation = jobs->generation;
    static juce::ThreadPool &workerPool();
    template <typename F> static auto background(F fn) {
        auto task = std::make_shared<std::packaged_task<std::invoke_result_t<F>()>>(std::move(fn));
        auto result = task->get_future();
        workerPool().addJob([task] { (*task)(); });
        return result;
    }
    std::future<std::vector<double>> overviewWork;
    bool needsProposal = false, overviewDeferred = false;
    void startOverview();
    std::future<void> preparation;
    unsigned launched = 0, published = 0;
    int reportedChannels = 0;
    bool realReference=false,referenceEdited=false;
    bool initial = true, liveEdits = false, refMatched = false;
    std::future<std::pair<unsigned, double>> refWork;
    unsigned refRevision = 0;
    std::future<std::pair<Audio, double>> summing;
    std::future<File> writing;
    File output, lastFile;
    String format, preparationError;
    bool whole = false;
    int exportRate = 48000, exportBits = 32;
    double over = 0;
    Audio pendingAudio;
    const Track *track(int i) const;
    void startPrepare();
    void request();
    void sync(bool persist = true);
    void syncMonitor();
    void refreshMonitor();
    MonitorSettings listening() const;
    var stateForSave() const override;
    void flushDesk();
    void changeChannels(const std::set<int> &, bool persist);
    void listen(int, bool solo);
    void moveFader(int, double delta, bool alt);
    void pan(int, double value);
    std::set<int> soloed, muted;
    std::map<int, bool> savedMutes;
    void rebuildListen();
    void rememberMute(int);
    bool pendingDesk = false;
    void scheduleReferenceMatch();
    void select(int, const juce::ModifierKeys &, bool pass = true);
    void updateCards();
    void modify(String id, String op, var value);
    void refreshReview();
    void beginReview();
    void setRemoved(const String &, bool);
    void updatePriority();
    void installReview(Review);
    std::future<Review> pendingReview;
    double reviewDue = 0;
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
    friend class MixerStress;
};
} // namespace qianzou::ui
