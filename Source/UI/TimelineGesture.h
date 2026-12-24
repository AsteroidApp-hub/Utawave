// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <memory>
#include "TimelineScene.h"

/** タイムラインでマウスを押してから離すまでの、1 つの操作。種類ごとに 1 つのクラスで、押した時の状態は
    自分で持つ。TimelineView は、何を掴んだかを決めて作り、動いた / 離したを渡すだけ。
    途中でクリップが消えることがある (録音の停止・別の曲を開くなど) ので、触る前に今もあるかを確かめる。 */
class TimelineGesture
{
public:
    TimelineGesture(TimelineScene&, const juce::MouseEvent& pressed);
    virtual ~TimelineGesture() = default;

    virtual void drag(const juce::MouseEvent&) = 0;
    virtual void release(const juce::MouseEvent&) = 0;

    // 操作中の見た目
    virtual ClipGrip grip() const { return ClipGrip::None; }     // 波形クリップの何を掴んでいるか
    virtual void paintUnderPlayhead(juce::Graphics&) const {}
    virtual void paintOnTop(juce::Graphics&) const {}

protected:
    // クリックの手ぶれでは動かさない。動かすと、グリッドから外れて録音されたクリップが、選んだだけで
    // グリッドへ吸着して音がずれる
    static constexpr int kDragStartPx { 3 };
    double timeAt(const juce::MouseEvent& e) const { return scene.layout.timeAt(e.x); }
    double moved(const juce::MouseEvent& e) const  { return timeAt(e) - startSecs; }     // 押した所からの差 (秒)
    bool   isJitter(const juce::MouseEvent& e) const
    { return std::abs((e.x + scene.layout.scrollX) - startContentX) < (double) kDragStartPx; }

    TimelineScene& scene;
    EditSession&   session;
    const double   startContentX;   // 押した位置 (スクロール込み px)
    const double   startSecs;       // 同 (秒)
};

namespace TimelineGestures
{
    using Ptr = std::shared_ptr<TimelineGesture>;   // 動かしている途中で TimelineView が捨ててもよいように、呼ぶ側が写しを持つ

    // 波形 (TimelineGestures_Clips.cpp)
    Ptr dragClip(TimelineScene&, const juce::MouseEvent&, const ClipRef&, ClipGrip);        // 動かす / 端 / フェード / 音量
    Ptr dragCrossfade(TimelineScene&, const juce::MouseEvent&, const ClipGrips::CrossfadeHit&);
    Ptr stretchClip(TimelineScene&, const juce::MouseEvent&, const ClipRef&, bool fromLeft);
    // 範囲とテイク (TimelineGestures_Range.cpp)
    Ptr selectRange(TimelineScene&, const juce::MouseEvent&);
    Ptr rubberBand(TimelineScene&, const juce::MouseEvent&);                                // 囲んで選ぶ
    Ptr swipeTake(TimelineScene&, const juce::MouseEvent&, const ClipRef&);                 // テイクの行の上でなければ空
    // MIDI (TimelineGestures_Midi.cpp)
    Ptr dragMidi(TimelineScene&, const juce::MouseEvent&, const TimelineLayout::MidiHit&);  // 端 = 長さ / タイトル = 動かす。それ以外は空
    Ptr drawMidi(TimelineScene&, const juce::MouseEvent&, Track&);                          // 描いた長さのクリップを作る
}
