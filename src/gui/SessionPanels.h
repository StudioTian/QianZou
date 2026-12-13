#pragma once
#include "Style.h"

namespace qianzou::ui {
class SessionPicker final : public juce::Component, private juce::ListBoxModel {
  public:
    SessionPicker(Style &s, const std::vector<Session> &library, const Settings &settings,
                  std::function<void(File)> pick)
        : style(s), choose(std::move(pick)) {
        for (auto &session : library) {
            auto description =
                String(session.tracks.size()) + " tracks · "_js + (session.archive ? "Archive" : "Folder");
            if (session.references.size()) description += " · ref"_js;
            items.push_back(
                {session.source, description, session.error, stateFile(settings, session).existsAsFile()});
        }
        addAndMakeVisible(search);
        addAndMakeVisible(list);
        addChildComponent(noMatch);
        noMatch.setText("No matching sessions", juce::dontSendNotification);
        noMatch.setJustificationType(Justification::centred);
        noMatch.setInterceptsMouseClicks(false, false);
        list.setModel(this);
        list.setRowHeight(43);
        search.setName("Search sessions");
        search.setTextToShowWhenEmpty(displayText("Search sessions…"_js), style.muted);
        search.onTextChange = [this] { filter(); };
        search.onReturnKey = [this] { open(list.getSelectedRow()); };
        search.onEscapeKey = [this] { dismiss(); };
        setSize(390, 320);
        filter();
    }
    ~SessionPicker() override { list.setModel(nullptr); }
    void resized() override {
        auto a = getLocalBounds().reduced(8);
        search.setBounds(a.removeFromTop(30));
        a.removeFromTop(5);
        list.setBounds(a);
        noMatch.setBounds(a);
    }
    bool keyPressed(const juce::KeyPress &key) override {
        if (key == juce::KeyPress::escapeKey) {
            dismiss();
            return true;
        }
        if (key == juce::KeyPress::downKey || key == juce::KeyPress::upKey) {
            if (!filtered.empty())
                list.selectRow(std::clamp(list.getSelectedRow() + (key == juce::KeyPress::downKey ? 1 : -1), 0,
                                          (int)filtered.size() - 1));
            return true;
        }
        return false;
    }
    void focusSearch() { search.grabKeyboardFocus(); }

