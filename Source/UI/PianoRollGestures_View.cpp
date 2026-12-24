// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 小節番号の段・鍵盤・下の欄との境目

#include "PianoRollGesture.h"
#include <cmath>

namespace
{
class DragRuler : public PianoRollGesture
{
public:
    DragRuler(PianoRollScene& s, juce::Point<int> at)
        : PianoRollGesture(s, at), anchor(juce::jmax(0.0, layout.timeAt(at.x))), startScale(layout.pixelsPerSec) {}

    // シークは離した時に。すぐに動かすと、拡大しようとしただけで再生バーが飛ぶ
    void release() override
    {
        if (zooming) return;
        scene.seek(anchor);
        if (scene.step.isOn()) scene.step.moveTo(edit.grid.snap(anchor));
    }

private:
    void drag(juce::Point<int>, const juce::ModifierKeys&) override
    {
        // 縦の動きがはっきりしたら拡大縮小 (境目はメイン画面の小節番号の段と同じ)
        zooming = zooming || (std::abs(by.y) > 6 && std::abs(by.y) > std::abs(by.x) * 1.5);
        if (zooming && layout.zoomTime(startScale * std::pow(1.012, (double) by.y), anchor, pressed.x)) scene.viewChanged();
    }
    const double anchor, startScale;
    bool zooming { false };
};

class PlayKeyboard : public PianoRollGesture
{
public:
    PlayKeyboard(PianoRollScene& s, juce::Point<int> at) : PianoRollGesture(s, at) { scene.preview.pressKey(layout.pitchAt(at.y)); }
    ~PlayKeyboard() override { scene.preview.releaseKey(); }

private:
    void drag(juce::Point<int> pos, const juce::ModifierKeys&) override { scene.preview.pressKey(layout.pitchAt(pos.y)); }
};

class ResizeLane : public PianoRollGesture
{
public:
    ResizeLane(PianoRollScene& s, juce::Point<int> at) : PianoRollGesture(s, at), startHeight(layout.laneHeight()) {}
    void release() override { if (scene.laneResized) scene.laneResized(layout.laneHeight()); }

private:
    void drag(juce::Point<int>, const juce::ModifierKeys&) override
    {
        layout.setLaneHeight(startHeight - by.y);
        layout.setLaneHeight(layout.laneHeight());   // 窓に収まらない高さは覚えない
        scene.viewChanged();
    }
    const int startHeight;
};
}

namespace PianoRollGestures
{
    Ptr dragRuler(PianoRollScene& s, juce::Point<int> at)    { return std::make_unique<DragRuler>(s, at); }
    Ptr playKeyboard(PianoRollScene& s, juce::Point<int> at) { return std::make_unique<PlayKeyboard>(s, at); }
    Ptr resizeLane(PianoRollScene& s, juce::Point<int> at)   { return std::make_unique<ResizeLane>(s, at); }
}
