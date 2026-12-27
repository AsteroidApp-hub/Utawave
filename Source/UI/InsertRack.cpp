// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "InsertRack.h"
#include "ActionMenu.h"
#include "../Localisation.h"
#include "../AppColours.h"
#include "../VST/PluginChain.h"

namespace
{
    const juce::Colour kLoaded { 0xff2e4d7a }, kOff { 0xff2a2d31 }, kEmpty { 0xff1c1e21 }, kEmptyText { 0xffaeb3ba };
    const juce::Colour kError  { 0xff3a2a2a }, kErrorText { 0xffd08a8a };

    // マスターと各トラックで共通。空き枠は左に番号、右に追加ボタンの記号を置く。
    class SlotButton final : public juce::TextButton
    {
    public:
        void paintButton(juce::Graphics& g, bool over, bool down) override
        {
            const auto fill = findColour(buttonColourId);
            g.fillAll(down ? fill.darker() : over ? fill.brighter(0.12f) : fill);
            const auto area = getLocalBounds().reduced(5, 0);
            g.setFont(juce::FontOptions(11.0f));
            g.setColour(findColour(textColourOffId));
            if (getComponentID().isEmpty())
            {
                g.drawText(getButtonText(), area, juce::Justification::centredLeft);
                return;
            }
            if (over) g.setColour(juce::Colours::white);
            g.drawText(getComponentID(), area, juce::Justification::centredLeft);
            g.setFont(juce::FontOptions(14.0f));
            g.drawText("+", area, juce::Justification::centredRight);
        }
    };

    void colours(juce::TextButton& b, juce::Colour back, juce::Colour text)
    {
        b.setColour(juce::TextButton::buttonColourId,  back);
        b.setColour(juce::TextButton::textColourOffId, text);
    }
    juce::String shortName(const juce::String& name, bool warn = false)
    {
        constexpr int most = 22;
        const auto s = name.length() > most ? name.substring(0, most - 1) + juce::String::fromUTF8(u8"…") : name;
        return warn ? juce::String::fromUTF8(u8"\u26A0 ") + s : s;
    }
    bool isPlugin(const juce::var& description)
    {
        auto* obj = description.getDynamicObject();
        return obj != nullptr && obj->getProperty("kind").toString() == "plugin";
    }
    bool copyKeyDown() { return juce::ModifierKeys::currentModifiers.isAltDown(); }
}

InsertRack::InsertRack(juce::Component& v, int count, int height) : view(v), slotCount(count), slotH(height) {}

// ── ボタン ──────────────────────────────────────────────────────────

void InsertRack::rebuildChips()
{
    fxChips.clear();
    fxBypassBtns.clear();
    if (chain == nullptr) return;

    for (int i = 0; i < slotCount; ++i)
    {
        auto* chip = new SlotButton();
        chip->setWantsKeyboardFocus(false);
        if      (chain->getPlugin(i) != nullptr)        styleLoaded(*chip, i);
        else if (chain->getMissingPlugin(i) != nullptr) styleMissing(*chip, i);
        else                                            styleEmpty(*chip, i);
        fxChips.add(chip);
        view.addAndMakeVisible(chip);
    }
}

void InsertRack::styleLoaded(juce::TextButton& chip, int slot)
{
    const auto name     = chain->getPlugin(slot)->getName();
    const bool bypassed = chain->isBypassed(slot);
    if (chain->isFailed(slot))   // エラーで止めている: 音は素通し
    {
        chip.setButtonText(shortName(name, true));
        colours(chip, kError, kErrorText);
        chip.setTooltip(name + tr(u8"（エラーが起きたため止めています。バイパスを入れて切ると、もう一度試します）"));
    }
    else
    {
        chip.setButtonText(shortName(name));
        if (bypassed) colours(chip, kOff, AppColours::textDim.withAlpha(0.7f));
        else          colours(chip, kLoaded, juce::Colours::white);
        chip.setTooltip(bypassed ? name + tr(u8"（バイパス中）") : name);
    }
    chip.onClick = [this, slot]
    {
        callCopied(juce::ModifierKeys::currentModifiers.isCommandDown() ? onPluginBypassRequest : onPluginEditRequest, slot);
    };
    chip.addMouseListener(&view, false);
    addSwitch(slot, chip.findColour(juce::TextButton::buttonColourId));
}

