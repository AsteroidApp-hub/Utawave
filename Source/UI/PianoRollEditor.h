// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../Tracks/MidiClip.h"
#include "../AppSettings.h"
#include "GridSnapMath.h"

// MIDI クリップを編集する画面 (ピアノロール)。操作の一覧はショートカット一覧とヘルプを参照。
// 実装は役目ごとに 5 つのファイルに分けてある:
//   PianoRollEditor.cpp        組み立て / 位置と時刻の換算 / クリップとの読み書き / 追従 / ステップ入力
//   PianoRollEditor_Mouse.cpp  押す・動かす・離す・ホイール
//   PianoRollEditor_Edit.cpp   キー / ノートへの命令 / 元に戻す
//   PianoRollEditor_Lane.cpp   下の欄 (強さ・ピッチベンド・コントロールチェンジ)
//   PianoRollEditor_Draw.cpp   描画
class PianoRollEditor : public juce::Component,
                        public juce::ScrollBar::Listener
{
public:
    PianoRollEditor(MidiClip& clipRef, double projectBpm,
                    double initialFocusTimeSec = -1.0);
    ~PianoRollEditor() override;

    // ノート単発プレビュー用コールバック (note, velocity, isOn)
    // ピアノロールがクリック/矢印移動などでノートを試聴する際に呼ばれる
    std::function<void(int /*note*/, float /*velocity*/, bool /*isOn*/)> onPreviewNote;

    // ルーラー (小節番号バー) クリックでプレイヘッドを移動させたいときの通知。
    // 引数はクリップ先頭からの秒数 (>= 0)。MainComponent 側で
    // 「クリップ start position + 引数」を全体プレイヘッドに反映する。
    std::function<void(double /*secsInClip*/)> onSeek;

    // Space キーで再生 / 停止をトグルする通知。ピアノロールは独立ウィンドウ (always-on-top) の
    // ため、フォーカスがある間 Space がメイン画面のコマンドへ届かない。macOS は GlobalKeyMonitor が
    // Space をグローバル捕捉して消費するのでこの経路は使われないが、Windows/Linux にはそれが無く
    // Space が宙に浮いて「ピアノロールから再生できない」ため、keyPressed からこれを呼ぶ。
    std::function<void()> onTogglePlay;

    // 再生バー位置 (クリップ先頭からの秒数) を更新
    void setPlayheadPosition(double secs);

    // 自動ページング (再生バーがビュー外へ出たら次ページへ横スクロール) の ON/OFF。
    // アプリ全体設定 (AppPreferences::midiPagingEnabled) から MainComponent が設定する。
    // ルーラー右上の FOLLOW ボタンとも同期する。
    void setPagingEnabled(bool v);

    // FOLLOW ボタンでユーザーが追従を切替えたときの通知。
    // MainComponent がアプリ設定 (midiPagingEnabled) へ書き戻して永続化する。
    std::function<void(bool)> onFollowToggled;
    // 同じトラックでこのクリップの後ろにある MIDI クリップの開始 (絶対時刻)。自動延長はここで
    // 止める (重なると両方のノートが鳴るため・ユーザー決定 2026-12)。無ければ +inf
    std::function<double()> nextClipStartAbs;
    // プロジェクトのテンポ/拍子 (途中の変化も) を反映する。小節番号・グリッド・吸着・ステップの長さは
    // これで決まる (タイムラインの小節線と同じ)。変わった時だけ描き直す
    void setTiming(const AppSettings& project);

    // ツールチップの表示 ON/OFF (アプリ設定 showTooltips から MainComponent が設定)。
    // ピアノロールは独立ウィンドウ (別ピア) のため、メイン画面の TooltipWindow では
    // チップが出ない (JUCE は親と同じピアのコンポーネントしか対象にしない)。窓専用の
    // TooltipWindow をここで生成/破棄する。
    void setTooltipsEnabled(bool enabled);

    // グリッドモード変更
    void setSnapMode(SnapMode m) { snapMode = m; repaint(); }
    SnapMode getSnapMode() const { return snapMode; }

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void modifierKeysChanged(const juce::ModifierKeys&) override;
    bool keyPressed(const juce::KeyPress&) override;

    // juce::ScrollBar::Listener
    void scrollBarMoved(juce::ScrollBar*, double newRangeStart) override;

    // 編集後、MidiClip の MidiMessageSequence へ反映するコールバック
    std::function<void()> onChanged;

    // メイン画面と共通の Undo の履歴。渡すまでは Undo できない
    void setUndoManager(juce::UndoManager* um) { externalUndoManager = um; }

    // undo/redo で MidiClip が書き換わったときに、現在開いている
    // PianoRollEditor を見つけて reloadNotesFromClip() を呼ぶためのコールバック。
    // (Editor インスタンスではなく MainComponent 側で集中管理する経路)
    void setExternalReloadCallback(std::function<void(MidiClip*)> cb)
    {
        externalReloadCallback = std::move(cb);
    }

    // ピアノロールにフォーカスがある状態で Cmd+Z/Cmd+Shift+Z/Cmd+Y を押した時に呼ばれる。
    // 共有 UndoManager を直接 undo/redo すると、履歴の先頭が AudioClip 編集 (分割/削除等) の
    // 場合にタイムラインの選択生ポインタがダングリングしうるため、メイン側で
    // clearSelectionsAfterExternalEdit() を呼んでもらう (メイン経路の keyPressed と同じ後始末)。
    // false を返す間は共有の Undo/Redo を受け付けない (録音中など)
    std::function<bool()> externalUndoAllowed;
    void setExternalUndoRedoCallback(std::function<void()> cb)
    {
        externalUndoRedoCallback = std::move(cb);
    }

    // MidiClip 側のシーケンスが外部から書き換わった (undo/redo 等) ときに
    // 内部 Note 配列を再構築する。MidiNotesAction から呼ばれる。
    void reloadNotesFromClip();

    // ── ノート編集コマンド (右クリックメニュー / ショートカット。テストからも直接呼ぶ) ──
    void duplicateSelected();   // Cmd+D: 選択ノートを選択スパン分だけ後ろへ複製 (GRID 倍数へ切上げ)
    void quantizeNoteEnds();    // 終端を GRID の最寄りへ (長さ側のクォンタイズ。選択 / 無選択は全ノート)
    void equalizeLengths();     // 選択ノートの長さを「最も早いノート」の長さに揃える
    void resolveOverlaps();     // 同一ピッチの重なりをトリム (内包は後発を削除。選択 / 無選択は全ノート)

    // ── テスト用シーム (UtawaveTests がレーン編集をヘッドレスで駆動する) ──
    // sendNotificationSync で本物のボタン/コンボ経路 (onClick / onChange) を同期実行する
    void setPenModeForTests(bool v)      { penBtn.setToggleState(v, juce::sendNotificationSync); }
    bool getPenModeForTests() const      { return penMode; }
    void setCtrlLaneForTests(int idx)    { selectCtrlLane((CtrlLane) idx); }
    bool hasCtrlSelectionForTests() const { return ctrlSelActive; }
    int  getSelectedCountForTests() const { return (int) selected.size(); }
    void selectAllAndQuantizeForTests()  { selectAll(); quantizeSelected(); }
    void setStepModeForTests(bool v)
    {
        setMidiInputAvailable(true);   // ボタンは MIDI 接続中のみ有効なので先に開放
        stepBtn.setToggleState(v, juce::sendNotificationSync);
    }
    double getStepPosForTests() const { return stepPosSec; }

    // ── ステップ入力 (MIDI キーボードで順にノートを置く・I でトグル) ──
    // MainComponent が MIDI キーボードのノートを (message thread で) ここへ転送する。
    // 同時に押した鍵は同じ位置に和音として置き、全部離した時にカーソルが 1 ステップ進む。
    bool isStepInputActive() const { return stepMode; }
    void handleStepInputMidi(int note, float velocity, bool isOn);
    // MIDI キーボードが使える時だけステップ入力ボタンを出す (未接続では入力手段が無い)。
    // MainComponent が生成時 (openPianoRollFor) と接続状態の変化時 (applyMidiInputFromPrefs)
    // に設定する。切断時はステップ入力中でも解除する
    void setMidiInputAvailable(bool v);

    // Velocity 領域の高さ (境界ドラッグで調整可)。MainComponent がアプリ設定
    // (AppPreferences::pianoRollVelocityH) から生成時に適用し、変更を保存する
    void setVelocityAreaHeight(int h)
    {
        wantedVelocityH = h;
        fitVelocityArea();
        layoutLaneBox();
        repaint();
    }
    std::function<void(int)> onVelocityAreaResized;

private:
    struct Note
    {
        int    pitch    { 60 };
        float  velocity { 0.8f };
        double startSec { 0.0 };        // 時刻はすべてクリップの先頭からの秒
        double durationSec { 0.25 };
        bool operator==(const Note& o) const
        {
            return pitch == o.pitch
                && std::abs(velocity - o.velocity) < 1e-6f
                && std::abs(startSec - o.startSec) < 1e-9
                && std::abs(durationSec - o.durationSec) < 1e-9;
        }
    };
    static constexpr double kMinNoteSec  { 0.01 };
    static constexpr float  kMinVelocity { 0.01f };
    static constexpr int    minPitch = 0, maxPitch = 127;

    MidiClip&         clip;
    AppSettings       timing;     // テンポと拍子だけを使う (setTiming)
    std::vector<Note> notes;
    std::set<int>     selected;   // notes の番号
    std::vector<juce::MidiMessage> ctrlMsgs;         // ノート以外のイベント (時刻順)
    // クリップの端を縮めて隠れたノート (頭が範囲の外 = 鳴らない) の on/off。編集の対象にせず、そのまま書き戻す
    // (全選択して動かすと、範囲の中へ入って鳴り出すため)
    std::vector<juce::MidiMessage> hiddenNoteMsgs;

    void   rebuildNotesFromClip();
    void   writeNotesToClip();
    double clipEndSec() const;    // クリップの長さ (決まっていなければ、とても大きい値)

    // ── 組み立て ──
    void buildGridBox();
    void buildFollowAndPen();
    void buildStepInput();
    void buildLaneButton();
    void showInitialPlace(double timeSec);

    // ── 画面の位置 ──
    // 上から ボタンの段 / 小節番号の段 / ノートの面 (左に鍵盤) / 下の欄 (左に見出し) / 横スクロールバー
    enum class Zone { Toolbar, Ruler, LaneEdge, Keyboard, LaneHeader, Lane, Corner, Grid };
    Zone   zoneAt(juce::Point<int> p) const;
    bool   inGrid(juce::Point<int> p) const;
    int    topH() const       { return toolbarH + rulerH; }
    int    laneTop() const    { return getHeight() - velocityH; }
    int    laneBottom() const { return getHeight() - kScrollBarH; }
    int    pitchToY(int pitch) const;
    int    yToPitch(int y) const;
    int    timeToX(double secs) const;
    double xToTime(int x) const;
    double pixelsToSecs(int dx) const { return dx / juce::jmax(1e-9, pixelsPerSec); }

    static constexpr int kScrollBarH = 12;
    int    toolbarH     { 26 };
    int    rulerH       { 22 };
    int    keyboardW    { 48 };
    double pixelsPerSec { 200.0 };
    int    pitchHeight  { 14 };
    int    scrollX      { 0 };
    int    scrollY      { 0 };
    juce::Point<double> wheelRest;       // ホイールの 1 ピクセル未満の残り
    bool   zoomTime(double newPixelsPerSec, double keepTime, int x);
    void   zoomPitch(int newPitchHeight, int y);
    juce::ScrollBar hScrollBar { false };
    double contentSeconds() const;       // 横スクロールで動ける長さ
    int    maxScrollX() const;
    void   updateScrollBarRange();

    // ── グリッド ──
    // 線はタイムラインの小節線に合わせる (クリップの位置とテンポ・拍子の変化を含む)
    SnapMode       snapMode { SnapMode::Sixteenth };
    juce::ComboBox snapBox;
    bool   gridOn() const { return snapMode != SnapMode::Off; }
    double snapTimeSecs(double secs) const;              // 最寄りのグリッド線 (Off ならそのまま)
    double nextGridLine(double secs) const;              // secs より後の最初のグリッド線
    double beatsBetween(double a, double b) const;
    double moveByBeats(double secs, double beats) const; // 拍で進める / 戻す
    double stepBeats(SnapMode mode, double secs) const;  // 音価の拍数 (1/1 は secs のある小節の長さ)
    void   drawGridLines(const std::function<void(int x, GridSnapMath::Line, int bar1)>& draw) const;

    // ── マウス ──
    enum class HitKind { None, NoteBody, NoteLeftEdge, NoteRightEdge };
    struct HitResult { int noteIdx { -1 }; HitKind kind { HitKind::None }; };
    enum class DragMode { None, MoveNotes, ResizeLeft, ResizeRight, RubberBand, AdjustVelocity,
                          CreateNote, ResizeVelocityArea, DrawCtrl, SelectCtrlRange, RulerDrag,
                          AuditionKey, VelocityRamp, MoveCtrlPoint };
    static constexpr int kNoteDragStartPx = 3;   // これ未満の動きはクリックの手ぶれとみなす
    DragMode         dragMode { DragMode::None };
    juce::Point<int> dragStart;
    bool             dragMoved { false };        // 押してから手ぶれ以上に動いたか
    HitResult hitTestNote(juce::Point<int> p) const;
    void updateHoverCursor(juce::Point<int> pos, const juce::ModifierKeys& mods);

    void openMenuAt(juce::Point<int> pos);
    void pressRuler(int x);
    void pressKeyboard(int y);
    void pressLane(const juce::MouseEvent& e);
    void pressGrid(const juce::MouseEvent& e);
    void pressNote(HitResult hit, const juce::ModifierKeys& mods);
    void beginVelocityDrag(int noteIdx, bool fromGrid, juce::Point<int> pos);
    void beginVelocityRamp(juce::Point<int> pos);

    bool dragLostItsNotes() const;
    void dragNotes(int dx, int dy);
    void dragNoteEdges(int dx);
    void dragNewNote(juce::Point<int> pos);
    void dragRubberBand(juce::Point<int> pos);
    void dragVelocity(juce::Point<int> pos, int dy);
    void dragVelocityRamp(juce::Point<int> pos);
    void dragCtrlPoint(juce::Point<int> pos, const juce::ModifierKeys& mods);
    void dragAudition(int y);
    void dragRuler(int dx, int dy);
    void dropCtrlPoint();

    std::vector<Note>    dragOrigNotes;          // 動かす前の選んだノート (selected と同じ順)
    juce::Rectangle<int> rubberBand;
    std::set<int>        rubberBaseSelection;    // 範囲選択を始めた時の選択 (Shift で足す時)
    int    createdNoteIdx  { -1 };               // ペンで作っている途中のノート
    double createdStartSec { 0.0 };
    int    velocityIdx     { -1 };               // 強さを変えている棒
    std::vector<std::pair<int, float>> velDragOrig;   // (ノートの番号, もとの強さ)
    bool   velDragFromGrid { false };            // ノートの面で掴んだ (動かした量だけ増減する)
    double rampT0 { 0.0 }, rampT1 { 0.0 };       // 強さをまとめて付ける線
    float  rampV0 { 0.0f }, rampV1 { 0.0f };
    int    velResizeStartH { 80 };
    int    auditionPitch   { -1 };               // 押している鍵
    // 小節番号の段: クリック = シーク (離した時) / 縦ドラッグ = 横の拡大縮小
    bool   rulerSeekArmed      { false };
    bool   rulerZooming        { false };
    double rulerZoomStartPps   { 200.0 };
    double rulerZoomAnchorTime { 0.0 };
    int    rulerZoomAnchorX    { 0 };

    // ── キーとノートへの命令 ──
    bool keyWithCommand(const juce::KeyPress& k);
    bool keyArrow(const juce::KeyPress& k);
    bool keyAlone(const juce::KeyPress& k);
    std::vector<int> targetNotes() const;
    void changeNotes(const std::function<void()>& change);
    void eraseNotes(const std::set<int>& indices);
    int  addSelectedNote(const Note& n);
    void setNoteLength(Note& n, double secs) const;
    void addCopies(const std::vector<Note>& copies);
    void extendClipToFit(double noteEndSec);
    void clampGroupMove(const std::vector<Note>& origs, double& dt, int& dPitch) const;
    int  createNoteAt(juce::Point<int> pos);
    void splitNoteAt(int noteIdx, double secs);
    void selectAll();
    void deleteSelected();
    void copySelected();
    void cutSelected();
    void pasteAtPlayhead();
    void nudgeSelected(double secs, int semis);
    void legatoSelected();
    void quantizeSelected();
    void showNoteContextMenu();
    double            defaultNoteDurSec { 0.25 };   // グリッドが Off の時に作るノートの長さ
    std::vector<Note> clipboard;
    double            clipboardMinStart { 0.0 };

    // ── 元に戻す ──
    juce::UndoManager* externalUndoManager { nullptr };
    std::function<void(MidiClip*)> externalReloadCallback;
    std::function<void()>          externalUndoRedoCallback;
    juce::MidiMessageSequence pendingBeforeSeq;      // 編集前の中身
    double                    pendingBeforeDur { 0.0 };
    bool                      pendingCommit { false };
    bool                      gestureActive { false };   // ドラッグ中 (離すまで確定しない)
    void snapshotForUndo();
    void commitPendingUndoAction();
    void undoOrRedo(bool redo);

    // ── 下の欄 ──
    enum class CtrlLane { Velocity = 0, PitchBend, Modulation, Expression, Pan, Sustain };
    CtrlLane         ctrlLane { CtrlLane::Velocity };
    juce::TextButton laneBtn;                        // 欄の種類を選ぶ (短い名前。押すと正式な名前の一覧)
    void selectCtrlLane(CtrlLane lane);
    void showLaneMenu();
    void layoutLaneBox();
    // 高さは境目のドラッグで変えられ、アプリ全体の設定として覚える
    static constexpr int kVelMinH        { 40 };
    static constexpr int kVelMaxH        { 400 };
    static constexpr int kGridMinH       { 100 };    // ノートの面を最低これだけ残す
    static constexpr int kVelResizeHitPx { 4 };
    int  velocityH       { 80 };
    int  wantedVelocityH { 80 };                     // 利用者が決めた高さ。窓が低い間は velocityH だけを縮める
    void fitVelocityArea();

    int   hitTestVelocityBar(juce::Point<int> p) const;   // ノートの番号。無ければ -1
    float velocityFromY(int y) const;
    static juce::String velocityText(float velocity);

    static bool         msgMatchesLane(const juce::MidiMessage& m, CtrlLane lane);
    static int          laneMessageValue(const juce::MidiMessage& m, CtrlLane lane);
    static const char*  laneShortName(CtrlLane lane);
    static juce::String laneValueText(CtrlLane lane, int value);
    juce::String        laneName(CtrlLane lane) const;
    juce::MidiMessage   makeLaneMessage(CtrlLane lane, int value, double t) const;
    int    laneValueFromY(int y, CtrlLane lane) const;    // ピッチベンド 0..16383 / その他 0..127
    int    laneValueToY(int value, CtrlLane lane) const;
    int    laneEffectiveValueAt(double t, CtrlLane lane) const;   // その時刻に効いている値
    double lastLaneSec() const { return clip.getDuration() > 0.0 ? juce::jmax(0.0, clip.getDuration() - 1e-4) : 1.0e9; }
    void   removeLaneEventsBetween(double t1, double t2, CtrlLane lane);
    int    insertLaneEvent(const juce::MidiMessage& m);   // 時刻順に入れる。入った場所を返す

    static constexpr int    kCtrlPointHitPx { 6 };
    static constexpr double kCtrlStepSec    { 0.01 };     // グリッドに合わせずに描く時の、点の間隔
    int    hitTestCtrlPoint(juce::Point<int> p) const;    // ctrlMsgs の番号。無ければ -1
    int    ctrlPointIdx  { -1 };                          // 掴んでいる点
    void   applyCtrlDragPoint(juce::Point<int> pos, bool erase);
    double ctrlDragLastT { -1.0 };
    int    ctrlDragLastV { 0 };
    bool   ctrlErasing   { false };
    bool   ctrlFreeDraw  { false };
    // 時間の範囲選択 (Delete でまとめて消す)
    bool   ctrlSelActive  { false };
    double ctrlSelT1      { 0.0 };
    double ctrlSelT2      { 0.0 };
    double ctrlSelAnchorT { 0.0 };
    void   deleteCtrlSelection();
    // ダブルクリックした所の値を数字で入れる
    std::unique_ptr<juce::TextEditor> ctrlValueEditor;
    double ctrlValueEditT { 0.0 };
    void beginCtrlValueEdit(juce::Point<int> pos);
    void applyCtrlValueEdit(const juce::String& text);
    void closeCtrlValueEditor(bool apply, bool backToRoll);
    // カーソルの脇に出す今の値
    juce::String     ctrlReadout;
    juce::Point<int> ctrlReadoutPos;
    void setReadout(const juce::String& text, juce::Point<int> pos);
    void clearReadout();

    // ── 描画 ──
    void drawRulerAndGrid(juce::Graphics&) const;
    void drawOutsideClip(juce::Graphics&, int top, int bottom) const;
    void drawKeyboard(juce::Graphics&) const;
    void drawNotes(juce::Graphics&) const;
    void drawLaneFrame(juce::Graphics&) const;
    void drawVelocityBars(juce::Graphics&) const;
    void drawCtrlLane(juce::Graphics&) const;
    void drawCursors(juce::Graphics&) const;
    void drawDragGuides(juce::Graphics&) const;
    void drawValueReadout(juce::Graphics&) const;
    void clipToLane(juce::Graphics&) const;
    void repaintKeyboard() { repaint(0, topH(), keyboardW, getHeight()); }
    juce::Colour noteColour(int noteIdx) const;
    static juce::String noteNameFor(int pitch);

    // ── 試聴 / 再生バー / 追従 ──
    int  previewActiveNote { -1 };
    void firePreview(int note, float velocity, double durationSec);
    double playheadSec { -1e9 };       // -1e9 = 未設定 (描かない)。それ以外の負の値は「クリップより前」
    bool   pagingEnabled { false };
    bool   followSuspended { false };  // 自分で横へスクロールして再生バーが見えなくなった間は、追わない
    void   noteManualHScroll();
    bool   penMode { false };
    juce::DrawableButton followBtn { "follow", juce::DrawableButton::ImageOnButtonBackground };
    juce::DrawableButton penBtn    { "pen",    juce::DrawableButton::ImageOnButtonBackground };
    std::unique_ptr<juce::TooltipWindow> tooltipWin;

    // ── ステップ入力 ──
    juce::DrawableButton stepBtn { "step", juce::DrawableButton::ImageOnButtonBackground };
    juce::ComboBox stepLenBox;
    bool           midiInputAvailable { false };
    bool           stepMode { false };
    SnapMode       stepLenMode { SnapMode::Eighth };
    bool           stepLenUserSet { false };       // 選んでいなければ、始める時に GRID から引き継ぐ
    double         stepPosSec { 0.0 };             // 次に置く位置
    std::set<int>  stepHeldKeys;                   // 押している鍵 (全部離すと 1 つ進む)
    double         stepChordPos { 0.0 };           // 今置いている和音の位置
    void stepModeChanged();
    void moveStepCursor(double newPos);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PianoRollEditor)
};
