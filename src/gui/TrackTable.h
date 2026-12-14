#pragma once
#include "Style.h"
#include "PlanControls.h"
#include <algorithm>
#include <functional>

namespace qianzou::ui {
class TrackTable final : public juce::Component, private juce::TableListBoxModel {
  public:
    TrackTable(Style &s, const Review &r, const String &saved, double limit)
        : style(s), reviewed(r), maxBoost(limit) {
        addAndMakeVisible(table);
        table.setModel(this);
        table.setRowHeight(29);
        table.setHeaderHeight(29);
        table.setMultipleSelectionEnabled(true);
        auto header = std::make_unique<Header>();
        header->menu = [this] { columnMenu().showMenuAsync(juce::PopupMenu::Options().withParentComponent(this)); };
        header->showProcess = [this] { if (showProcess) showProcess(); };
        header->editor = [this](int id) { if (columnEditor) columnEditor(id); };
        header->format.onClick = [this] { if (names) names(); };
        table.setHeader(std::move(header));
        auto ids = visibleColumns(saved);
        for (const auto &c : columns) {
            auto flags = (int)juce::TableHeaderComponent::resizable;
            if (std::find(ids.begin(), ids.end(), c.id) != ids.end())
                flags |= juce::TableHeaderComponent::visible;
            const auto title = c.name + (hasColumnEditor(c.id) ? " ▸"_js : String{});
            int minimum = std::max(39, c.width * 2 / 3);
            String longestReading;
            if (c.id == hpf || c.id == lpf) longestReading = "22000 Hz";
            if (c.id == gain || c.id == zaoYinMen || c.id == xiaoFengQi) longestReading = "-99.9 dB";
            if (c.id == zaoYinMen) longestReading = "-90.0 dB · SC"_js;
            if (longestReading.isNotEmpty())
                minimum = std::max(minimum, 15 + juce::GlyphArrangement::getStringWidthInt(
                    font(11,true,true), longestReading));
            minimum = std::max(minimum, (c.id == output ? 86 : 12) + juce::GlyphArrangement::getStringWidthInt(font(12,true), title));
            if (c.id == channels) minimum = std::max(minimum, 118);
            table.getHeader().addColumn(title, c.id, std::max(c.width, minimum), minimum, 450, flags);
        }
        table.getHeader().setStretchToFitActive(true);
    }
    ~TrackTable() override { table.setModel(nullptr); }
    std::function<void(String)> selected, editType, context;
    std::function<void(String, Column, bool)> change;
    std::function<void(String)> onColumns;
    std::function<void(int)> columnEditor;
    std::function<void()> showProcess;
    std::function<void(String, String)> rename;
    std::function<void(const WarningRow &, bool)> toggleWarning;
    std::function<void()> names, openDuiQi,xiaoGuoQiChuanJieWindow;
    std::function<void(String,bool)> layoutChange;
    std::function<void(String,String,var)> operation;
    void resized() override { table.setBounds(getLocalBounds()); }
    void refreshReadings() { table.updateContent(); table.repaint(); }
    void paintOverChildren(Graphics &g) override {
        if (rows.empty() && !reviewed.tracks.empty())
            caption(g, "No tracks in this view. Show inactive tracks or use Library ▾ to restore tracks."_js,
                    getLocalBounds().withTrimmedTop(30).reduced(12), style.muted, 14, false,
                    Justification::centred);
    }
    const Track *at(int row) const {
        if (!juce::isPositiveAndBelow(row, (int)rows.size())) return nullptr;
        auto index = rows[row];
        return juce::isPositiveAndBelow(index, (int)reviewed.tracks.size()) ? &reviewed.tracks[index] : nullptr;
    }
    void rebuild(bool hide, const String &prefer) {
        juce::ScopedValueSetter guard(updating, true);
        const int previousRow = table.getSelectedRow();
        const auto *previousTrack = at(previousRow);
        const bool wasPreferred = previousTrack && previousTrack->name == prefer && table.getNumSelectedRows() == 1;
        rows = trackRows(reviewed, hide);
        table.updateContent();
        int row = 0;
        bool keepSelection = false;
        for (int i = 0; i < (int)rows.size(); ++i)
            if (at(i)->name == prefer) {
                row = i;
                keepSelection = wasPreferred && previousRow == row;
                break;
            }
        const auto *view = table.getViewport();
        const int rowY = row * table.getRowHeight() - view->getViewPositionY();
        const bool inView = rowY >= 0 && rowY + table.getRowHeight() < view->getMaximumVisibleHeight();
        // A deselect/select pair rebinds every visible cell twice.
        if (!inView || !keepSelection) {
            table.deselectAllRows();
            if (!rows.empty()) table.selectRow(row, false, true);
        }
        table.repaint();
        if (selected) selected(rows.empty() ? String{} : at(row)->name);
    }
    StringArray pickedForMenu(const String &clicked) const {
        StringArray out;
        auto rowsSelected = table.getSelectedRows();
        for (int n = 0; n < rowsSelected.size(); ++n)
            if (auto *t = at(rowsSelected[n]))
                out.add(t->name);
        return out.contains(clicked) ? out : StringArray{clicked};
    }
    juce::PopupMenu columnMenu() {
        juce::PopupMenu menu;
        auto self = juce::Component::SafePointer<TrackTable>(this);
        auto &head = table.getHeader();
        menu.addItem("Default columns", [self] {
            if (self) self->setColumns(visibleColumns({}));
        });
        menu.addSeparator();
        for (const auto &c : columns) {
            bool on = head.isColumnVisible(c.id);
            menu.addItem(c.name, !on || head.getNumColumns(true) > 1, on, [self, id = c.id, on] {
                if (self) {
                    self->table.getHeader().setColumnVisible(id, !on);
                    self->saveColumns();
                }
            });
        }
        return menu;
    }

