// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// ピアノロールの組み立て・スクロール・再生バー・下の欄の数値入力。マウスとキーは PianoRollEditor_Input.cpp

#include "PianoRollEditor.h"
#include "../AppColours.h"
#include "../Localisation.h"
#include "UtawaveLookAndFeel.h"
#include <cmath>
#include <utility>

PianoRollEditor::PianoRollEditor(MidiClip& clip, double projectBpm, double firstShown) : scene(clip, projectBpm)
{
    setWantsKeyboardFocus(true);
    connectScene();
    toolbar.addTo(*this);
    connectToolbar();

    laneButton.setColour(juce::TextButton::buttonColourId,  juce::Colour(0xff2a2d31));
    laneButton.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    laneButton.setWantsKeyboardFocus(false);
    laneButton.setTooltip(platformShortcutText(
        tr(u8"下のレーンに表示する情報を選択します (Velocity 以外: Cmd+ドラッグで描画 (ペンツール中は Cmd 不要)・ドラッグで範囲選択して Delete で削除・Option+ドラッグで消去・ダブルクリックで数値入力)")));
    laneButton.onClick = [this] { openLaneMenu(); };
    addAndMakeVisible(laneButton);
    showLane(ControlKind::Velocity);

    scrollBar.setAutoHide(false);
    scrollBar.addListener(this);
    addAndMakeVisible(scrollBar);
    showFirstPlace(firstShown);
}

void PianoRollEditor::connectScene()
{
    scene.repaint       = [this] { repaint(); };
    scene.viewChanged   = [this] { viewChanged(); };
    scene.seek          = [this](double secs) { setPlayheadPosition(secs); if (onSeek) onSeek(secs); };
    scene.edit.onRedraw = [this] { repaint(); };
    scene.edit.onLoaded = [this] { closeValueEntry(false); };
    scene.step.onMoved  = [this] { showStepCursor(); };
}

void PianoRollEditor::connectToolbar()
{
    toolbar.grid.onChange       = [this] { setSnapMode(PianoRollToolbar::chosenIn(toolbar.grid)); };
    toolbar.stepLength.onChange = [this] { scene.step.setLength(PianoRollToolbar::chosenIn(toolbar.stepLength)); };
    toolbar.step.onClick        = [this] { stepInputToggled(); };
    toolbar.follow.onClick      = [this]
    {
        followSuspended = false;
        if (onFollowToggled) onFollowToggled(toolbar.follow.getToggleState());
    };
}

// 開いた時に見せる所: 縦は今あるノートの真ん中 (無ければ C5)、横は渡された時刻 (再生バーの位置など)
void PianoRollEditor::showFirstPlace(double secs)
{
    int lowest = NoteEditor::kHighestPitch, highest = 0;
    for (const auto& n : scene.edit.notes) { lowest = juce::jmin(lowest, n.pitch); highest = juce::jmax(highest, n.pitch); }
    layout.scrollY = juce::jmax(0, layout.yOf(scene.edit.notes.empty() ? 72 : (lowest + highest) / 2) - 200);
    if (secs < 0.0) return;
    layout.scrollX = juce::jmax(0, (int) (secs * layout.pixelsPerSec) - 80);
    scene.playhead = secs;
}

//==============================================================================
void PianoRollEditor::reloadNotesFromClip()
{
    scene.edit.load();
    repaint();
    if (scene.edit.onStored) scene.edit.onStored();
}

void PianoRollEditor::setTiming(const AppSettings& project) { if (scene.edit.grid.setTiming(project)) repaint(); }

void PianoRollEditor::setSnapMode(SnapMode mode)
{
    scene.edit.grid.mode = mode;
    PianoRollToolbar::showIn(toolbar.grid, mode);
    repaint();
}

void PianoRollEditor::setPagingEnabled(bool on)
{
    followSuspended = false;
    toolbar.follow.setToggleState(on, juce::dontSendNotification);
}

void PianoRollEditor::setVelocityAreaHeight(int height)
{
    layout.setLaneHeight(height);
    viewChanged();
}

void PianoRollEditor::setTooltipsEnabled(bool on)
{
    if (! on) { tooltips.reset(); return; }
    if (tooltips != nullptr) return;
    static UtawaveLookAndFeel look;   // 窓より長く残す
    tooltips = std::make_unique<juce::TooltipWindow>(this);   // 別の窓なので、メイン画面の説明の吹き出しは出ない
    tooltips->setLookAndFeel(&look);
}

void PianoRollEditor::showLane(ControlKind kind)
{
    scene.lane = kind;
    scene.laneRange.active = false;
    laneButton.setButtonText(Control::shortName(kind) + " " + juce::String::fromUTF8(u8"▾"));
    closeValueEntry(false);
    scene.hideReadout();
    repaint();
}

//==============================================================================
void PianoRollEditor::paint(juce::Graphics& g)
{
    painter.paint(g);
    if (gesture != nullptr) gesture->paint(g);
    painter.paintReadout(g);
}

void PianoRollEditor::resized()
{
    toolbar.layout(getWidth());
    layout.setSize(getWidth(), getHeight());
    scrollBar.setBounds(PianoRollLayout::kKeyboardW, layout.laneBottom(), layout.viewWidth(), PianoRollLayout::kScrollBarH);
    viewChanged();
}

void PianoRollEditor::viewChanged()
{
    laneButton.setBounds(2, layout.laneTop() + 3, PianoRollLayout::kKeyboardW - 5, 17);
    const double view = juce::jmax(1, layout.viewWidth());
    scrollBar.setRangeLimits(0.0, juce::jmax(view, scene.contentSecs() * layout.pixelsPerSec));
    scrollBar.setCurrentRange((double) layout.scrollX, view, juce::dontSendNotification);
    repaint();
}

