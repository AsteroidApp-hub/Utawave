// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "PianoRollGesture.h"
#include "PianoRollPainter.h"
#include "PianoRollToolbar.h"

/** MIDI クリップを編集する画面 (ピアノロール)。操作の一覧はショートカット一覧とヘルプを参照。
    ここは部品をつないで、マウスとキーを振り分けるだけ。中身は:
      ノートの編集と元に戻す NoteEditor / ピッチベンドなど ControlEvents / グリッド MidiGrid / ステップ入力 StepInput (Source/Edit)
      画面の位置 PianoRollLayout / マウス操作 PianoRollGesture / 描画 PianoRollPainter / 上の段 PianoRollToolbar / 試聴 NotePreview */
class PianoRollEditor : public juce::Component,
                        private juce::ScrollBar::Listener
{
public:
    // firstShown = 開いた時に見せる時刻 (クリップの先頭からの秒)。負なら先頭
    PianoRollEditor(MidiClip&, double projectBpm, double firstShown = -1.0);

    NoteEditor&       getNotes()   { return scene.edit; }
    PianoRollScene&   getScene()   { return scene; }
    PianoRollToolbar& getToolbar() { return toolbar; }

    // 外で変わったものを写す
    void reloadNotesFromClip();
    void setTiming(const AppSettings& project);       // 途中の変化も含むテンポと拍子
    void setPlayheadPosition(double secs);            // クリップの先頭からの秒。クリップより前なら負
    void setMidiInputAvailable(bool);                 // MIDI キーボードをつないでいる間だけ、ステップ入力を使える

    // 設定
    void setSnapMode(SnapMode);
    void setPagingEnabled(bool);                      // 再生バーが画面の外へ出たら、次のページへ送る
    void setVelocityAreaHeight(int);
    void setTooltipsEnabled(bool);
    void showLane(ControlKind);                       // 下の欄に出すもの

    bool isFollowingPlayhead() const { return toolbar.follow.getToggleState() && ! followSuspended; }
    bool isStepInputActive() const { return scene.step.isOn(); }
    void handleStepInputMidi(int note, float velocity, bool isOn) { scene.step.note(note, velocity, isOn); }

    // 画面から外へ
    std::function<void(int note, float velocity, bool isOn)>& onPreviewNote { scene.preview.play };
    std::function<void(int height)>& onVelocityAreaResized { scene.laneResized };
    std::function<void(double)> onSeek;               // クリップの先頭からの秒
    std::function<void()>       onTogglePlay;         // 別の窓なので、Space はメイン画面へ届かない
    std::function<void(bool)>   onFollowToggled;
    std::function<bool()>       undoAllowed;          // false の間は元に戻さない (録音中など)
    std::function<void()>       onUndoRedo;           // 音声の編集が戻ることもあるので、メイン画面にも後始末をしてもらう

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override { scene.hideReadout(); }
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void modifierKeysChanged(const juce::ModifierKeys&) override;
    bool keyPressed(const juce::KeyPress&) override;

private:
    using Zone = PianoRollLayout::Zone;

    // 組み立てと表示 (PianoRollEditor.cpp)
    void connectScene();
    void connectToolbar();
    void showFirstPlace(double secs);
    void viewChanged();                               // 拡大・スクロール・欄の高さが変わった
    void scrollTo(double secs, int leftMargin);
    void scrolledByHand();
    void scrollBarMoved(juce::ScrollBar*, double newStart) override;
    void stepInputToggled();
    void showStepCursor();
    void openValueEntry(juce::Point<int>);            // 下の欄の値を数字で入れる
    void closeValueEntry(bool backToRoll);
    void applyValueEntry(double secs);

    // マウスとキー (PianoRollEditor_Input.cpp)
    PianoRollGestures::Ptr press(const juce::MouseEvent&);
    PianoRollGestures::Ptr pressLane(const juce::MouseEvent&);
    PianoRollGestures::Ptr pressNotes(const juce::MouseEvent&);
    PianoRollGestures::Ptr pressNote(PianoRollScene::NoteHit, const juce::MouseEvent&);
    void updateCursor(juce::Point<int>, const juce::ModifierKeys&);
    void openNoteMenu(juce::Point<int>);
    void openLaneMenu();
    bool keyWithCommand(const juce::KeyPress&);
    bool keyArrow(const juce::KeyPress&);
    bool keyAlone(const juce::KeyPress&);
    void selectAll();
    void deleteSelection();
    void nudge(double secs, int semitones);
    void undoOrRedo(bool redo);
    bool isPenOn() const { return toolbar.pen.getToggleState(); }

    PianoRollScene         scene;
    PianoRollLayout&       layout { scene.layout };
    PianoRollPainter       painter { scene };
    PianoRollGestures::Ptr gesture;                   // 押している間だけ

    PianoRollToolbar toolbar;
    juce::TextButton laneButton;                      // 下の欄に出すものを選ぶ (短い名前。押すと正式な名前の一覧)
    juce::ScrollBar  scrollBar { false };
    std::unique_ptr<juce::TextEditor>    valueEntry;
    std::unique_ptr<juce::TooltipWindow> tooltips;
    juce::Point<double> wheelRest;                    // ホイールの 1 ピクセル未満の残り
    bool followSuspended { false };                   // 自分で横へスクロールして再生バーが見えなくなった間は、追わない
    bool midiInputAvailable { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PianoRollEditor)
};
