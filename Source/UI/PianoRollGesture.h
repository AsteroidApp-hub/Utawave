// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <memory>
#include "PianoRollScene.h"

/** ピアノロールでマウスを押してから離すまでの、1 つの操作。種類ごとに 1 つのクラスで、押した時の状態は自分で持つ。
    PianoRollEditor は、何を掴んだかを決めて作り、動いた / 離したを渡すだけ。 */
class PianoRollGesture
{
public:
    PianoRollGesture(PianoRollScene& s, juce::Point<int> at)
        : scene(s), edit(s.edit), layout(s.layout), pressed(at), generation(s.edit.generation) {}
    virtual ~PianoRollGesture() = default;

    void moveTo(juce::Point<int> pos, const juce::ModifierKeys& mods)
    {
        by    = pos - pressed;
        moved = moved || std::abs(by.x) >= kDragStartPx || std::abs(by.y) >= kDragStartPx;
        drag(pos, mods);
    }
    virtual void release() {}
    virtual bool lostItsNotes() const { return false; }   // 控えた番号が使えなくなった (ステップ入力でノートが増えたなど)
    virtual void paint(juce::Graphics&) const {}          // 操作中の目印

protected:
    virtual void drag(juce::Point<int> pos, const juce::ModifierKeys&) = 0;
    bool reloaded() const { return edit.generation != generation; }

    static constexpr int kDragStartPx { 3 };              // これ未満の動きはクリックの手ぶれとみなす
    PianoRollScene&        scene;
    NoteEditor&            edit;
    PianoRollLayout&       layout;
    const juce::Point<int> pressed;
    juce::Point<int>       by;                            // 押した所からの差
    bool                   moved { false };               // 押してから手ぶれ以上に動いたか

private:
    const int generation;
};

namespace PianoRollGestures
{
    using Ptr = std::unique_ptr<PianoRollGesture>;

    // ノート (PianoRollGestures_Notes.cpp)
    Ptr moveNotes(PianoRollScene&, juce::Point<int>);                       // 選んだノートを
    Ptr resizeNotes(PianoRollScene&, juce::Point<int>, bool fromLeft);
    Ptr drawNote(PianoRollScene&, juce::Point<int>, int created);           // 作ったノートの長さと高さを決める
    Ptr rubberBand(PianoRollScene&, juce::Point<int>);                      // 囲んで選ぶ (今の選択に足す)
    // 下の欄 (PianoRollGestures_Lane.cpp)
    Ptr changeVelocity(PianoRollScene&, juce::Point<int>, int note);        // 棒かノートを掴んで。選んだノートは一緒に
    Ptr rampVelocity(PianoRollScene&, juce::Point<int>);                    // 引いた線の高さを、範囲の中の音に当てる
    enum class Pen { Draw, DrawFreely, Erase };                             // DrawFreely = グリッドに合わせない
    Ptr drawControl(PianoRollScene&, juce::Point<int>, Pen);
    Ptr moveControlPoint(PianoRollScene&, juce::Point<int>, int point);
    Ptr selectLaneRange(PianoRollScene&, juce::Point<int>);
    // 画面 (PianoRollGestures_View.cpp)
    Ptr dragRuler(PianoRollScene&, juce::Point<int>);                       // クリック = シーク / 縦 = 横の拡大縮小
    Ptr playKeyboard(PianoRollScene&, juce::Point<int>);
    Ptr resizeLane(PianoRollScene&, juce::Point<int>);
}
