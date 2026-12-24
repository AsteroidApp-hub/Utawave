// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "PianoRollToolbar.h"
#include "PianoRollLayout.h"
#include "../AppColours.h"
#include "../Localisation.h"

using LengthChoices = std::initializer_list<std::pair<SnapMode, juce::String>>;

// 音の長さを選ぶ箱。項目の番号 = SnapMode + 1。三連の前に区切りを入れる
static void setupLengthBox(juce::ComboBox& box, const LengthChoices& choices, SnapMode chosen)
{
    for (const auto& [mode, name] : choices)
    {
        if (mode == SnapMode::QuarterT) box.addSeparator();
        box.addItem(name, (int) mode + 1);
    }
    PianoRollToolbar::showIn(box, chosen);
    box.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff2a2d31));
    box.setColour(juce::ComboBox::textColourId,       juce::Colours::white);
    box.setColour(juce::ComboBox::arrowColourId,      juce::Colours::white);
    box.setColour(juce::ComboBox::outlineColourId,    juce::Colour(0xff555555));
    box.setWantsKeyboardFocus(false);
}

// 絵の付いた切り替えボタン。絵は 1×1 の正方形の中に描く (文字だと Windows で潰れて読みにくい)
static void setupToolButton(juce::DrawableButton& b, const juce::Path& icon, const juce::String& tooltip)
{
    b.setClickingTogglesState(true);
    b.setColour(juce::TextButton::buttonColourId,   juce::Colour(0xff2a2d31));
    b.setColour(juce::TextButton::buttonOnColourId, AppColours::accent);
    b.setColour(juce::TextButton::textColourOffId,  juce::Colours::white);
    b.setColour(juce::TextButton::textColourOnId,   juce::Colours::white);
    b.setWantsKeyboardFocus(false);
    juce::DrawablePath picture;
    picture.setPath(icon);
    picture.setFill(juce::Colours::white);
    b.setImages(&picture);
    b.setTooltip(tooltip);
}

PianoRollToolbar::PianoRollToolbar()
{
    setupLengthBox(grid, { { SnapMode::Off,          tr(u8"GRID: Off") },
                           { SnapMode::Bar,          tr(u8"GRID: 1/1") },
                           { SnapMode::Half,         tr(u8"GRID: 1/2") },
                           { SnapMode::Quarter,      tr(u8"GRID: 1/4") },
                           { SnapMode::Eighth,       tr(u8"GRID: 1/8") },
                           { SnapMode::Sixteenth,    tr(u8"GRID: 1/16") },
                           { SnapMode::ThirtySecond, tr(u8"GRID: 1/32") },
                           { SnapMode::QuarterT,     tr(u8"GRID: 1/4 三連") },
                           { SnapMode::EighthT,      tr(u8"GRID: 1/8 三連") },
                           { SnapMode::SixteenthT,   tr(u8"GRID: 1/16 三連") } }, SnapMode::Sixteenth);
    setupLengthBox(stepLength, { { SnapMode::Bar,          tr(u8"STEP: 1/1") },
                                 { SnapMode::Half,         tr(u8"STEP: 1/2") },
                                 { SnapMode::Quarter,      tr(u8"STEP: 1/4") },
                                 { SnapMode::Eighth,       tr(u8"STEP: 1/8") },
                                 { SnapMode::Sixteenth,    tr(u8"STEP: 1/16") },
                                 { SnapMode::ThirtySecond, tr(u8"STEP: 1/32") },
                                 { SnapMode::QuarterT,     tr(u8"STEP: 1/4 三連") },
                                 { SnapMode::EighthT,      tr(u8"STEP: 1/8 三連") },
                                 { SnapMode::SixteenthT,   tr(u8"STEP: 1/16 三連") } }, SnapMode::Eighth);
    stepLength.setTooltip(tr(u8"ステップ入力で置くノートの長さ"));

    juce::Path followIcon;   // 再生バーの縦線と、それを追う矢印
    followIcon.addRectangle(0.22f, 0.18f, 0.11f, 0.64f);
    followIcon.addRectangle(0.42f, 0.42f, 0.28f, 0.16f);
    followIcon.addTriangle(0.62f, 0.26f,  0.62f, 0.74f,  0.86f, 0.50f);
    setupToolButton(follow, followIcon,
        tr(u8"再生バーに追従して自動スクロールします (手動で横スクロールすると一時停止し、再生バーが戻ると再開)") + " (F)");

    juce::Path penIcon;      // 鉛筆の軸と先
    penIcon.addQuadrilateral(0.30f, 0.60f,  0.64f, 0.26f,  0.76f, 0.38f,  0.42f, 0.72f);
    penIcon.addTriangle(0.20f, 0.82f,  0.26f, 0.64f,  0.38f, 0.76f);
    setupToolButton(pen, penIcon, platformShortcutText(
        tr(u8"ペンツール: 空きエリアのクリックでノートを作成し、そのままドラッグで長さを調整 (Cmd を押している間は一時的にペンになります / ペンに関係なく Option+クリックでノート分割)")) + " (D)");

    juce::Path stepIcon;     // 左下から上がる階段
    stepIcon.addRectangle(0.16f, 0.62f, 0.22f, 0.22f);
    stepIcon.addRectangle(0.40f, 0.40f, 0.22f, 0.44f);
    stepIcon.addRectangle(0.64f, 0.18f, 0.22f, 0.66f);
    setupToolButton(step, stepIcon,
        tr(u8"ステップ入力: MIDIキーボードを弾くと、カーソル位置へ選んだ長さのノートを順に置きます (←/→ でカーソル移動・同時に押した鍵は和音)") + " (I)");
}

void PianoRollToolbar::addTo(juce::Component& parent)
{
    parent.addAndMakeVisible(grid);
    parent.addAndMakeVisible(follow);
    parent.addAndMakeVisible(pen);
    parent.addChildComponent(step);
    parent.addChildComponent(stepLength);
}

void PianoRollToolbar::layout(int width)   // 右から並べる
{
    auto area = juce::Rectangle<int>(0, 0, width - 6, PianoRollLayout::kToolbarH).reduced(0, 3);
    const auto place = [&area](juce::Component& c, int w) { c.setBounds(area.removeFromRight(w)); area.removeFromRight(4); };
    place(grid, 124);
    place(pen, 28);
    place(follow, 28);
    place(step, 28);
    place(stepLength, 110);
}
