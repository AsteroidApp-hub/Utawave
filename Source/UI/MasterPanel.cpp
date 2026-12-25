// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "MasterPanel.h"
#include "ActionMenu.h"
#include "../Localisation.h"
#include "../AppColours.h"
#include "../VST/PluginChain.h"
#include "Meter.h"

namespace
{
constexpr int capHalf = 18;
const juce::Colour panel { 0xff232529 }, muted { 0xffaeb3ba }, orange { 0xffff9c56 };
}

class MasterPanel::MasterLookAndFeel final : public UtawaveLookAndFeel
{
public:
    int getSliderThumbRadius(juce::Slider&) override { return capHalf; }

    void drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float, float,
                          juce::Slider::SliderStyle, juce::Slider& slider) override
    {
        const int centre = x + w / 2;
        g.setColour(juce::Colour(0xff101113));
        g.fillRect(centre - 2, y, 4, h);
        g.setColour(juce::Colour(0xff404248));
        g.fillRect(centre + 2, y, 1, h);

        const auto cap = juce::Rectangle<float>(30, 2 * capHalf - 1).withCentre({ (float) centre, pos });
        juce::ColourGradient surface(juce::Colour(0xff595c61), 0, cap.getY(),
                                     juce::Colour(0xff242529), 0, cap.getBottom(), false);
        surface.addColour(0.12, juce::Colour(0xff393c40));
        surface.addColour(0.49, juce::Colour(0xff2f3135));
        surface.addColour(0.51, panel);
        surface.addColour(0.90, juce::Colour(0xff36383c));
        g.setGradientFill(surface);
        g.fillRoundedRectangle(cap, 2);
        g.setColour(slider.isMouseOverOrDragging() ? muted : juce::Colour(0xff101115));
        g.drawRoundedRectangle(cap, 2, 1);
        g.setColour(juce::Colour(0xff85868a));
        g.drawLine(cap.getX() + 1, cap.getY() + 1, cap.getRight() - 1, cap.getY() + 1);
        g.setColour(orange);
        g.fillRect(cap.getX(), pos - 1, cap.getWidth(), 2.0f);
    }

    void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour& colour, bool over, bool down) override
    {
        const bool control = b.getComponentID() == "reset" || b.getComponentID() == "collapse";
        const auto fill = control ? panel : colour.isTransparent() ? juce::Colour(0xff1c1e21) : colour;
        g.fillAll(down ? fill.darker() : over ? fill.brighter(0.12f) : fill);
    }

    void drawButtonText(juce::Graphics& g, juce::TextButton& b, bool over, bool) override
    {
        auto area = b.getLocalBounds().reduced(5, 0);
        g.setFont(juce::FontOptions(11.0f));
        g.setColour(over ? juce::Colours::white : muted);
        if (b.getComponentID() == "collapse")
        {
            const float x = b.getWidth() * 0.5f, y = b.getHeight() * 0.5f;
            const float dx = b.getButtonText() == "<" ? 2.0f : -2.0f;
            g.drawLine(x + dx, y - 4, x - dx, y, 1.3f);
            g.drawLine(x - dx, y, x + dx, y + 4, 1.3f);
        }
        else if (b.getComponentID() == "reset")
            g.drawText(b.getButtonText(), area, juce::Justification::centred);
        else if (b.getButtonText() == "+" && b.getComponentID().isNotEmpty())
        {
            g.drawText(b.getComponentID(), area, juce::Justification::centredLeft);
            g.setFont(juce::FontOptions(14.0f));
            g.drawText("+", area, juce::Justification::centredRight);
        }
        else
        {
            g.setColour(b.findColour(juce::TextButton::textColourOffId));
            g.drawText(b.getButtonText(), area, juce::Justification::centredLeft);
        }
    }
};