void InsertRack::addSwitch(int slot, juce::Colour background)
{
    const bool bypassed = chain->isBypassed(slot);
    auto* sw = new PluginBypassSwitch();
    sw->setColour(juce::TextButton::buttonColourId, background);
    sw->setBypassed(bypassed);
    sw->setTooltip(bypassed ? tr(u8"バイパス中（クリックでオンに戻す）") : tr(u8"クリックでバイパス（オフ）"));
    sw->onClick = [this, slot] { callCopied(onPluginBypassRequest, slot); };
    fxBypassBtns.add(sw);
    view.addAndMakeVisible(sw);
}

// 読み込めなかったプラグイン: 設定は預かっている (保存で書き戻す)。音は通らない
void InsertRack::styleMissing(juce::TextButton& chip, int slot)
{
    auto* xml = chain->getMissingPlugin(slot);
    const auto name = xml->getStringAttribute("name", xml->getStringAttribute("id"));
    chip.setButtonText(shortName(name, true));
    colours(chip, kError, kErrorText);
    chip.setTooltip(tr(u8"「{NAME}」を読み込めませんでした。音には掛かりませんが、設定はプロジェクトに残しています。"
                       u8"クリックで別のプラグインに置き換え / 右クリックで取り除く").replace("{NAME}", name));
    chip.onClick = [this, slot] { callCopied(onPluginAddRequest, slot); };
    chip.addMouseListener(&view, false);
    fxBypassBtns.add(nullptr);
}

void InsertRack::styleEmpty(juce::TextButton& chip, int slot)
{
    chip.setButtonText("+");
    chip.setComponentID(juce::String(slot + 1).paddedLeft('0', 2));
    colours(chip, kEmpty, kEmptyText);
    chip.setTooltip(platformShortcutText(tr(u8"クリックでプラグイン追加（Cmd+クリックでバイパス）")));
    chip.onClick = [this, slot] { callCopied(onPluginAddRequest, slot); };
    fxBypassBtns.add(nullptr);
}

// ── 配置と描画 ──────────────────────────────────────────────────────

juce::Rectangle<int> InsertRack::chipArea(int slot) const
{
    return { rackFrame.getX() + kPad, rackFrame.getY() + kTitleH + slot * slotH + 1, rackFrame.getWidth() - kPad * 2, slotH - 2 };
}

void InsertRack::placeChips(juce::Rectangle<int> frame, int visibleHeight)
{
    rackFrame    = frame;
    rackVisibleH = juce::jmin(visibleHeight, frame.getHeight());
    for (int i = 0; i < fxChips.size(); ++i)
    {
        auto area = chipArea(i);
        const bool fits = area.getBottom() <= frame.getY() + rackVisibleH;   // 縮めずに、入らない枠は隠す
        fxChips[i]->setVisible(fits);
        if (auto* sw = fxBypassBtns[i])
        {
            sw->setVisible(fits);
            if (fits) sw->setBounds(area.removeFromLeft(kSwitchW));
        }
        if (fits) fxChips[i]->setBounds(area);
    }
}

void InsertRack::hideChips()
{
    rackVisibleH = 0;
    for (auto* chip : fxChips)                          chip->setVisible(false);
    for (auto* sw : fxBypassBtns) if (sw != nullptr)    sw->setVisible(false);
}

void InsertRack::paintRack(juce::Graphics& g) const
{
    const auto f = rackFrame;
    g.setColour(juce::Colour(0xffb8bdc5));
    g.setFont(juce::FontOptions(10.0f, juce::Font::bold));
    g.drawText("INSERTS", f.getX() + kPad, f.getY(), f.getWidth() - kPad * 2, kTitleH, juce::Justification::centredLeft);

    if (dropSlot < 0) return;
    const auto area = chipArea(dropSlot).expanded(2, 0).toFloat();
    const auto col  = copyKeyDown() ? juce::Colour(0xff44dd88) : AppColours::accent;
    g.setColour(col.withAlpha(0.18f));
    g.fillRoundedRectangle(area, 3.0f);
    g.setColour(col.withAlpha(0.85f));
    g.drawRoundedRectangle(area.reduced(0.5f), 3.0f, 1.5f);
}

// ── 右クリックメニュー ──────────────────────────────────────────────