  private:
    struct Item {
        File file;
        String description, error;
        bool opened;
    };
    Style &style;
    std::function<void(File)> choose;
    std::vector<Item> items;
    std::vector<int> filtered;
    struct Search : juce::TextEditor {
        bool keyPressed(const juce::KeyPress &k) override {
            if (k == juce::KeyPress::downKey || k == juce::KeyPress::upKey)
                return getParentComponent()->keyPressed(k);
            return TextEditor::keyPressed(k);
        }
    };
    Search search;
    juce::ListBox list{"Library sessions"};
    juce::Label noMatch;
    void dismiss() {
        if (auto *p = findParentComponentOfClass<juce::CallOutBox>()) p->dismiss();
    }
    void filter() {
        filtered.clear();
        auto q = search.getText().trim();
        for (int i = 0; i < (int)items.size(); ++i)
            if (items[i].file.getFileName().containsIgnoreCase(q)) filtered.push_back(i);
        list.updateContent();
        list.deselectAllRows();
        if (!filtered.empty()) list.selectRow(0);
        noMatch.setVisible(filtered.empty());
        list.repaint();
    }
    int getNumRows() override { return (int)filtered.size(); }
    String getNameForRow(int row) override {
        return juce::isPositiveAndBelow(row, getNumRows()) ? items[filtered[row]].file.getFileName() : String{};
    }
    void paintListBoxItem(int row, Graphics &g, int w, int h, bool selected) override {
        if (!juce::isPositiveAndBelow(row, getNumRows())) return;
        auto &item = items[filtered[row]];
        g.fillAll(selected ? style.selection : style.panel);
        g.setColour(item.error.isNotEmpty() ? style.amber : item.opened ? style.accent : style.muted);
        if (item.opened || item.error.isNotEmpty())
            g.fillEllipse(9.f, h * .5f - 3.5f, 7.f, 7.f);
        else
            g.drawEllipse(9.f, h * .5f - 3.5f, 7.f, 7.f, 1.2f);
        caption(g, item.file.getFileName(), {25, 2, w - 33, 21}, style.ink, 14, true,Justification::centredLeft,false,true);
        caption(g, item.description + (item.error.isEmpty() ? "" : " · Unreadable"_js), {25, 23, w - 33, 17},
                style.muted, 12);
    }
    String getTooltipForRow(int row) override {
        if (!juce::isPositiveAndBelow(row, getNumRows())) return {};
        auto &item = items[filtered[row]];
        return item.file.getFullPathName() + "\n" +
               (item.error.isNotEmpty() ? item.error
                : item.opened           ? "Previously opened"
                                        : "Unopened");
    }
    void open(int row) {
        if (!juce::isPositiveAndBelow(row, getNumRows())) return;
        auto file = items[filtered[row]].file;
        dismiss();
        choose(file);
    }
    void listBoxItemClicked(int row, const juce::MouseEvent &) override { open(row); }
    void returnKeyPressed(int row) override { open(row); }
};

class WarningsTable final : public juce::Component, private juce::TableListBoxModel {
  public:
    using Toggle = std::function<void(const WarningRow &, bool)>;
    WarningsTable(Style &s, Toggle toggleWarning, std::function<void(String)> selectTrack,
                  std::function<void()> close)
        : style(s), toggle(std::move(toggleWarning)), select(std::move(selectTrack)) {
        addAndMakeVisible(table);
        addAndMakeVisible(closeButton);
        closeButton.onClick = std::move(close);
        table.setModel(this);
        table.setHeaderHeight(30);
        table.setRowHeight(31);
        auto &header = table.getHeader();
        int id = 0;
        for (auto [name, width] : std::initializer_list<std::pair<const char *, int>>{
                 {"Track", 165}, {"Type", 130}, {"Warning", 110}, {"Measured", 235}, {"Action", 160}}) {
            header.addColumn(name, ++id, width, 60, -1,
                             juce::TableHeaderComponent::visible | juce::TableHeaderComponent::resizable);
        }
        header.setStretchToFitActive(true);
    }
    ~WarningsTable() override { table.setModel(nullptr); }
    void update(const Review &r) {
        rows = warningRows(r);
        table.updateContent();
        table.repaint();
    }
    void resized() override {
        auto a = getLocalBounds().reduced(10);
        auto bottom = a.removeFromBottom(33);
        closeButton.setBounds(bottom.removeFromRight(75).reduced(1, 2));
        table.setBounds(a.withTrimmedBottom(5));
    }
    void paint(Graphics &g) override { g.fillAll(style.bg); }

