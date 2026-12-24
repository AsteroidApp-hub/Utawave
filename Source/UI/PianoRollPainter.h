// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "PianoRollScene.h"

/** ピアノロールの描画。1 つの見た目 = 1 関数。 */
class PianoRollPainter
{
public:
    explicit PianoRollPainter(const PianoRollScene& s) : scene(s), edit(s.edit), layout(s.layout) {}

    void paint(juce::Graphics&) const;
    void paintReadout(juce::Graphics&) const;     // いちばん手前

private:
    void rulerAndGrid(juce::Graphics&) const;
    void outsideClip(juce::Graphics&, int top, int bottom) const;
    void keyboard(juce::Graphics&) const;
    void notes(juce::Graphics&) const;
    void laneFrame(juce::Graphics&) const;
    void velocityBars(juce::Graphics&) const;
    void controlValues(juce::Graphics&) const;
    void cursors(juce::Graphics&) const;
    // 見えている範囲の線を渡す (x, 種類, 小節番号)。詰まりすぎる細い線は省く
    template <typename Fn> void eachGridLine(Fn&&) const;
    int          clipEndX() const { return layout.xOf(edit.clip.getDuration()); }
    juce::Colour noteColour(int index) const;

    const PianoRollScene&  scene;
    const NoteEditor&      edit;
    const PianoRollLayout& layout;
};