  private:
    struct Header : juce::TableHeaderComponent, private juce::TableHeaderComponent::Listener {
        std::function<void()> menu, showProcess;
        std::function<void(int)> editor;
        juce::TextButton format{"Format…"_js};
        Header() {
            getProperties().set("englishTitles", true);
            addAndMakeVisible(format);
            addListener(this);
        }
        ~Header() override { removeListener(this); }
        void positionFormat() {
            int index = getIndexOfColumnId(output, true);
            format.setVisible(index >= 0);
            if (index >= 0) format.setBounds(getColumnPosition(index).removeFromRight(72).reduced(3));
        }
        void tableColumnsChanged(juce::TableHeaderComponent *) override { positionFormat(); }
        void tableColumnsResized(juce::TableHeaderComponent *) override { positionFormat(); }
        void tableSortOrderChanged(juce::TableHeaderComponent *) override {}
        void resized() override { TableHeaderComponent::resized(); positionFormat(); }
        void mouseDoubleClick(const juce::MouseEvent &e) override {
            int id = getColumnIdAtX(e.x);
            if (!e.mods.isPopupMenu() && hasColumnEditor(id) && editor) editor(id);
            else TableHeaderComponent::mouseDoubleClick(e);
        }
        void columnClicked(int id, const juce::ModifierKeys &mods) override {
            if (!mods.isPopupMenu() && processKey(id).isNotEmpty() && showProcess) showProcess();
            else TableHeaderComponent::columnClicked(id, mods);
        }
        void showColumnChooserMenu(int) override {
            if (menu) menu();
        }
    };
    struct DengHuaQiCell final : juce::Component, juce::SettableTooltipClient {
        explicit DengHuaQiCell(Style &s) : style(s) {}
        Style &style;
        std::function<void(const juce::MouseEvent &, bool, int)> done;
        std::function<void(Graphics&)> draw;
        int start = 100, amount = 100;
        bool dragging = false;
        void mouseDown(const juce::MouseEvent &) override {
            amount = start;
            dragging = false;
        }
        void mouseDrag(const juce::MouseEvent &e) override {
            dragging = e.mouseWasDraggedSinceMouseDown();
            amount =
                (int)dengHuaQiParameter("tone", start + e.getDistanceFromDragStartX() - e.getDistanceFromDragStartY());
            repaint();
        }
        void mouseUp(const juce::MouseEvent &e) override {
            auto callback = done;
            bool changed = dragging;
            dragging = false;
            repaint();
            if (callback)
                callback(e, changed, amount);
        }
        void paint(Graphics &g) override {
            if (!dragging && draw)
                draw(g);
            if (dragging) {
                g.fillAll(style.selection);
                caption(g, String(amount) + " %", getLocalBounds(), style.accent, 12, true,
                        Justification::centred);
            }
        }
    };
    struct ProcessButton final : juce::Button {
        ProcessButton() : juce::Button({}) { setMouseCursor(juce::MouseCursor::PointingHandCursor); }
        std::function<void(Graphics &)> draw;
        std::function<void()> popup, open;
        void mouseDoubleClick(const juce::MouseEvent &e) override {
            if (!e.mods.isPopupMenu() && open) open();
        }
        void mouseDown(const juce::MouseEvent &e) override {
            if (e.mods.isPopupMenu() && popup) popup();
            else juce::Button::mouseDown(e);
        }
        void paintButton(Graphics &g, bool over, bool down) override {
            if (draw) draw(g);
            if (hasKeyboardFocus(false) || over || down) {
                g.setColour(findColour(juce::TextButton::textColourOnId));
                g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(3, 4), 3, 1);
            }
        }
    };
    struct OutputLabel final : juce::Label {
        std::function<void()> select, popup;
        void mouseDown(const juce::MouseEvent &e) override {
            if (e.mods.isPopupMenu() && popup) { popup(); return; }
            if (select) select();
            juce::Label::mouseDown(e);
        }
    };
    struct Switch : juce::ToggleButton {
        Style &style;
        explicit Switch(Style &s) : style(s) {}
        void paintButton(Graphics &g, bool over, bool) override {
            auto a = getLocalBounds().withSizeKeepingCentre(27, 14).toFloat();
            auto on = getToggleState();
            g.setColour(on ? style.accent : style.line);
            g.fillRoundedRectangle(a, 7);
            g.setColour(on ? style.bg : style.muted);
            g.fillEllipse(on ? a.getRight() - 12 : a.getX() + 2, a.getY() + 2, 10, 10);
            if (over || hasKeyboardFocus(false)) {
                g.setColour(style.ink);
                g.drawRoundedRectangle(a.expanded(1), 8, 1);
            }
        }
    };
    Style &style;
    const Review &reviewed;
    double maxBoost;
    std::vector<int> rows;
    juce::TableListBox table{"Tracks"};
    bool updating = false;
    void setColumns(const std::vector<int> &ids) {
        for (const auto &c : columns)
            table.getHeader().setColumnVisible(c.id, std::find(ids.begin(), ids.end(), c.id) != ids.end());
        saveColumns();
    }
    void saveColumns() {
        std::vector<int> ids;
        for (const auto &c : columns)
            if (table.getHeader().isColumnVisible(c.id)) ids.push_back(c.id);
        if (onColumns) onColumns(encodeColumns(ids));
    }
    int getNumRows() override { return (int)rows.size(); }
    void selectedRowsChanged(int row) override {
        if (!updating && selected) selected(at(row) ? at(row)->name : String{});
    }
    void returnKeyPressed(int row) override {
        if (at(row) && editType) editType(at(row)->name);
    }
    void cellDoubleClicked(int row, int id, const juce::MouseEvent &) override {
        if(id==chain && at(row) && processState(*at(row), id) != ProcessState::unavailable && xiaoGuoQiChuanJieWindow)xiaoGuoQiChuanJieWindow();
        if(id==channels && at(row) && at(row)->parent.isNotEmpty() && layoutChange)layoutChange(at(row)->name,!at(row)->stereoCopy);
        if (id == duiQi && at(row) && processState(*at(row), id) != ProcessState::unavailable && openDuiQi) openDuiQi();
        if (id == output)
            if (auto *label = dynamic_cast<juce::Label *>(table.getCellComponent(output, row))) label->showEditor();
        if (id == instrument && at(row) && editType)
            editType(at(row)->name);
    }
    void cellClicked(int row, int id, const juce::MouseEvent &e) override {
        if (e.mods.isPopupMenu() && at(row) && context)
            context(at(row)->name);
        else toggleCell(row, id);
    }
    void selectAndToggle(int row, int id) {
        table.selectRow(row);
        toggleCell(row, id);
    }
    void toggleCell(int row, int id) {
        if (auto *t = at(row); t && id == channels && toggleWarning) {
            if (auto *w = channelProposal(*t)) toggleWarning({t->name, t->classification.label(), *w}, !w->checked);
        }
        else if (auto *t = at(row); t && processState(*t, id) != ProcessState::unavailable && operation) {
            auto key = processKey(id);
            if (id == hum && toggleWarning) {
                if (auto *w = warningOf(*t, "Hum")) toggleWarning({t->name, t->classification.label(), *w}, !w->checked);
                return;
            }
            auto op = t->plan[juce::Identifier(key)];

            auto u = op["user"].clone();
            if (!u.isObject())
                u = object();
            bool target = !enabled(op);
            if (target == (bool)op["proposed"]["enabled"])
                u.getDynamicObject()->removeProperty("enabled");
            else
                put(u, "enabled", target);
            if (!u.getDynamicObject()->getProperties().size())
                u = var{};
            operation(t->name, key, u);
        }
    }
    void backgroundClicked(const juce::MouseEvent& e)override{if(e.mods.isPopupMenu()&&context)context({});}
    String getCellTooltip(int row, int id) override {
        auto *t = at(row);
        if (!t)
            return {};
        if (auto key = processKey(id); key.isNotEmpty())
            return t->plan[juce::Identifier(key)]["reason"].toString() +
                   (processState(*t,id) == ProcessState::edited ? "\n" + displayText("Changed from the proposal") : String{});
        if (id == outLevel) return displayText(outReading(*t, reviewed, maxBoost).reason);
        if (id == instrument)
            return t->classification.reason + (warningOf(*t,"Version") ? "\n"+warningOf(*t,"Version")->detail : String{}) + (heardDescription(*t).isEmpty() || t->classification.reason.startsWith("Heard:") ? String{} : "\n"+heardDescription(*t)) + " · "_js + String(juce::roundToInt(t->classification.confidence * 100)) +
                   "%\nDouble-click to change type or version";
        if(id==channels && t->parent.isNotEmpty())return "Double-click to switch the copy between mono and stereo";
        if (id == channels)
            if (auto *w = channelProposal(*t)) return w->detail;
        if (id == warnings) {
            StringArray lines;
            for (auto &w : t->warnings)
                lines.add(w.name + " · "_js + w.detail);
            return lines.joinIntoString("\n");
        }
        if (id == filename) return t->sourceName();
        return cellText(*t, id);
    }
    String cellText(const Track &t, int id) const {
        auto &d = t.data;
        switch (id) {
        case outLevel:
            return dbLabel(outReading(t, reviewed, maxBoost).level) + " " + levelUnit(t);
        case filename:
            return t.parent.isEmpty()?t.name:"└ "_js+t.copyTag+" · "_js+t.sourceName();
        case channels:
            return channelsLabel(t);
        case peak:
            return dbLabel(d["truePeak"]) + " dBTP";
        case level:
            return dbLabel(measuredLevel(t)) + " " + levelUnit(t);
        case activeRms:
            return dbLabel(d["rms"]) + " RMS";
        case samplePeak:
            return dbLabel(d["samplePeak"]) + " dBFS";
        case lufs:
            return dbLabel(d["lufs"]);
        case activity:
            return String((double)d["activity"], 1) + "%";
        case gaps:
            return dbLabel(d["gap"]) + " dB";
        case duration:
            return timeLabel(seconds(d));
        case format:
            return formatLabel(d);
        case plan: {
            auto p = plannedActions(t);
            return p.isEmpty() ? dash : p;
        }
        case output:
            return outputLabel(t);
        case hum:
            if ((int)d["humHz"])
                return unitLabel(d["humHz"], " Hz");
            break;
        case dc:
            if (warningOf(t, "DC")) return "DC";
            break;
        default:
            break;
        }
        return dash;
    }
    void paintRowBackground(Graphics &g, int row, int w, int h, bool active) override {
        g.fillAll(active ? style.selection : row % 2 ? style.bg : style.panel);
        g.setColour(style.line.withAlpha(.45f));
        g.fillRect(0, h - 1, w, 1);
    }
    void paintCell(Graphics &g, int row, int id, int w, int h, bool) override {
        auto *t = at(row);
        if (!t) return;
        Rectangle<int> a(5, 0, std::max(0, w - 9), h);
        auto fg = t->enabled ? style.ink : style.muted;
        if (id == number || id == hunYinQi || (id == output && t->output.isNotEmpty()) ||
            (id == dc && processState(*t, dc) != ProcessState::unavailable)) return;
        if (auto key = processKey(id); key.isNotEmpty()) {
            auto op = t->plan[juce::Identifier(key)];
            if(t->parent.isNotEmpty() && key=="duiQi"){caption(g,"= v1",a,style.muted);return;}
            if(t->fxCopy && key!="xiaoGuoQiChuanJie"){caption(g,dash,a,style.muted);return;}
            auto state = processState(*t, id);
            if (state == ProcessState::unavailable) { caption(g, dash, a, style.muted); return; }
            auto box = a.reduced(0, 4);
            bool on = state != ProcessState::off, filled = state == ProcessState::edited;
            g.setColour(filled ? style.accent : style.raised);
            g.fillRoundedRectangle(box.toFloat(), 3);
            g.setColour(on ? style.accent : style.line);
            g.drawRoundedRectangle(box.toFloat().reduced(.5f), 3, 1);
            caption(g, opText(key, op, *t, maxBoost), box.reduced(2, 0), filled ? style.bg : on ? style.accent : style.muted,
                    11, true, Justification::centred,key!="xiaoGuoQiChuanJie");
        } else if (id == channels && channelProposal(*t)) {
            auto box = a.reduced(0, 4);
            bool on = channelProposal(*t)->checked;
            g.setColour(on ? style.accent : style.line);
            g.drawRoundedRectangle(box.toFloat().reduced(.5f), 3, 1);
            caption(g, channelActionLabel(*t, *channelProposal(*t)), box, on ? style.accent : style.muted, 12, true, Justification::centred);
        } else if (id == instrument) {
            auto &c = t->classification;
            auto &f = types()[c.type].family;
            typeIcon(g, types()[c.type], a.removeFromLeft(18).withSizeKeepingCentre(17, 17).toFloat(),
                     style.family(f));
            a.removeFromLeft(3);
            if (c.confidence < .75 || warningOf(*t,"Type") || warningOf(*t,"Sample?") || t->heardVersion.isNotEmpty()) caption(g, "?", a.removeFromRight(11), style.amber, 15, true);
            caption(g, c.label(), a, fg, 13);
        } else if (id == warnings) {
            if (t->warnings.empty()) {
                caption(g, dash, a, style.muted);
                return;
            }
            for (auto &v : t->warnings) {
                if(v.checked && (v.name=="Plosives" || v.name=="Sibilance" || v.name=="Dynamics"))continue;
                auto text = (v.checked ? "✓ "_js : "") + v.name;
                int width = juce::GlyphArrangement::getStringWidthInt(font(12), displayText(text)) + 8;
                caption(g, text, a.removeFromLeft(width), style.severity(v), 12);
                if (a.isEmpty()) break;
            }
        } else {
            auto value = cellText(*t, id);
            bool measured = id==outLevel || id == peak || id == level || (id >= duration && id <= gaps);
            caption(g, value, a,
                    (id == peak && (double)t->data["truePeak"] >= -1) ||
                    (id == outLevel && outReading(*t, reviewed, maxBoost).reason.isNotEmpty()) ? style.amber
                    : value == dash                                  ? style.muted
                                                                    : fg,
                    measured ? 12 : 13, id == filename, Justification::centredLeft, measured,id==filename || id==output);
        }
    }
    juce::Component *refreshComponentForCell(int row, int id, bool, juce::Component *old) override {
        auto *t = at(row);
        if (t && id == output && t->output.isNotEmpty()) {
            auto *label = dynamic_cast<OutputLabel *>(old);
            if (!label) { delete old; label = new OutputLabel(); }
            label->select = [this, row] { table.selectRow(row); };
            label->popup = [this, name = t->name] { if (context) context(name); };
            if (label->isBeingEdited() && label->getName() != t->name) label->hideEditor(true);
            label->setName(t->name);
            label->setTitle("Output name " + t->name);
            label->getProperties().set("verbatim", true);
            label->setEditable(false, true);
            label->setFont(font(13));
            label->setColour(juce::Label::textColourId, t->handName.isNotEmpty() ? style.accent : style.ink);
            if (!label->isBeingEdited()) label->setText(t->output, juce::dontSendNotification);
            label->onEditorShow = [this, row] { table.selectRow(row); };
            label->onTextChange = [this, label, name = t->name] {
                if (rename) rename(name, label->getText().trim());
            };
            return label;
        }
        if (t && !t->fxCopy && id == dengHuaQi && (bool)value(t->plan["dengHuaQi"])["offered"]) {
            auto *cell = dynamic_cast<DengHuaQiCell *>(old);
            if (!cell) {
                delete old;
                cell = new DengHuaQiCell(style);
            }
            auto op = t->plan["dengHuaQi"];
            cell->start = (int)value(op)["tone"];
            cell->setTitle("EQ Tone " + String(cell->start) + " %");
            cell->draw = [this, cell, row](Graphics &g) {
                paintCell(g, row, dengHuaQi, cell->getWidth(), cell->getHeight(), table.isRowSelected(row));
            };
            cell->setTooltip(getCellTooltip(row, id) + "  Drag to change Tone.");
            cell->done = [this, row, name = t->name, op](const juce::MouseEvent &e, bool dragged, int amount) {
                auto u = op["user"].clone();
                if (!u.isObject())
                    u = object();
                if (e.mods.isPopupMenu()) {
                    if (context)
                        context(name);
                    return;
                }
                table.selectRow(row);
                if (dragged) {
                    put(u, "tone", amount);
                    if (operation)
                        operation(name, "dengHuaQi", u);
                } else
                    cellClicked(row, dengHuaQi, e);
            };
            return cell;
        }
        if (t && id != dc && (processState(*t, id) != ProcessState::unavailable ||
                               (id == channels && channelProposal(*t)))) {
            auto *button = dynamic_cast<ProcessButton *>(old);
            if (!button) { delete old; button = new ProcessButton(); }
            auto key = processKey(id);
            const auto *proposal = channelProposal(*t);
            auto label = id == channels ? channelActionLabel(*t, *proposal) : opText(key, t->plan[juce::Identifier(key)], *t, maxBoost);
            button->setButtonText(label);
            button->setTitle(t->name + " " + (id == channels ? String("Channels") : stageName(key)) + " " + label);
            button->setToggleState(id == channels ? proposal->checked : enabled(t->plan[juce::Identifier(key)]),
                                   juce::dontSendNotification);
            button->setTooltip(getCellTooltip(row, id));
            button->draw = [this, row, id, button](Graphics &g) {
                paintCell(g, row, id, button->getWidth(), button->getHeight(), table.isRowSelected(row));
            };
            button->onClick = [this, row, id] { selectAndToggle(row, id); };
            button->popup = [this, name = t->name] { if (context) context(name); };
            button->open = [this, row, id] {
                if ((id == chain || id == duiQi) && columnEditor) {
                    table.selectRow(row);
                    columnEditor(id);
                }
            };
            return button;
        }
        if (!t || (id != number && id != hunYinQi && (id != dc || processState(*t, dc) == ProcessState::unavailable))) {
            delete old;
            return nullptr;
        }
        auto *b = dynamic_cast<juce::ToggleButton *>(old);
        if (!b) delete old;
        if (!b) b = id == hunYinQi ? new Switch(style) : new juce::ToggleButton();
        if (id == dc) {
            b->setButtonText("DC");
            b->setTitle("DC " + t->name);
            b->setTooltip(getCellTooltip(row,id));
            auto op = t->plan["dc"];
            b->setToggleState(enabled(op), juce::dontSendNotification);
            b->onClick = [this, row] { selectAndToggle(row, dc); };
            return b;
        }
        String name = t->name;
        if (id == number) b->setButtonText(numberLabel(*t));
        b->setTitle((id == number ? "Include " : "Mixer · "_js) + name);
        b->setTooltip(id == number ? "Include this track in the plan" : "Include this track in the mixer");
        b->setToggleState(id == number ? t->enabled : t->hunYinQi, juce::dontSendNotification);
        b->onClick = [this, row, id, b, name] {
            // Selecting a row can recycle this button and replace its callback.
            auto callback = change;
            auto trackName = name;
            auto column = (Column)id;
            bool on = b->getToggleState();
            table.selectRow(row);
            if (callback) callback(trackName, column, on);
        };
        return b;
    }
};
} // namespace qianzou::ui