void PianoRollEditor::scrollBarMoved(juce::ScrollBar*, double newStart)
{
    const int x = juce::jmax(0, (int) std::round(newStart));
    if (x == layout.scrollX) return;
    layout.scrollX = x;
    scrolledByHand();
    repaint();
}

void PianoRollEditor::scrollTo(double secs, int leftMargin)
{
    layout.scrollX = juce::jmax(0, (int) std::round(secs * layout.pixelsPerSec) - leftMargin);
    viewChanged();
}

//==============================================================================
// 再生中にほかの所を見ようとした時、引き戻さない。再生バーが見える所に戻ったら、また追う (setPlayheadPosition)
void PianoRollEditor::scrolledByHand()
{
    if (scene.hasPlayhead()) followSuspended = ! layout.isTimeVisible(juce::jmax(0.0, scene.playhead));
}

void PianoRollEditor::setPlayheadPosition(double secs)
{
    const double before = std::exchange(scene.playhead, secs);
    if (secs >= 0.0 && layout.viewWidth() > 0)
    {
        if (layout.isTimeVisible(secs))
            followSuspended = false;
        else if (toolbar.follow.getToggleState() && ! followSuspended)
        {
            scrollTo(secs, 24);
            return;
        }
    }
    if (before < -1.0e6 || ! scene.hasPlayhead()) { repaint(); return; }
    // 動いた所だけを描き直す
    const auto xOf = [this](double t) { return juce::jmax(PianoRollLayout::kKeyboardW, layout.xOf(juce::jmax(0.0, t))); };
    const auto x   = juce::Range<int>::between(xOf(before), xOf(secs)).expanded(3);
    repaint(x.getStart(), 0, x.getLength(), getHeight());
}

//==============================================================================
void PianoRollEditor::stepInputToggled()
{
    if (toolbar.step.getToggleState()) scene.step.start(scene.hasPlayhead() ? scene.playhead : 0.0);
    else                               scene.step.stop();
    PianoRollToolbar::showIn(toolbar.stepLength, scene.step.length());
    toolbar.stepLength.setVisible(scene.step.isOn());
    repaint();
}

void PianoRollEditor::setMidiInputAvailable(bool available)
{
    midiInputAvailable = available;
    scene.step.forgetHeldKeys();   // つなぎ直すと、押さえていた鍵の「離した」は届かない
    toolbar.step.setVisible(available);
    if (available || ! scene.step.isOn()) return;
    toolbar.step.setToggleState(false, juce::dontSendNotification);
    stepInputToggled();
}

void PianoRollEditor::showStepCursor()   // 置いた続きがいつも見えるようにする
{
    if (layout.isTimeVisible(scene.step.position(), 40)) repaint();
    else                                                 scrollTo(scene.step.position(), 80);
}

//==============================================================================
// 下の欄の値を数字で入れる (Enter で決まり、Esc かほかの所を押すと取り消し)。ピッチベンドは真ん中を 0 とする
void PianoRollEditor::openValueEntry(juce::Point<int> pos)
{
    const auto   lane   = scene.lane;
    const double secs   = scene.controlTimeAt(pos.x, true);
    const int    centre = lane == ControlKind::PitchBend ? Control::resting(lane) : 0;
    const auto   area   = layout.laneArea();
    static constexpr int w = 64, h = 18;

    closeValueEntry(false);
    valueEntry = std::make_unique<juce::TextEditor>();
    auto& e = *valueEntry;
    e.setBounds(juce::jlimit(area.getX(), juce::jmax(area.getX(), area.getRight() - w - 2), pos.x - w / 2),
                juce::jlimit(area.getY(), juce::jmax(area.getY(), area.getBottom() - h - 1), pos.y - h / 2), w, h);
    e.setFont(juce::FontOptions(12.0f));
    e.setColour(juce::TextEditor::backgroundColourId, juce::Colours::black.withAlpha(0.85f));
    e.setColour(juce::TextEditor::textColourId,       juce::Colours::white);
    e.setColour(juce::TextEditor::outlineColourId,    AppColours::accent);
    e.setInputRestrictions(6, "-0123456789");
    e.setJustification(juce::Justification::centred);
    e.setText(juce::String(scene.edit.controls.valueAt(secs, lane) - centre), juce::dontSendNotification);
    e.selectAll();
    // 欄を閉じると、呼んだ側のこの関数も一緒に消える。後の処理は本体側の関数で行う
    e.onReturnKey = [this, secs] { applyValueEntry(secs); };
    e.onEscapeKey = [this] { closeValueEntry(true); };
    e.onFocusLost = [this] { closeValueEntry(false); };
    addAndMakeVisible(e);
    e.grabKeyboardFocus();
}

void PianoRollEditor::closeValueEntry(bool backToRoll)
{
    const auto closing = std::exchange(valueEntry, nullptr);
    if (closing == nullptr) return;
    if (backToRoll && isShowing()) grabKeyboardFocus();   // 続けて Cmd+Z などが効くように
    repaint();
}

void PianoRollEditor::applyValueEntry(double secs)
{
    const auto text = valueEntry->getText().trim();
    closeValueEntry(true);
    if (text.isEmpty()) return;
    const auto lane   = scene.lane;
    const int  centre = lane == ControlKind::PitchBend ? Control::resting(lane) : 0;
    const int  typed  = juce::jlimit(-100000, 100000, text.getIntValue());   // 桁違いの数で、足した時にあふれないように
    scene.edit.begin();
    scene.edit.controls.remove(secs - 1e-4, secs + 1e-4, lane);
    scene.edit.controls.insert(Control::message(lane, typed + centre, secs, scene.edit.channel1()));
    scene.edit.store();
}
