#include "gui/HunYinQiPanel.h"
#include "core/RenderMedia.h"
#include "TestDiagnostics.h"
#include <exception>
#include <functional>
#include <memory>
#include <stdexcept>
#include <utility>

using namespace qianzou;
using namespace qianzou::ui;
namespace {
juce::Component *find(juce::Component &root, const String &name) {
    for (auto *child : root.getChildren()) {
        if (child->getName() == name) return child;
        if (auto *result = find(*child, name)) return result;
    }
    return nullptr;
}
class DeskActions : private juce::Timer {
  public:
    explicit DeskActions(File folder) : root(folder) {
        testDiagnostics::begin("open rendered desk");
        auto meta = juce::JSON::parse(root.getChildFile("Report/report.json"));
        ctx.rendered = root;
        ctx.review = cuHunTracks(meta, {});
        ctx.state = object();
        ctx.commit = [this](const var &, const var &draft) { saved = draft.clone(); return true; };
        if (ctx.review.tracks.empty()) throw std::runtime_error("Missing rendered tracks");
        original = ctx.review.tracks.front().name;
        open();
        startTimer(20);
        juce::MessageManager::getInstance()->runDispatchLoop();
        if (error.isNotEmpty()) throw std::runtime_error(error.toStdString());
    }
  private:
    File root;
    qianzou::ui::Style style;
    EditorContext ctx{style};
    std::unique_ptr<EditorPanel> panel;
    juce::MessageBoxOptions question;
    std::function<void(int)> answer;
    var saved;
    String original, error;
    bool closed = false;
    int step = 0;
    double start = juce::Time::getMillisecondCounterHiRes();
    void open() {
        panel = std::make_unique<HunYinQiPanel>(ctx, Page::cuHun,
            [this](const juce::MessageBoxOptions &options, std::function<void(int)> done) {
                question = options;
                answer = std::move(done);
            });
        panel->setLookAndFeel(&style);
        panel->setSize(1200, 740);
        panel->dismiss = [this] { closed = true; };
    }
    juce::Component &control(const String &name) {
        auto *c = find(*panel, name);
        if (!c) throw std::runtime_error("Missing Rough mix control " + name.toStdString());
        return *c;
    }
    void click(String label) {
        auto &b = dynamic_cast<juce::Button &>(control(label));
        if (!b.isVisible() || !b.isEnabled()) throw std::runtime_error("Unavailable " + label.toStdString());
        b.onClick();
    }
    juce::MouseEvent mouse(juce::Component &c, int x, int y, bool free = false) {
        juce::Point<float> at(float(x), static_cast<float>(y));
        auto now = juce::Time::getCurrentTime();
        return {juce::Desktop::getInstance().getMainMouseSource(), at,
                juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | (free ? juce::ModifierKeys::shiftModifier : 0)),
                0, 0, 0, 0, 0, &c, &c, now, at, now, 1, free};
    }
    void type(String name) {
        for (auto *c : panel->getChildren())
            if (auto *edit = dynamic_cast<juce::TextEditor *>(c)) {
                edit->setText(name, false);
                edit->onReturnKey();
                return;
            }
        throw std::runtime_error("Double-click did not open a name field");
    }
    void advance() {
        if (panel->preparing()) return;
        auto &overview = control("Song overview and part markers");
        auto &strip = control(original);
        if (step == 0) {
            testDiagnostics::begin("add and move Rough mix markers");
            click("Add marker");
            // Seek using the overview, add with M, then move and name the first plaque.
            overview.mouseDown(mouse(overview, overview.getWidth()/2, 40));
            if (!panel->keyPressed(juce::KeyPress('M'))) throw std::runtime_error("Rough mix ignored M");
            panel->createComponentSnapshot(panel->getLocalBounds());
            overview.mouseDown(mouse(overview, 6, 8));
            overview.mouseDrag(mouse(overview, 35, 8, true));
            overview.mouseUp(mouse(overview, 35, 8, true));
            panel->createComponentSnapshot(panel->getLocalBounds());
            overview.mouseDoubleClick(mouse(overview, 37, 8));
            type("Intro pickup");
        } else if (step == 1) {
            testDiagnostics::begin("rename Rough mix channel");
            strip.mouseDoubleClick(mouse(strip, 15, strip.getHeight()-13));
            type("01 Room take");
        } else if (step == 2) {
            testDiagnostics::begin("save edited Rough mix");
            juce::MouseWheelDetails wheel{};
            wheel.deltaY = -1;
            strip.mouseWheelMove(mouse(strip, 9, strip.getHeight()/2), wheel);
            click("SAVE CHANGES");
        } else if (step == 3) {
            testDiagnostics::begin("save mix only");
            if (!answer || question.getButtonText(0) != "Send to the DAW project" ||
                question.getButtonText(1) != "Save mix only" || question.getButtonText(2) != "Cancel")
                throw std::runtime_error("Save did not offer Send to the DAW project");
            answer(2);
        } else if (step == 4) {
            if (!closed) return;
            testDiagnostics::begin("reopen saved Rough mix");
            auto parts = saved["hunYinQi"]["markers"];
            if (parts.size() < 2 || parts[0]["name"].toString() != "Intro pickup" ||
                saved.getProperty(original, {})["handName"].toString() != "01 Room take" ||
                !root.getChildFile("Audio/01 Room take.wav").existsAsFile())
                throw std::runtime_error("Rough mix edits did not reach the session and WAV");
            auto meta = juce::JSON::parse(root.getChildFile("Report/report.json"));
            if (double(parts[0]["at"]) + double(meta["gridLeadInSeconds"]) <= 0 ||
                !cuHunLevelsChanged(meta["desk"], saved["cuHun"])) throw std::runtime_error("Marker drag or Save mix only failed");
            ctx.state = saved;
            closed = false;
            open();
        } else if (step == 5) {
            testDiagnostics::begin("send saved Rough mix");
            click("Send to DAW projects");
            auto meta = juce::JSON::parse(root.getChildFile("Report/report.json"));
            if (cuHunLevelsChanged(meta["desk"], saved["cuHun"])) throw std::runtime_error("Explicit Send lost the mix");
            juce::MouseWheelDetails wheel{};
            wheel.deltaY = 1;
            strip.mouseWheelMove(mouse(strip, 9, strip.getHeight()/2), wheel);
            answer = {};
            click("SAVE CHANGES");
        } else {
            if (!answer) throw std::runtime_error("Missing changed-fader prompt after explicit Send");
            answer(1);
            auto meta = juce::JSON::parse(root.getChildFile("Report/report.json"));
            if (!closed || cuHunLevelsChanged(meta["desk"], saved["cuHun"]))
                throw std::runtime_error("Send from Save changes did not update the DAW mix");
            stopTimer();
            juce::MessageManager::getInstance()->stopDispatchLoop();
        }
        ++step;
    }
    void timerCallback() override {
        try {
            if (juce::Time::getMillisecondCounterHiRes()-start > 30000)
                throw std::runtime_error("Rough mix UI check timed out at step " + String(step).toStdString());
            advance();
        } catch (const std::exception &e) {
            error = e.what();
            stopTimer();
            juce::MessageManager::getInstance()->stopDispatchLoop();
        }
    }
};
}
void roughMixUiChecks(File root) {
    juce::ScopedJuceInitialiser_GUI gui;
    DeskActions actions(root);
}
