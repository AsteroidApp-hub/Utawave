// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "PianoRollLayout.h"
#include "../Edit/NoteEditor.h"
#include <cmath>

static constexpr int kHighest = NoteEditor::kHighestPitch;

PianoRollLayout::Zone PianoRollLayout::zoneAt(juce::Point<int> p) const
{
    static constexpr int kEdgeHitPx = 4;
    if (p.y < kToolbarH)                         return Zone::Toolbar;
    if (p.y < kTopH && p.x >= kKeyboardW)        return Zone::Ruler;
    if (std::abs(p.y - laneTop()) <= kEdgeHitPx) return Zone::LaneEdge;
    if (p.y > laneTop())                         return p.x < kKeyboardW ? Zone::LaneHeader : Zone::Lane;
    if (p.x < kKeyboardW)                        return p.y >= kTopH ? Zone::Keyboard : Zone::Corner;
    return Zone::Grid;
}

int PianoRollLayout::yOf(int pitch) const { return (kHighest - pitch) * pitchHeight - scrollY + kTopH; }
int PianoRollLayout::pitchAt(int y) const { return juce::jlimit(0, kHighest, kHighest - (y - kTopH + scrollY) / pitchHeight); }

bool PianoRollLayout::isTimeVisible(double secs, int rightMargin) const
{
    const int x = xOf(secs);
    return x >= kKeyboardW && x <= width - rightMargin;
}

//==============================================================================
void PianoRollLayout::fitLane()
{
    // 大きさが決まる前 (高さ 0) は、希望の高さをそのまま持っておく
    const int room = height > 0 ? juce::jmax(kLaneMinH, height - kTopH - kNotesMinH) : kLaneMaxH;
    laneH = juce::jlimit(kLaneMinH, juce::jmin(kLaneMaxH, room), wantedLaneH);
}

float PianoRollLayout::velocityAt(int y) const
{
    return juce::jlimit(NoteEditor::kQuietest, 1.0f, 1.0f - (float) (y - laneTop()) / (float) juce::jmax(1, laneBottom() - laneTop()));
}

static constexpr int kValueMargin = 6;   // 欄の上下に空ける

int PianoRollLayout::valueAt(int y, ControlKind kind) const
{
    const int   top  = laneTop() + kValueMargin, bottom = laneBottom() - kValueMargin;
    const float part = 1.0f - juce::jlimit(0.0f, 1.0f, (float) (y - top) / (float) juce::jmax(1, bottom - top));
    if (kind == ControlKind::Sustain) return part >= 0.5f ? 127 : 0;
    return (int) std::lround(part * (float) Control::highest(kind));
}

int PianoRollLayout::yOfValue(int value, ControlKind kind) const
{
    const int   top  = laneTop() + kValueMargin, bottom = laneBottom() - kValueMargin;
    const float part = juce::jlimit(0.0f, 1.0f, (float) value / (float) Control::highest(kind));
    return bottom - (int) std::lround(part * (float) (bottom - top));
}

//==============================================================================
bool PianoRollLayout::zoomTime(double newPixelsPerSec, double keepTime, int x)
{
    newPixelsPerSec = juce::jlimit(20.0, 4000.0, newPixelsPerSec);
    if (std::abs(newPixelsPerSec - pixelsPerSec) <= 1e-9) return false;
    pixelsPerSec = newPixelsPerSec;
    scrollX      = juce::jmax(0, (int) std::round(keepTime * newPixelsPerSec - (x - kKeyboardW)));
    return true;
}

void PianoRollLayout::zoomPitch(int newPitchHeight, int y)
{
    newPitchHeight = juce::jlimit(6, 40, newPitchHeight);
    if (newPitchHeight == pitchHeight) return;
    const int pitch = pitchAt(y);
    pitchHeight = newPitchHeight;
    scrollY     = juce::jmax(0, (kHighest - pitch) * newPitchHeight - (y - kTopH));
}

int PianoRollLayout::maxScrollX(double contentSecs) const
{
    return juce::jmax(0, (int) std::ceil(contentSecs * pixelsPerSec) - juce::jmax(1, width - kKeyboardW));
}

int PianoRollLayout::maxScrollY() const
{
    return juce::jmax(0, (kHighest + 1) * pitchHeight - juce::jmax(0, laneTop() - kTopH));
}