MasterPanel::MasterPanel()
    : InsertRack(*this, insertSlotCount, (kInsertsHeight - 14) / insertSlotCount),
      laf(std::make_unique<MasterLookAndFeel>())
{
    setLookAndFeel(laf.get());
    setOpaque(true);   // 全面を塗るので、下を合成しなくてよい

    masterLabel.setText("MASTER", juce::dontSendNotification);
    masterLabel.setFont(juce::FontOptions(12.0f, juce::Font::bold));
    masterLabel.setColour(juce::Label::textColourId, juce::Colour(0xffdfe1e6));
    masterLabel.setJustificationType(juce::Justification::centred);
    masterLabel.addMouseListener(this, false);   // この上の右クリックでもメニューを出す
    addAndMakeVisible(masterLabel);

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

    gainLabel.setFont(juce::FontOptions(15.0f, juce::Font::bold));
    gainLabel.setColour(juce::Label::textColourId, orange);
    gainLabel.setJustificationType(juce::Justification::centredRight);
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
    collapseBtn.setComponentID("collapse");
    peakResetBtn.setComponentID("reset");
    peakResetBtn.setButtonText("RESET");
    add(peakResetBtn, [this] { resetPeakHold(); });
    add(collapseBtn,  [this] { setCollapsed(!collapsed); });
    showState();
}

MasterPanel::~MasterPanel()
{
    setLookAndFeel(nullptr);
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
    showNumbers(juce::jmax(pL, pR), juce::jmax(vL, vR));
    const auto same = [](float a, float b) { return std::abs(a - b) < 0.3f; };   // 見て分からない差は描き直さない
    // 小さな変化でも 0 dBFS をまたいだらクリップ表示を更新する。
    const bool wasClipped = juce::jmax(holdLdb, holdRdb) >= MeterDraw::kRedDb;
    const bool clipped = juce::jmax(hL, hR) >= MeterDraw::kRedDb;
    if (wasClipped == clipped && same(pL, peakLdb) && same(pR, peakRdb) && same(vL, vuLdb) && same(vR, vuRdb) && same(hL, holdLdb) && same(hR, holdRdb))
        return;
    peakLdb = pL; peakRdb = pR;
    vuLdb   = vL; vuRdb   = vR;
    holdLdb = hL; holdRdb = hR;
    repaint();
}

void MasterPanel::showNumbers(float peak, float vu)
{
    highestPeak = juce::jmax(highestPeak, peak);
    // 音が消えた時はすぐ変える (止まった後は呼ばれなくなるので、待つと前の数字が残る)
    const bool silent = juce::jmax(peak, vu) <= minDb;
    if (++numberTicks < kNumberTicks && ! silent) return;

    const auto before = getPeakText() + getVuText();
    peakNumber  = silent ? peak : highestPeak;
    vuNumber    = vu;
    highestPeak = -96.0f;
    numberTicks = 0;
    if (! collapsed && getPeakText() + getVuText() != before) repaint(numbersArea());
}

juce::String MasterPanel::numberText(float db)
{
    if (db <= minDb) return juce::String::fromUTF8(u8"-∞");
    const juce::String text(db, 1);
    return text == "-0.0" ? "0.0" : text;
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
    const int labels = (insertSlotsVisible ? insertsArea().getBottom() : kTop) + 14;
    const int top = labels + 28;
    return { labels, top, juce::jmax(1, getHeight() - kFooterHeight - 50 - top) };
}

juce::Rectangle<int> MasterPanel::numbersArea() const
{
    return { 1, getHeight() - kFooterHeight - 30, 82, 24 };   // 音量の数字と同じ高さ
}

void MasterPanel::resized()
{
    collapseBtn.setBounds(0, 0, collapsed ? getWidth() : 28, kTop - 1);
    if (chipsShown()) placeChips(insertsArea(), kInsertsHeight);
    else              hideChips();
    if (collapsed) return;

    const auto c = column();
    const int footer = getHeight() - kFooterHeight;
    masterLabel.setBounds(28, 0, juce::jmax(0, getWidth() - 56), kTop);
    // つまみの上下に半分ずつ余白を確保し、可動域をメーターの両端に合わせる
    masterFader.setBounds(getWidth() - 8 - kFaderWidth, c.top - capHalf, kFaderWidth, c.height + capHalf * 2);
    gainLabel.setBounds(getWidth() - 91, footer - 30, 83, 24);
    peakResetBtn.setBounds(getWidth() - 62, footer + 1, 60, kFooterHeight - 2);
}

// ── 描画 ────────────────────────────────────────────────────────────

