#include <juce_gui_basics/juce_gui_basics.h>
#include "Workbench.h"
#include "Version.h"

namespace {
class MainWindow final : public juce::DocumentWindow {
  public:
    MainWindow(qianzou::ui::Style &style, qianzou::Settings settings)
        : DocumentWindow(qianzou::releaseTitle, style.bg, allButtons) {
        setUsingNativeTitleBar(true);
        setResizable(true, false);
        setResizeLimits(820, 580, 12000, 8000);
        setContentOwned(new qianzou::ui::Workbench(style, std::move(settings)), true);
        centreWithSize(1100, 720);
        setFullScreen(true);
        setVisible(true);
    }
    void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
};
} // namespace

class QianZouApplication final : public juce::JUCEApplication {
  public:
    const juce::String getApplicationName() override { return "QianZou"; }
    const juce::String getApplicationVersion() override { return qianzou::releaseVersion; }
    bool moreThanOneInstanceAllowed() override { return false; }
    void initialise(const juce::String &) override {
        auto settings = qianzou::Settings::load();
        qianzou::setLanguage(settings.language);
        style.apply(settings.theme);
        style.familyColours=settings.familyColours;
        juce::LookAndFeel::setDefaultLookAndFeel(&style);
        window = std::make_unique<MainWindow>(style, std::move(settings));
    }
    void shutdown() override {
        juce::PopupMenu::dismissAllActiveMenus();
        window.reset();
        juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
    }
    void anotherInstanceStarted(const juce::String &) override {
        if (window) {
            window->setMinimised(false);
            window->toFront(true);
        }
    }

  private:
    qianzou::ui::Style style;
    std::unique_ptr<juce::DocumentWindow> window;
};
START_JUCE_APPLICATION(QianZouApplication)
