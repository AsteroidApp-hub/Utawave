// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "PianoRollScene.h"
#include <limits>

void PianoRollScene::showReadout(const juce::String& text, juce::Point<int> pos)
{
    if (readout == text && (pos - readoutAt).getDistanceFromOrigin() < 2) return;
    readout   = text;
    readoutAt = pos;
    repaint();
}

void PianoRollScene::hideReadout()
{
    if (readout.isEmpty()) return;
    readout.clear();
    repaint();
}

PianoRollScene::NoteHit PianoRollScene::noteAt(juce::Point<int> p) const
{
    if (p.y > layout.laneTop()) return {};
    for (int i = (int) edit.notes.size(); --i >= 0;)
    {
        const auto& n = edit.notes[(size_t) i];
        const int x1 = layout.xOf(n.start), x2 = layout.xOf(n.end()), y = layout.yOf(n.pitch);
        if (p.x < x1 || p.x > x2 || p.y < y || p.y > y + layout.pitchHeight) continue;
        const int edge = juce::jmin(6, (x2 - x1) / 3);
        return { i, p.x < x1 + edge ? Part::LeftEdge : p.x > x2 - edge ? Part::RightEdge : Part::Body };
    }
    return {};
}

int PianoRollScene::velocityBarAt(juce::Point<int> p) const
{
    if (p.y < layout.laneTop()) return -1;
    for (int i = (int) edit.notes.size(); --i >= 0;)
        if (std::abs(p.x - (layout.xOf(edit.notes[(size_t) i].start) + 2)) <= 4) return i;
    return -1;
}

int PianoRollScene::controlPointAt(juce::Point<int> p) const   // いちばん近いもの
{
    static constexpr int kHitPx = 6;
    int best = -1, bestDistance = std::numeric_limits<int>::max();
    const auto& list = edit.controls.list;
    for (int i = 0; i < (int) list.size(); ++i)
    {
        const auto& m = list[(size_t) i];
        if (! Control::matches(m, lane)) continue;
        const int dx = std::abs(p.x - layout.xOf(m.getTimeStamp()));
        const int dy = std::abs(p.y - layout.yOfValue(Control::valueOf(m, lane), lane));
        if (dx > kHitPx || dy > kHitPx || dx * dx + dy * dy >= bestDistance) continue;
        bestDistance = dx * dx + dy * dy;
        best = i;
    }
    return best;
}

double PianoRollScene::contentSecs() const   // 最低 30 秒と、終わりの先に少し
{
    double end = juce::jmax(30.0, edit.clip.getDuration());
    for (const auto& n : edit.notes) end = juce::jmax(end, n.end());
    return end + 4.0;
}

double PianoRollScene::controlTimeAt(int x, bool onGrid) const
{
    const double last = edit.lastControlSecs();
    const double t    = juce::jlimit(0.0, last, layout.timeAt(x));
    return onGrid ? juce::jlimit(0.0, last, edit.grid.snap(t)) : t;
}
