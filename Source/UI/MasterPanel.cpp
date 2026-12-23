// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "MasterPanel.h"
#include "ActionMenu.h"
#include "../Localisation.h"
#include "../AppColours.h"
#include "../VST/PluginChain.h"
#include "Meter.h"

MasterPanel::MasterPanel()
    : InsertRack(*this, insertSlotCount, (kInsertsHeight - 14) / insertSlotCount)
{
    setOpaque(true);   // 全面を塗るので、下を合成しなくてよい

    masterLabel.setText("MASTER", juce::dontSendNotification);
    masterLabel.setFont(juce::FontOptions(10.0f).withStyle("Bold"));
    masterLabel.setColour(juce::Label::textColourId, AppColours::textDim);
    masterLabel.setJustificationType(juce::Justification::centred);
    masterLabel.addMouseListener(this, false);   // この上の右クリックでもメニューを出す
    addAndMakeVisible(masterLabel);

    masterFader.setLookAndFeel(&laf);
    masterFader.setSliderStyle(juce::Slider::LinearVertical);
    masterFader.setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
    masterFader.setRange(minDb, maxDb, 0.1);
    masterFader.setValue(0.0, juce::dontSendNotification);
    masterFader.setDoubleClickReturnValue(true, 0.0);
    masterFader.setWantsKeyboardFocus(false);
    masterFader.onValueChange = [this]
    {
        showGain();
        if (onMasterGainChanged) onMasterGainChanged(juce::Decibels::decibelsToGain((float) masterFader.getValue()));
    };
    addAndMakeVisible(masterFader);

    gainLabel.setFont(juce::FontOptions(10.0f));
    gainLabel.setColour(juce::Label::textColourId, AppColours::accent);
    gainLabel.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(gainLabel);
    showGain();

    const auto add = [this](juce::TextButton& b, std::function<void()> click)
    {
        b.setColour(juce::TextButton::buttonColourId,  AppColours::buttonBg);
        b.setColour(juce::TextButton::textColourOffId, AppColours::textDim);
        b.setWantsKeyboardFocus(false);
        b.onClick = std::move(click);
        addAndMakeVisible(b);
    };
    peakResetBtn.setButtonText("RESET");
    add(peakResetBtn, [this] { resetPeakHold(); });
    add(collapseBtn,  [this] { setCollapsed(!collapsed); });
    showState();
}

MasterPanel::~MasterPanel()
{
    masterFader.setLookAndFeel(nullptr);
    if (pluginChain) pluginChain->onChainChanged = nullptr;
}

void MasterPanel::setPluginChain(PluginChain* chain)
{
    if (pluginChain) pluginChain->onChainChanged = nullptr;
    pluginChain = chain;
    setRackChain(chain);
    const auto rebuild = [safe = juce::Component::SafePointer<MasterPanel>(this)]
    {
        if (safe == nullptr) return;
        safe->rebuildChips();
        safe->resized();
        safe->repaint();
    };
    if (pluginChain) pluginChain->onChainChanged = [rebuild] { juce::MessageManager::callAsync(rebuild); };
    rebuild();
}

// ── 値と表示の切り替え ──────────────────────────────────────────────

void MasterPanel::setCollapsed(bool v)
{
    if (collapsed == v) return;
    collapsed = v;
    if (onCollapseToggled) onCollapseToggled(collapsed);
    showState();
}

void MasterPanel::setInsertSlotsVisible(bool v)
{
    if (insertSlotsVisible == v) return;
    insertSlotsVisible = v;
    showState();
    if (onInsertSlotsVisibilityChanged) onInsertSlotsVisibilityChanged(v);
}

void MasterPanel::showState()
{
    for (auto* c : std::initializer_list<juce::Component*> { &masterLabel, &masterFader, &gainLabel, &peakResetBtn })
        c->setVisible(!collapsed);
    collapseBtn.setButtonText(collapsed ? ">" : "<");
    collapseBtn.setTooltip(collapsed ? tr(u8"マスターパネルを展開") : tr(u8"マスターパネルを折りたたむ"));
    resized();
    repaint();
}

void MasterPanel::setLevels(float pL, float pR, float vL, float vR, float hL, float hR)
{
    const auto same = [](float a, float b) { return std::abs(a - b) < 0.3f; };   // 見て分からない差は描き直さない
    if (same(pL, peakLdb) && same(pR, peakRdb) && same(vL, vuLdb) && same(vR, vuRdb) && same(hL, holdLdb) && same(hR, holdRdb))
        return;
    peakLdb = pL; peakRdb = pR;
    vuLdb   = vL; vuRdb   = vR;
    holdLdb = hL; holdRdb = hR;
    repaint();
}

void MasterPanel::showGain()
{
    gainLabel.setText(juce::String(masterFader.getValue(), 1) + " dB", juce::dontSendNotification);
}

void MasterPanel::setGainDb(double db)
{
    masterFader.setValue(db, juce::dontSendNotification);
    showGain();
}

void MasterPanel::resetPeakHold()
{
    holdLdb = holdRdb = -96.0f;
    if (onResetPeakHold) onResetPeakHold();   // エンジンが覚えている値も消す
    repaint();
}

// ── 配置 ────────────────────────────────────────────────────────────

MasterPanel::Column MasterPanel::column() const
{
    constexpr int labels = 24, bottom = 52, gap = 6;   // 「PEAK」と「L R」/ 数値と RESET / 「OK」との間
    const int y    = (insertSlotsVisible ? insertsArea().getBottom() : kTop) + 8;
    const int clip = getHeight() - bottom - kClipHeight;
    return { y, y + labels, juce::jmax(40, clip - gap - y - labels), clip };
}

