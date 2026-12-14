#pragma once
#include "PlanControls.h"
#include <functional>
#include <memory>
#include <utility>
#include <future>

namespace qianzou::ui {
enum class Page { xiaoGuoQiChuanJie, plugins, presets, quChuJingYin, names, render, hunYinQi, notes, duiQi,dengHuaQi,xiaoFengQi,tiaoPingQi,cuHun };
inline Page detailPage(const String& k){return k=="xiaoGuoQiChuanJie"?Page::xiaoGuoQiChuanJie:k=="tiaoPingQi"?Page::tiaoPingQi:k=="quChuJingYin"?Page::quChuJingYin:k=="duiQi"?Page::duiQi:k=="xiaoFengQi"?Page::xiaoFengQi:Page::dengHuaQi;}
String pageTitle(Page);
std::unique_ptr<juce::Component> makeRenderProgress(std::function<std::pair<double, String>()> read,
    std::function<void()> cancel, std::function<void()> folder, std::function<void()> rough);
void paintWave(Graphics&, Rectangle<int>, const var&, Style&, double start = 0, double end = 1, bool db = false);
struct EditorContext {
    Style &style;
    Session session;
    Review review;
    Settings settings;
    var state;
    String selected;
    std::function<bool(const var &, const var &)> commit;
    std::function<void(const RenderOptions &)> render;
    std::function<void(const Track &, const Review &, bool, bool, bool)> listen;
    std::function<void(const Review *)> live;
    std::function<bool(const Settings &)> saveHunYinQiSettings;
    File rendered;
};
juce::PopupMenu typeMenu(const Classification &, std::function<void(int, String)>);
class EditorPanel : public juce::Component {
  public:
    EditorPanel(EditorContext, Page);
    bool dirty() const;
    bool save();
    virtual void saveAndClose();
    virtual bool preparing() const { return false; }
    std::function<void()> dismiss;
    void paint(Graphics &) override;
    void resized() override;
    juce::Label status;

  protected:
    EditorContext ctx;
    Page page;
    var draft;
    juce::TextButton discard{"DISCARD"}, accept{"SAVE CHANGES"};
    virtual void layout(Rectangle<int>) = 0;
    virtual bool apply();
    virtual var stateForSave() const { return draft; }
    const Track *selected() const;
    void write(const String &entry, const String &key, const var &v);
    void inform(String);
    void heading(Graphics &, String, Rectangle<int>);
};
std::unique_ptr<EditorPanel> makeEditor(EditorContext, Page);
std::unique_ptr<EditorPanel> makeXiaoGuoQiChuanJieEditor(EditorContext,Page);
std::unique_ptr<EditorPanel> makeTiaoPingQiEditor(EditorContext);
std::unique_ptr<EditorPanel> makeDengHuaQiEditor(EditorContext,Page);
std::unique_ptr<EditorPanel> makeMusicEditor(EditorContext, Page);
class EditorWindow final : public juce::DocumentWindow {
  public:
    EditorWindow(std::unique_ptr<EditorPanel>, const Settings &, Page, std::function<void()>);
    ~EditorWindow() override;
    void closeButtonPressed() override;
    bool keyPressed(const juce::KeyPress &key) override {
        if (key == juce::KeyPress::escapeKey) {
            closeButtonPressed();
            return true;
        }
        return DocumentWindow::keyPressed(key);
    }
    EditorPanel *panel;

  private:
    File boundsFile;
    std::function<void()> close;
};
} // namespace qianzou::ui
