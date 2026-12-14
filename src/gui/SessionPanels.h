#pragma once
#include "Style.h"
#include <algorithm>
#include <cmath>
#include <functional>

namespace qianzou::ui {
enum class SessionAction { rename, hide, restore, remove, select, create, restart };
class SessionPicker final : public juce::Component, private juce::ListBoxModel {
  public:
    using Manage = std::function<void(Session, SessionAction, int)>;
    using PresentMenu = std::function<void(juce::PopupMenu &, juce::Component *)>;
    SessionPicker(Style &s, const std::vector<Session> &library, const Settings &settings,
                  File current, std::function<void(File)> pick, Manage manageSession,
                  PresentMenu presentMenu = [](juce::PopupMenu &menu, juce::Component *anchor) {
                      auto options = juce::PopupMenu::Options();
                      menu.showMenuAsync(anchor ? options.withTargetComponent(anchor) : options.withMousePosition());
                  })
        : style(s), choose(std::move(pick)), manage(std::move(manageSession)), present(std::move(presentMenu)) {
        int hidden = 0;
        for (auto session : library) {
            auto entry = sessionEntry(settings, session);
            entry.bind(session);
            StringArray detail;
            auto extracted = session.archive && !session.tracks.isEmpty() &&
                std::all_of(session.tracks.begin(), session.tracks.end(), [&](const String &name) {
                    return session.trackRoot.getChildFile(name).existsAsFile();
                });
            detail.add(displayText(session.archive ? extracted ? "Archive (extracted)" : "Archive" : "Folder"));
            detail.add(displayMessage("{0} tracks", {String(session.tracks.size())}));
            if (double bpm = pickerTempo(settings, session); bpm > 0)
                detail.add(String(bpm, bpm == std::round(bpm) ? 0 : 1) + " BPM");
            if (!session.references.isEmpty()) detail.add(displayText("Reference mix"));
            if (session.error.isNotEmpty()) detail.add(displayText("Unreadable"));
            StringArray notes;
            if (entry.alias.isNotEmpty()) notes.add(session.source.getFileName());
            if (session.copyOf.isNotEmpty()) notes.add(displayMessage("Copy of {0}", {session.copyOf}));
            hidden += int(entry.hidden);
            items.push_back({session, entry, detail.joinIntoString(" · "_js), notes.joinIntoString(" · "_js)});
        }
        std::stable_sort(items.begin(), items.end(), [](const auto &a, const auto &b) {
            return a.session.title(true).compareNatural(b.session.title(true)) < 0;
        });
        addAndMakeVisible(search);
        addAndMakeVisible(list);
        addAndMakeVisible(more);
        more.setTitle(TRANS("Session actions"));
        more.setTooltip(TRANS("Session actions"));
        more.setEnabled(current != File{});
        more.onClick = [this, current] {
            for (const auto &item : items) if (item.session.source == current) { menu(item, &more); break; }
        };
        addChildComponent(showHidden);
        showHidden.setButtonText(displayMessage("Show hidden ({0})", {String(hidden)}));
        showHidden.setVisible(hidden > 0);
        showHidden.setClickingTogglesState(true);
        showHidden.onClick = [this] { filter(); };
        addChildComponent(noMatch);
        noMatch.setText("No matching sessions", juce::dontSendNotification);
        noMatch.setJustificationType(Justification::centred);
        noMatch.setInterceptsMouseClicks(false, false);
        list.setModel(this);
        list.setRowHeight(std::any_of(items.begin(), items.end(), [](const auto &i) { return i.notes.isNotEmpty(); }) ? 59 : 43);
        search.setName("Search sessions");
        search.setTextToShowWhenEmpty(displayText("Search sessions…"_js), style.muted);
        search.onTextChange = [this] { filter(); };
        search.onReturnKey = [this] { open(list.getSelectedRow()); };
        search.onEscapeKey = [this] { dismiss(); };
        setSize(458, 340);
        filter();
    }
    ~SessionPicker() override { list.setModel(nullptr); }
    void resized() override {
        auto a = getLocalBounds().reduced(8);
        auto top = a.removeFromTop(30);
        more.setBounds(top.removeFromRight(32));
        search.setBounds(top.withTrimmedRight(4));
        if (showHidden.isVisible()) showHidden.setBounds(a.removeFromBottom(29));
        a.removeFromTop(5);
        list.setBounds(a);
        noMatch.setBounds(a);
    }
    bool keyPressed(const juce::KeyPress &key) override {
        if (key == juce::KeyPress::escapeKey) {
            dismiss();
            return true;
        }
        if (key.getKeyCode() == juce::KeyPress::F10Key && key.getModifiers().isShiftDown()) {
            int row = list.getSelectedRow();
            if (juce::isPositiveAndBelow(row, getNumRows())) menu(items[filtered[row]], &list);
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
        Session session;
        SessionEntry entry;
        String description, notes;
    };
    Style &style;
    std::function<void(File)> choose;
    Manage manage;
    PresentMenu present;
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
    juce::TextButton more{"···"_js};
    juce::ToggleButton showHidden;
    juce::ListBox list{"Library sessions"};
    juce::Label noMatch;
    void dismiss() {
        if (auto *p = findParentComponentOfClass<juce::CallOutBox>()) p->dismiss();
    }
    void filter() {
        filtered.clear();
        auto q = search.getText().trim();
        for (int i = 0; i < (int)items.size(); ++i)
            if (items[i].entry.matches(items[i].session, q, showHidden.getToggleState())) filtered.push_back(i);
        list.updateContent();
        list.deselectAllRows();
        if (!filtered.empty()) list.selectRow(0);
        noMatch.setVisible(filtered.empty());
        list.repaint();
    }
    int getNumRows() override { return (int)filtered.size(); }
    String getNameForRow(int row) override {
        return juce::isPositiveAndBelow(row, getNumRows()) ? items[filtered[row]].session.title(true) : String{};
    }
    void paintListBoxItem(int row, Graphics &g, int w, int h, bool selected) override {
        if (!juce::isPositiveAndBelow(row, getNumRows())) return;
        auto &item = items[filtered[row]];
        g.fillAll(selected ? style.selection : style.panel);
        g.setColour(item.entry.rendered ? (style.light ? Colour(0xff126238) : Colour(0xff79dc9a)) : style.muted);
        if (item.entry.opened || item.entry.rendered)
            g.fillEllipse(9.f, h * .5f - 3.5f, 7.f, 7.f);
        else
            g.drawEllipse(9.f, h * .5f - 3.5f, 7.f, 7.f, 1.2f);
        auto labelFont = font(14, true);
        g.setFont(item.entry.hidden ? labelFont.italicised() : labelFont);
        g.setColour(style.ink);
        g.drawText(item.session.title(true), 25, 2, w - 33, 21, Justification::centredLeft, true);
        g.setFont(item.entry.hidden ? font(12).italicised() : font(12));
        g.setColour(selected ? style.muted.interpolatedWith(style.ink, .3f) : style.muted);
        if (item.notes.isNotEmpty()) g.drawText(item.notes, 25, 22, w - 33, 16, Justification::centredLeft, true);
        g.drawText(item.description, 25, item.notes.isEmpty() ? 22 : 38, w - 33, 17, Justification::centredLeft, true);
    }
    String getTooltipForRow(int row) override {
        if (!juce::isPositiveAndBelow(row, getNumRows())) return {};
        auto &item = items[filtered[row]];
        return item.session.source.getFullPathName() + "\n" + item.description + "\n" +
               (item.session.error.isNotEmpty() ? item.session.error : displayText(
                item.entry.rendered ? "Rendered" : item.entry.opened ? "Previously opened" : "Unopened"));
    }
    void menu(const Item &item, juce::Component *anchor = nullptr) {
        juce::PopupMenu actions, alternatives;
        auto run = [self = SafePointer<SessionPicker>(this), session = item.session](SessionAction action, int index = 0) {
            if (!self) return;
            auto callback = self->manage;
            self->dismiss();
            callback(session, action, index);
        };
        actions.addItem(TRANS("Rename…"_js), [run] { run(SessionAction::rename); });
        for (int i = 0; i < item.entry.alternatives.size(); ++i)
            alternatives.addItem(item.entry.alternatives[i], true, i == item.entry.active, [run, i] { run(SessionAction::select, i); });
        alternatives.addSeparator();
        alternatives.addItem(TRANS("New alternative…"_js), [run] { run(SessionAction::create); });
        actions.addSubMenu(TRANS("Alternatives"), alternatives);
        actions.addItem(TRANS("Start over"), [run] { run(SessionAction::restart); });
        actions.addSeparator();
        bool hidden = item.entry.hidden;
        actions.addItem(displayText(hidden ? "Show in the list" : "Hide from the list"),
                        [run, hidden] { run(hidden ? SessionAction::restore : SessionAction::hide); });
        actions.addItem(TRANS("Remove from QianZou…"_js), [run] { run(SessionAction::remove); });
        present(actions, anchor);
    }
    void open(int row) {
        if (!juce::isPositiveAndBelow(row, getNumRows())) return;
        auto file = items[filtered[row]].session.source;
        dismiss();
        choose(file);
    }
    void listBoxItemClicked(int row, const juce::MouseEvent &event) override {
        if (!juce::isPositiveAndBelow(row, getNumRows())) return;
        if (event.mods.isPopupMenu()) menu(items[filtered[row]]);
        else open(row);
    }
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