int MasterPanel::groupX(int group) const
{
    constexpr int pair = kMeterWidth * 2 + kMeterGap;
    const int x = (getWidth() - (pair * 2 + kFaderWidth + kGroupGap * 2)) / 2;
    return group == 0 ? x : group == 1 ? x + pair + kGroupGap : x + pair + kFaderWidth + kGroupGap * 2;
}

void MasterPanel::resized()
{
    collapseBtn.setBounds(collapsed ? (getWidth() - 18) / 2 : 6, 6, 18, 18);
    if (chipsShown()) placeChips(insertsArea(), kInsertsHeight);
    else              hideChips();
    if (collapsed) return;

    const auto c = column();
    masterLabel .setBounds(0, 4, getWidth(), 18);
    masterFader .setBounds(groupX(1), c.top, kFaderWidth, c.height);
    gainLabel   .setBounds(0, getHeight() - 50, getWidth(), 16);
    peakResetBtn.setBounds(6, getHeight() - 26, getWidth() - 12, 20);
}

// ── 描画 ────────────────────────────────────────────────────────────

void MasterPanel::paint(juce::Graphics& g)
{
    g.fillAll(AppColours::headerBg);
    g.setColour(AppColours::separator);
    g.drawLine(0.0f, 0.0f, 0.0f, (float) getHeight(), 1.0f);

    if (collapsed) { drawCollapsed(g); return; }
    drawPair(g, "PEAK", groupX(0), peakLdb, peakRdb, holdLdb, holdRdb);
    drawPair(g, "VU",   groupX(2), vuLdb, vuRdb, -96.0f, -96.0f);
    drawClip(g);
    if (insertSlotsVisible) paintRack(g);
}

void MasterPanel::drawMeter(juce::Graphics& g, juce::Rectangle<int> b, float db, float holdDb)
{
    MeterDraw::drawVertical(g, b, db, holdDb, vuReferenceLevel, minDb, maxDb);
}

void MasterPanel::drawPair(juce::Graphics& g, const char* title, int x, float left, float right, float holdLeft, float holdRight)
{
    const auto c = column();
    const int x2 = x + kMeterWidth + kMeterGap;
    g.setColour(AppColours::textDim);
    g.setFont(juce::FontOptions(9.0f));
    g.drawText(title, x, c.labels, kMeterWidth * 2 + kMeterGap, 12, juce::Justification::centred);
    g.drawText("L", x,  c.labels + 13, kMeterWidth, 9, juce::Justification::centred);
    g.drawText("R", x2, c.labels + 13, kMeterWidth, 9, juce::Justification::centred);
    drawMeter(g, { x,  c.top, kMeterWidth, c.height }, left,  holdLeft);
    drawMeter(g, { x2, c.top, kMeterWidth, c.height }, right, holdRight);
}

// 折りたたみ中: 縦書きの MASTER と細いメーター 4 本
void MasterPanel::drawCollapsed(juce::Graphics& g)
{
    const auto c = column();
    const juce::String title = "MASTER";
    constexpr int line = 12;
    const int y = c.top - 6 - title.length() * line;
    g.setColour(AppColours::textDim.withAlpha(0.6f));
    g.setFont(juce::FontOptions(10.0f).withStyle("Bold"));
    if (y >= kTop)   // ボタンに重ならない時だけ
        for (int i = 0; i < title.length(); ++i)
            g.drawText(title.substring(i, i + 1), 0, y + i * line, getWidth(), line, juce::Justification::centred);

    constexpr int bar = 3, gap = 1, groups = 3;
    const int x = (getWidth() - (bar * 4 + gap * 2 + groups)) / 2, vu = x + bar * 2 + gap + groups;
    drawMeter(g, { x,              c.top, bar, c.height }, peakLdb, holdLdb);
    drawMeter(g, { x + bar + gap,  c.top, bar, c.height }, peakRdb, holdRdb);
    drawMeter(g, { vu,             c.top, bar, c.height }, vuLdb,   -96.0f);
    drawMeter(g, { vu + bar + gap, c.top, bar, c.height }, vuRdb,   -96.0f);
}

// 0 dBFS に届いたら RESET するまで赤
void MasterPanel::drawClip(juce::Graphics& g)
{
    const bool clipped = juce::jmax(holdLdb, holdRdb) >= MeterDraw::kRedDb;
    const juce::Rectangle<int> area(6, column().clip, getWidth() - 12, kClipHeight);
    g.setColour(clipped ? AppColours::meterRed : AppColours::buttonBg);
    g.fillRoundedRectangle(area.toFloat(), 2.0f);
    g.setColour(clipped ? juce::Colours::white : AppColours::textDim);
    g.setFont(juce::FontOptions(9.0f));
    g.drawText(clipped ? "CLIP!" : "OK", area, juce::Justification::centred);
}

// ── マウス ──────────────────────────────────────────────────────────

void MasterPanel::mouseDown(const juce::MouseEvent& e)
{
    if (!e.mods.isRightButtonDown())
    {
        pressChip(e);
        return;
    }
    const bool onTitle = (e.eventComponent == this || e.eventComponent == &masterLabel) && e.y < kTop;
    if (onTitle) showSlotsMenu(e.getScreenPosition());
    else         chipMenu(e);
}

void MasterPanel::mouseDrag(const juce::MouseEvent& e) { dragChip(e); }
void MasterPanel::mouseUp(const juce::MouseEvent&)     { releaseChip(); }

void MasterPanel::showSlotsMenu(juce::Point<int> screen)
{
    ActionMenu m;
    m.add(tr(u8"INS スロットを表示"),   [this] { setInsertSlotsVisible(true); },  true, insertSlotsVisible);
    m.add(tr(u8"INS スロットを非表示"), [this] { setInsertSlotsVisible(false); }, true, !insertSlotsVisible);
    m.showAt(*this, screen);
}