  private:
    Style &style;
    Toggle toggle;
    std::function<void(String)> select;
    std::vector<WarningRow> rows;
    juce::TableListBox table;
    juce::TextButton closeButton{"Close"};
    int getNumRows() override { return (int)rows.size(); }
    void paintRowBackground(Graphics &g, int row, int, int, bool selected) override {
        g.fillAll(selected ? style.selection : row % 2 ? style.bg : style.panel);
    }
    void paintCell(Graphics &g, int row, int id, int w, int h, bool) override {
        if (!juce::isPositiveAndBelow(row, getNumRows())) return;
        auto &r = rows[row];
        auto &v = r.warning;
        auto text = id == 1   ? (r.track.isEmpty() ? String("Session") : r.track)
                    : id == 2 ? r.type
                    : id == 3 ? v.name
                    : id == 4 ? v.detail
                              : v.action;
        if (id == 5 && v.selectable) return;
        caption(g, text, {5, 0, w - 9, h}, id == 3 ? style.severity(v) : style.ink, 13, id == 3,Justification::centredLeft,false,id==1 && r.track.isNotEmpty());
    }
    juce::Component *refreshComponentForCell(int row, int id, bool, juce::Component *old) override {
        if (id != 5 || !juce::isPositiveAndBelow(row, getNumRows()) || !rows[row].warning.selectable) {
            delete old;
            return nullptr;
        }
        auto *b = static_cast<juce::ToggleButton *>(old);
        if (!b) b = new juce::ToggleButton();
        auto r = rows[row];
        b->setButtonText(r.warning.action);
        b->setTitle(r.track + " · "_js + r.warning.action);
        b->setTooltip(r.warning.detail);
        b->setToggleState(r.warning.checked, juce::dontSendNotification);
        b->onClick = [this, r, b] {
            auto decision = r;
            toggle(decision, b->getToggleState());
        };
        return b;
    }
    String getCellTooltip(int row, int) override {
        return juce::isPositiveAndBelow(row, getNumRows()) ? rows[row].warning.detail : String{};
    }
    void cellDoubleClicked(int row, int, const juce::MouseEvent &) override {
        if (juce::isPositiveAndBelow(row, getNumRows()) && rows[row].track.isNotEmpty()) select(rows[row].track);
    }
};
class WarningsWindow final : public juce::DocumentWindow {
  public:
    WarningsWindow(Style &style, WarningsTable::Toggle toggle, std::function<void(String)> select)
        : DocumentWindow(displayText("Session warnings"), style.bg, closeButton) {
        setUsingNativeTitleBar(true);
        setResizable(true, false);
        setResizeLimits(560, 240, 1800, 1200);
        content = new WarningsTable(style, std::move(toggle), std::move(select), [this] { setVisible(false); });
        setContentOwned(content, false);
        centreWithSize(850, 420);
    }
    void closeButtonPressed() override { setVisible(false); }
    WarningsTable *content = nullptr;
};
class AnalysisOverlay final : public juce::Component {
  public:
    explicit AnalysisOverlay(Style &s) : style(s) {
        addAndMakeVisible(cancel);
        setTitle("Analyzing session");
    }
    juce::TextButton cancel{"Cancel"};
    void update(const Progress &p) {
        progress = p;
        cancel.setVisible(p.canCancel());
        repaint();
    }
    void resized() override {
        box = getLocalBounds().withSizeKeepingCentre(std::min(510, getWidth() - 24), 348);
        cancel.setBounds(box.reduced(16).removeFromBottom(30).removeFromRight(90));
    }
    void paint(Graphics &g) override {
        g.fillAll(style.bg.withAlpha(.84f));
        g.setColour(style.panel);
        g.fillRoundedRectangle(box.toFloat(), 6);
        g.setColour(style.line);
        g.drawRoundedRectangle(box.toFloat().reduced(.5f), 6, 1);
        auto a = box.reduced(18);
        caption(g, "Analyzing…"_js, a.removeFromTop(34), style.ink, 23, true);
        a.removeFromTop(8);
        static constexpr const char *stage[]{"Extracting files", "Measure tracks", "Which instrument",
                                             "Vocals and resonances", "Relations between tracks", "Align",
                                             "What is done to each track"};
        static_assert(std::size(stage) == stageCount);
        for (int i = 0; i < stageCount; ++i) {
            auto line = a.removeFromTop(29);
            caption(g,
                    i < progress.step    ? "✓"_js
                    : i == progress.step ? "●"_js
                                         : "○"_js,
                    line.removeFromLeft(21), i <= progress.step ? style.accent : style.muted, 14);
            auto clock = line.removeFromRight(62);
            auto count = line.removeFromRight(78);
            if (i <= progress.step)
                caption(g, String(progress.completed[i]) + " / " + String(progress.totals[i]), count,
                        style.muted, 12, false, Justification::centredRight, true);
            caption(g, stage[i], line, i > progress.step ? style.muted : style.ink, 14, i == progress.step);
            caption(g, i <= progress.step ? String(progress.seconds[i], 1) + " s" : dash, clock, style.muted, 12,
                    false, Justification::centredRight, true);
        }
        caption(g,
                progress.step == planningTracks && progress.current.isNotEmpty()
                    ? "EQ · "_js + String(progress.finished + 1) + " / " + String(progress.total) + "   " + progress.current
                    : progress.current,
                a.removeFromTop(25), style.muted, 12);
    }

  private:
    Style &style;
    Progress progress;
    Rectangle<int> box;
};
} // namespace qianzou::ui
