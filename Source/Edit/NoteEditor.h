// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <set>
#include "ControlEvents.h"
#include "MidiGrid.h"

struct MidiNote   // 時刻はすべて、クリップの先頭からの秒
{
    int    pitch    { 60 };
    float  velocity { 0.8f };
    double start    { 0.0 };
    double length   { 0.25 };
    double end() const { return start + length; }
    bool operator==(const MidiNote& o) const
    {
        return pitch == o.pitch && std::abs(velocity - o.velocity) < 1e-6f
            && std::abs(start - o.start) < 1e-9 && std::abs(length - o.length) < 1e-9;
    }
};

/** 1 つの MIDI クリップの編集 (ピアノロールの中身。画面は知らない)。ノートと選択を持ち、命令で変えて、クリップへ書き戻す。
    begin → notes / controls を変える → store。続けて行う変更は 1 回の Undo にまとまる。 */
class NoteEditor
{
public:
    NoteEditor(MidiClip&, double bpm);

    static constexpr double kShortestSecs { 0.01 };
    static constexpr float  kQuietest     { 0.01f };
    static constexpr int    kHighestPitch { 127 };

    MidiClip&             clip;
    MidiGrid              grid;
    std::vector<MidiNote> notes;
    std::set<int>         selected;               // notes の番号
    ControlEvents         controls;               // ノート以外
    int                   generation { 0 };       // load のたびに増える。覚えていた番号が使えなくなった印

    std::function<void()>   onStored;             // クリップへ書いた (または読み直した)
    std::function<void()>   onRedraw;
    std::function<void()>   onLoaded;
    std::function<double()> nextClipStart;        // 同じトラックで、このクリップの後ろにあるクリップの始まり (曲の時刻)。自動で延ばすのはここまで

    void   load();                                // クリップから読む。選択は、中身が同じノートへ付け直す
    void   store();                               // クリップへ書く
    double endSecs() const;                       // クリップの長さ (決まっていなければ、とても大きい値)
    double lastControlSecs() const { return clip.getDuration() > 0.0 ? juce::jmax(0.0, clip.getDuration() - 1e-4) : 1.0e9; }
    int    channel1() const { return juce::jlimit(1, 16, clip.getChannel() + 1); }

    // ── 元に戻す (履歴はメイン画面と共通) ──
    void setUndoManager(juce::UndoManager* um) { undo = um; }
    std::function<void(MidiClip*)> onReload;      // 元に戻した時に、そのクリップを今開いている画面に読み直させる
    void begin();                                 // 編集の前に呼ぶ。次のメッセージで 1 回分として確定する
    void setHolding(bool);                        // ドラッグの間は確定を待つ (細かく分かれて積まれないように)
    void commit();
    juce::UndoManager* undoManager() const { return undo; }

    // ── 選択 ──
    void selectAll();
    void selectOnly(int index) { selected = { index }; redraw(); }

    // ── 命令。選んだノートに (1 つも選んでいない時に全部を対象にするのは quantize… と resolveOverlaps だけ) ──
    int  add(const MidiNote&);                    // 足して選ぶ。番号を返す
    int  create(double at, int pitch);            // グリッドに合わせて 1 つ作って選ぶ (store は呼ぶ側)。クリップの外なら -1
    void remove(int index);
    void deleteSelected();
    void split(int index, double at);             // 押した位置ちょうどで分ける
    void nudge(double secs, int semitones);
    void legato();                                // 次に始まるノートの頭まで伸ばす
    void quantizeStarts();
    void quantizeEnds();
    void equalizeLengths();                       // いちばん早く始まるノートの長さにそろえる
    void resolveOverlaps();                       // 同じ高さの重なりを無くす
    void copy();
    void cut() { copy(); deleteSelected(); }
    void paste(double at);                        // at がクリップの外なら、今あるノートの後ろへ
    void duplicate();                             // 選んだ範囲の長さだけ後ろへ

    void setLength(MidiNote&, double secs) const; // クリップの終わりまで・最短 kShortestSecs
    // 全員がクリップの範囲と音域に収まる所で止める (1 つずつ端で止めると、和音やリズムの形が崩れる)
    void clampMove(const std::vector<MidiNote>& group, double& secs, int& semitones) const;
    // ノートの終わりがクリップからはみ出すなら、クリップを次の小節線まで延ばす
    void extendClipTo(double noteEnd);
    void redraw() const { if (onRedraw) onRedraw(); }

private:
    std::vector<int> targets() const;
    void change(const std::function<void()>&);    // 命令 1 つ分。何も変わらなければ、クリップも履歴も触らない
    void eraseAll(const std::set<int>&);
    void addCopies(const std::vector<MidiNote>&);

    // クリップの端を縮めて隠れたノート (頭が範囲の外 = 鳴らない)。編集の対象にせず、そのまま書き戻す
    // (全部を選んで動かすと、範囲の中へ入って鳴り出すため)
    std::vector<juce::MidiMessage> hidden;
    std::vector<MidiNote> clipboard;

    juce::UndoManager*        undo { nullptr };
    juce::MidiMessageSequence beforeEvents;       // begin の時の中身
    double                    beforeLength { 0.0 };
    bool                      pending { false }, holding { false };

    JUCE_DECLARE_WEAK_REFERENCEABLE(NoteEditor)
};