void MasterPanel::paint(juce::Graphics& g)
{
    g.fillAll(panel);
    g.setColour(juce::Colour(0xff151619));
    g.fillRect(0, 0, 1, getHeight());
    g.fillRect(0, kTop - 1, getWidth(), 1);

    if (collapsed) { drawCollapsed(g); return; }
    if (insertSlotsVisible)
    {
        paintRack(g);
        g.setColour(juce::Colour(0xff151619));
        g.fillRect(0, insertsArea().getBottom() + 5, getWidth(), 1);
    }

    drawPair(g, "PEAK", 8, peakLdb, peakRdb, holdLdb, holdRdb, peakNumber);
    drawPair(g, "VU", 49, vuLdb, vuRdb, -96.0f, -96.0f, vuNumber);
    drawClip(g);

    const auto c = column();
    const int x = masterFader.getX();
    for (int db = (int) minDb; db <= (int) maxDb; ++db)
    {
        const bool major = db % 6 == 0;
        if (! major && c.height < 150) continue;
        const int y = masterFader.getY() + juce::roundToInt(masterFader.getPositionOfValue(db));
        g.setColour(db == 0 ? juce::Colours::white : juce::Colour(major ? 0xff747981 : 0xff56595e));
        g.fillRect(x, y, db == 0 ? 11 : major ? 6 : 3, 1);
        if (! major || (db < -36 && db % 12 != 0)) continue;
        if (c.height < 150 && db != 0 && db % 12 != 0) continue;
        if (c.height < 80 && db != 0 && db != -60) continue;
        if (c.height < 18) continue;
        g.setColour(db == 0 ? juce::Colours::white : muted);
        g.setFont(juce::FontOptions(10.5f, db == 0 ? juce::Font::bold : juce::Font::plain));
        g.drawText(db > 0 ? "+6" : juce::String(db), x - 26, y - 6, 22, 12, juce::Justification::centredRight);
    }
}

void MasterPanel::drawMeter(juce::Graphics& g, juce::Rectangle<int> b, float db, float holdDb)
{
    MeterDraw::drawVertical(g, b, db, holdDb, vuReferenceLevel, minDb, maxDb);
}

void MasterPanel::drawPair(juce::Graphics& g, const char* title, int x, float left, float right, float holdLeft, float holdRight, float number)
{
    const auto c = column();
    const int x2 = x + kMeterWidth + kMeterGap;
    g.setColour(juce::Colour(0xffced1d6));
    g.setFont(juce::FontOptions(10.0f, juce::Font::bold));
    g.drawText(title, x - 6, c.labels, kMeterWidth * 2 + kMeterGap + 12, 12, juce::Justification::centred);
    g.setColour(muted);
    g.setFont(juce::FontOptions(10.0f));
    g.drawText("L", x,  c.labels + 13, kMeterWidth, 9, juce::Justification::centred);
    g.drawText("R", x2, c.labels + 13, kMeterWidth, 9, juce::Justification::centred);
    drawMeter(g, { x,  c.top, kMeterWidth, c.height }, left,  holdLeft);
    drawMeter(g, { x2, c.top, kMeterWidth, c.height }, right, holdRight);

    const auto place = numbersArea().withX(x - 7).withWidth(kMeterWidth * 2 + kMeterGap + 14);
    if (place.getY() < c.top + c.height) return;   // 低すぎる窓では、メーターに重ねない
    g.setColour(juce::Colour(0xffced1d6));   // 大きくても色は変えない (色で知らせるのはメーターと CLIP!)
    g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
    g.drawText(numberText(number), place, juce::Justification::centred, false);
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
    const int y = getHeight() - kFooterHeight;
    g.setColour(juce::Colour(0xff151619));
    g.fillRect(0, y, getWidth(), 1);
    if (clipped)
    {
        g.setColour(AppColours::meterRed);
        g.fillRoundedRectangle(6, (float) y + 6, 52, 23, 3);
    }
    g.setColour(clipped ? juce::Colours::white : juce::Colour(0xff89d3b8));
    g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    g.drawText(clipped ? "CLIP!" : "OK", 11, y, 46, kFooterHeight, juce::Justification::centredLeft);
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