bool InsertRack::chipMenu(const juce::MouseEvent& e)
{
    const int slot = chain == nullptr ? -1 : fxChips.indexOf(dynamic_cast<juce::TextButton*>(e.eventComponent));
    if (slot < 0) return false;

    ActionMenu m;
    if (chain->getPlugin(slot) != nullptr)
    {
        m.add(tr(u8"エディタを開く"), [this, slot] { callCopied(onPluginEditRequest, slot); });
        m.add(chain->isBypassed(slot) ? tr(u8"バイパスを解除") : tr(u8"バイパス"), [this, slot] { callCopied(onPluginBypassRequest, slot); });
        m.separator();
        m.add(tr(u8"上のスロットへ移動"), [this, slot] { callCopied(onPluginSwapRequest, slot, slot - 1); }, slot > 0);
        m.add(tr(u8"下のスロットへ移動"), [this, slot] { callCopied(onPluginSwapRequest, slot, slot + 1); }, slot < slotCount - 1);
        m.separator();
        m.add(tr(u8"削除"), [this, slot] { callCopied(onPluginRemoveRequest, slot); });
    }
    else if (chain->getMissingPlugin(slot) != nullptr)
    {
        m.add(tr(u8"別のプラグインに置き換える..."), [this, slot] { callCopied(onPluginAddRequest, slot); });
        m.add(tr(u8"取り除く (設定も消えます)"), [this, slot] { callCopied(onPluginRemoveRequest, slot); });
    }
    else return false;

    m.showUnder(view, *fxChips[slot]);
    return true;
}

// ── ドラッグ ────────────────────────────────────────────────────────

bool InsertRack::pressChip(const juce::MouseEvent& e)
{
    const int slot = chain == nullptr ? -1 : fxChips.indexOf(dynamic_cast<juce::TextButton*>(e.eventComponent));
    if (slot < 0 || chain->getPlugin(slot) == nullptr) return false;
    pressedSlot = slot;
    dragging    = false;
    return true;
}

void InsertRack::dragChip(const juce::MouseEvent& e)
{
    if (pressedSlot < 0 || dragging || e.getDistanceFromDragStart() <= 6) return;
    auto* container = juce::DragAndDropContainer::findParentDragContainerFor(&view);
    if (container == nullptr) return;
    dragging = true;

    auto* what = new juce::DynamicObject();
    what->setProperty("kind",     "plugin");
    what->setProperty("trackIdx", source);
    what->setProperty("slotIdx",  pressedSlot);

    juce::Image picture;
    if (auto* chip = fxChips[pressedSlot])
    {
        picture = chip->createComponentSnapshot(chip->getLocalBounds()).convertedToFormat(juce::Image::ARGB);
        picture.multiplyAllAlphas(0.85f);
    }
    container->startDragging(juce::var(what), &view, juce::ScaledImage(picture), /*allowDraggingToExternalWindows*/ true);
}

// ボタンが見えている枠だけに落とせる (隠れた枠に入ると、消えたように見える)
int InsertRack::slotAt(juce::Point<int> p) const
{
    if (!rackFrame.withHeight(rackVisibleH).contains(p)) return -1;
    int shown = 0;
    while (shown < slotCount && chipArea(shown).getBottom() <= rackFrame.getY() + rackVisibleH) ++shown;
    return shown == 0 ? -1 : juce::jlimit(0, shown - 1, (p.y - rackFrame.getY() - kTitleH) / slotH);
}

void InsertRack::highlight(int slot)
{
    if (slot == dropSlot) return;
    dropSlot = slot;
    view.repaint();
}

bool InsertRack::isInterestedInDragSource(const SourceDetails& d) { return isPlugin(d.description); }
void InsertRack::itemDragMove(const SourceDetails& d)             { highlight(slotAt(d.localPosition)); }

void InsertRack::itemDropped(const SourceDetails& d)
{
    highlight(-1);
    const int to = slotAt(d.localPosition);
    if (to < 0 || !isPlugin(d.description)) return;
    const int fromTrack = d.description["trackIdx"], from = d.description["slotIdx"];
    if (from < 0) return;

    const bool copy = copyKeyDown(), here = fromTrack == source;
    if (here && from == to) return;
    if (here && !copy) callCopied(onPluginSwapRequest, from, to);
    else               callCopied(onPluginDropFromOtherTrack, fromTrack, from, to, copy);
}
