#pragma once
#include "Style.h"
#include "PlanControls.h"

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
        header->dengHuaQiWindow=[this](bool clip){if(dengHuaQiWindow)dengHuaQiWindow(clip);};
        header->format=[this]{if(names)names();};
        header->openDuiQi = [this] {
            if (openDuiQi)
                openDuiQi();
        };
        table.setHeader(std::move(header));
        auto ids = visibleColumns(saved);
        for (const auto &c : columns) {
            auto flags = (int)juce::TableHeaderComponent::resizable;
            if (std::find(ids.begin(), ids.end(), c.id) != ids.end())
                flags |= juce::TableHeaderComponent::visible;
            const auto title = c.id == output ? "Output name · Format…"_js : c.name;
            int minimum = std::max(39, c.width * 2 / 3);
            String longestReading;
            if (c.id == hpf || c.id == lpf) longestReading = "22000 Hz";
            if (c.id == gain || c.id == zaoYinMen || c.id == xiaoFengQi) longestReading = "-99.9 dB";
            if (c.id == zaoYinMen) longestReading = "-90.0 dB · SC"_js;
            if (longestReading.isNotEmpty())
                minimum = std::max(minimum, 15 + juce::GlyphArrangement::getStringWidthInt(
                    font(11,true,true), longestReading));
            for (String locale : {"en", "es", "zh-Hant"})
                minimum = std::max(minimum, 12 + juce::GlyphArrangement::getStringWidthInt(
                    font(12,true), translatedLabel(locale, title)));
            table.getHeader().addColumn(title, c.id, std::max(c.width, minimum), minimum, 450, flags);
        }
        table.getHeader().setStretchToFitActive(true);
    }
    ~TrackTable() override { table.setModel(nullptr); }
    std::function<void(String)> selected, editType, context;
    std::function<void(String, Column, bool)> change;
    std::function<void(String)> onColumns;
    std::function<void(bool)> dengHuaQiWindow;
    std::function<void()> names, openDuiQi,xiaoGuoQiChuanJieWindow;
    std::function<void(String,bool)> layoutChange;
    std::function<void(String,String,var)> operation;
    void resized() override { table.setBounds(getLocalBounds()); }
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
        rows = trackRows(reviewed, hide);
        table.updateContent();
        table.deselectAllRows();
        int row = 0;
        for (int i = 0; i < (int)rows.size(); ++i)
            if (at(i)->name == prefer) {
                row = i;
                break;
            }
        if (!rows.empty()) table.selectRow(row, false, true);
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
    struct Header : juce::TableHeaderComponent {
        std::function<void()> menu;
        std::function<void(bool)> dengHuaQiWindow;
        std::function<void()> format, openDuiQi;
        void mouseDoubleClick(const juce::MouseEvent &e) override {
            int id=getColumnIdAtX(e.x);
            if((id==dengHuaQi || id==xiaoFengQi) && dengHuaQiWindow)dengHuaQiWindow(id==xiaoFengQi);
            else if (getColumnIdAtX(e.x) == duiQi && openDuiQi)
                openDuiQi();
            else
                TableHeaderComponent::mouseDoubleClick(e);
        }
        void columnClicked(int id, const juce::ModifierKeys &mods) override {
            if (id == output && !mods.isPopupMenu() && format)
                format();
            else
                TableHeaderComponent::columnClicked(id, mods);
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
        if(id==chain && at(row) && xiaoGuoQiChuanJieWindow)xiaoGuoQiChuanJieWindow();
        if(id==channels && at(row) && at(row)->parent.isNotEmpty() && layoutChange)layoutChange(at(row)->name,!at(row)->stereoCopy);
        if (id == duiQi && at(row) && openDuiQi) openDuiQi();
        if (id == output && names)
            names();
        if (id == instrument && at(row) && editType)
            editType(at(row)->name);
    }
    void cellClicked(int row, int id, const juce::MouseEvent &e) override {
        if (e.mods.isPopupMenu() && at(row) && context)
            context(at(row)->name);
        else if (auto *t = at(row); t && processKey(id).isNotEmpty() && operation) {
            auto key = processKey(id);
            if((t->fxCopy&&key!="xiaoGuoQiChuanJie")||(t->parent.isNotEmpty()&&key=="duiQi"))return;
            auto op = t->plan[juce::Identifier(key)];
            if ((key == "duiQi" || key=="dengHuaQi") && !(bool)value(op)["offered"]) return;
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
            return t->plan[juce::Identifier(key)]["reason"].toString();
        if (id == instrument)
            return t->classification.reason + (warningOf(*t,"Version") ? "\n"+warningOf(*t,"Version")->detail : String{}) + (heardDescription(*t).isEmpty() || t->classification.reason.startsWith("Heard:") ? String{} : "\n"+heardDescription(*t)) + " · "_js + String(juce::roundToInt(t->classification.confidence * 100)) +
                   "%\nDouble-click to change type or version";
        if(id==channels && t->parent.isNotEmpty())return "Double-click to switch the copy between mono and stereo";
        if (id == warnings || id == channels) {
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
        case outLevel: {
            auto op = t.plan["gain"];
            auto v = value(op);
            auto mode = v["measure"].toString();
            return String(estimatedOutput(t, maxBoost), 1) + (mode == "LUFS"   ? " LUFS"
                                                              : mode == "PEAK" ? " dBTP"
                                                                               : " RMS");
        }
        case filename:
            return t.parent.isEmpty()?t.name:"└ "_js+t.copyTag+" · "_js+t.sourceName();
        case channels:
            return channelsLabel(t);
        case peak:
            return dbLabel(d["truePeak"]) + " dBTP";
        case level:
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
        if (id == number || id == hunYinQi) return;
        if (auto key = processKey(id); key.isNotEmpty()) {
            auto op = t->plan[juce::Identifier(key)];
            if(t->parent.isNotEmpty() && key=="duiQi"){caption(g,"= v1",a,style.muted);return;}
            if(t->fxCopy && key!="xiaoGuoQiChuanJie"){caption(g,dash,a,style.muted);return;}
            if (!enabled(op) && !(bool)value(op)["offered"] && !op["user"].isObject()) {
                caption(g, dash, a, style.muted);
                return;
            }
            auto box = a.reduced(0, 4);
            g.setColour(op["user"].isObject() ? style.selection : style.raised);
            g.fillRoundedRectangle(box.toFloat(), 3);
            caption(g, opText(key, op, *t, maxBoost), box.reduced(2, 0), enabled(op) ? style.accent : style.muted,
                    11, true, Justification::centred,key!="xiaoGuoQiChuanJie");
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
                if(v.checked && (v.name=="Plosives" || v.name=="Sibilance"))continue;
                auto text = (v.checked ? "✓ "_js : "") + v.name;
                int width = juce::GlyphArrangement::getStringWidthInt(font(12), displayText(text)) + 8;
                caption(g, text, a.removeFromLeft(width), style.severity(v), 12);
                if (a.isEmpty()) break;
            }
        } else {
            auto value = cellText(*t, id);
            bool measured = id==outLevel || id == peak || id == level || (id >= duration && id <= gaps);
            caption(g, value, a,
                    id == peak && (double)t->data["truePeak"] >= -1 ? style.amber
                    : value == dash                                  ? style.muted
                                                                    : fg,
                    measured ? 12 : 13, id == filename, Justification::centredLeft, measured,id==filename || id==output);
        }
    }
    juce::Component *refreshComponentForCell(int row, int id, bool, juce::Component *old) override {
        auto *t = at(row);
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
            cell->setTooltip(op["reason"].toString() + "  Drag to change Tone.");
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
        if (!t || (id != number && id != hunYinQi)) {
            delete old;
            return nullptr;
        }
        auto *b = dynamic_cast<juce::ToggleButton *>(old);
        if (!b) delete old;
        if (!b) b = id == number ? new juce::ToggleButton() : new Switch(style);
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
