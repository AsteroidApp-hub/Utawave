// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../Edit/ClipClipboard.h"
#include "../Edit/ClipCommands.h"
#include "../Edit/FadeCommands.h"
#include "../Edit/TakeCommands.h"
#include "../Localisation.h"
#include "ClipAraTools.h"
#include "ClipStretchTools.h"
#include "InlineNameEditor.h"
#include "TimelinePainter.h"
#include "TimelineRuler.h"

/** タイムラインの画面。部品をつなぎ、マウスとスクロールを受け取る。中身は次の部品が持つ:
      TimelineScene   … 画面の状態 (曲・選択・表示の位置・設定)。TimelineLayout = 位置の計算
      TimelineGesture … 押してから離すまでの 1 つの操作。種類ごとに 1 つのクラス
      TimelinePainter … 描画
      Source/Edit     … 編集そのもの (選択 / 範囲 / Undo / コピー / フェード / テイク / MIDI)
    ファイルは、マウス = _Mouse / 右クリック = _ContextMenu / 名前とマーカー = _Names / 拡大とスクロール = _Zoom。 */
class TimelineView : public juce::Component,
                     public juce::FileDragAndDropTarget,
                     private juce::ScrollBar::Listener,
                     private juce::Timer
{
    TimelineScene   scene;
    TimelineLayout& layout    { scene.layout };
    EditSession&    session   { scene.session };
    ClipSelection&  selection { session.selection };
    RangeSelection& range     { session.range };
    ClipEditor&     edit      { session.edit };
    ClipClipboard   clipboard;

public:
    explicit TimelineView(TrackManager&);
    ~TimelineView() override;

    TimelineScene& getScene()   { return scene; }
    EditSession&   getSession() { return session; }
    TimelineRuler& getRuler()   { return ruler; }
    const TimelineRuler& getRuler() const { return ruler; }
    ClipAraTools   ara { session };   // ARA (クリップ単位)。プラグインの一覧や編集画面は MainComponent がつなぐ

    // ── 外への知らせと頼みごと ──
    std::function<void(double)>&         onSeek              { scene.seek };
    std::function<void(double, double)>& onSetSelectionRange { scene.selectRange };       // ドラッグで選んだ範囲
    std::function<void()>                onSelectionChanged;                              // クリップ / 範囲の選択が変わった
    std::function<void(int)>             onVerticalScroll;
    // クリップを全トラックより下へ落とした時: 新しいトラックを作って移す (元の行と、元のクリップ)
    std::function<void(const ClipState&, bool stereo, Lane* from, AudioClip*)>& onMoveClipToNewTrack { scene.moveToNewTrack };
    std::function<void(MidiClip*, Track*)> onMidiClipDoubleClicked;                       // ピアノロールを開く
    std::function<void(MidiClip*)>       onMidiClipWillBeRemoved;                         // 開いているピアノロールを閉じる
    std::function<void(MidiClip*)>       onMidiClipContentChanged;                        // 開いているピアノロールを読み直す
    std::function<void()>                onWaveformRefreshNeeded;                         // 波形ファイルが差し替わった。読み終わるまで描き直す
    std::function<void(double bpm)>      onApplyDetectedBpm;
    std::function<juce::File()>          getAudioFolder;                                  // 結合した音声の保存先
    // ファイルのドロップ。track = -1 なら新しいトラック
    std::function<void(const juce::Array<juce::File>&, double secs, int track)> onImportAudioFiles;
    std::function<void(const juce::File&, double secs)> onImportMidi;

    void setUndoManager(juce::UndoManager* um)           { edit.setUndoManager(um); }
    void setEditChangeCallback(std::function<void()> cb) { edit.onEdited = std::move(cb); }
    // 取り除いた AudioClip を、再生が読み終わるまで預ける先 (AudioEngine::deferClipDestruction)
    void setEditBeforeChangeCallback(EditActions::ClipSink cb) { edit.discard = std::move(cb); }

    // ── 曲の設定と環境設定 ──
    void setAppSettings(const AppSettings&);
    void setBpm(double);
    void setSampleRate(double sr) { scene.sampleRate = sr; }
    void setSwipeCompEnabled(bool on)     { scene.swipeComping = on; }
    void setHighlightUsedTakes(bool on)   { scene.highlightUsedTakes = on; repaint(); }
    void setTimeStretchEnabled(bool on);
    void setWaveformImageBudgetBytes(size_t bytes) { painter.waves.setBudgetBytes(bytes); }   // 計測とテスト用

    // ── 表示 ──
    void   refresh();                                  // トラックやクリップが変わった後に
    void   setPlayheadPosition(double secs);
    double getHorizontalZoom() const { return layout.pixelsPerBeat; }   // 1 拍の幅 (px)。曲に保存する
    double maxPixelsPerBeat() const;
    void   setHorizontalZoom(double pixelsPerBeat);
    void   zoomToFitAll();
    double getScrollX() const { return layout.scrollX; }
    int    getScrollY() const { return layout.scrollY; }
    void   setScrollY(int y)  { layout.scrollY = y; repaint(); }
    void   scrollTrackIntoView(int trackIdx);          // 上の部分が見えるまで、最小限だけ

    // ARA プラグインが解析中のファイル (絶対パス → 進み具合 0..1・不明は -1)
    void setAraAnalysing(std::map<juce::String, float>);
    // MIDI 録音中の印 (録音待機中の MIDI トラックに、録音を始めた位置から再生バーまで)
    void setMidiRecordingIndicator(bool active, double from);

    // 変わった所だけを描き直す。全部を描くと、長い波形では画面が固まる
    void repaintTimeRange(double from, double to);     // 波形の読み込みが進んだクリップ
    void repaintRecordingArea();                       // 録音中の波形の全体 (1 秒に 20 回)
    void repaintLiveLeadingEdge();                     // その先端だけ (画面の更新ごと。再生バーに密着させる)

    // ── 外で曲を変えた時 ──
    // 元に戻す / 別の曲を開くなどの後。選択を外し、名前の入力も取り消す (対象が消えていることがある)
    void clearSelectionsAfterExternalEdit();
    // クリップを消すかもしれない処理 (録音の停止など) の前に。動かしている途中の操作も捨てる
    void abortMouseDragForExternalEdit();

    // ── 編集 (キーとメニューから)。中身は Source/Edit の …Commands ──
    bool hasSelectedClip()      const { return selection.primary.valid(); }
    bool hasSelectedCrossfade() const { return selection.crossfade.valid(); }
    bool hasSelectedMidiClip()  const { return selection.hasMidi(); }
    void selectAllClips()             { selection.selectAllVisible(); repaint(); }
    void deleteSelectedClips()        { ClipCommands::deleteClips(session); }
    void deleteSelectedMidiClip()     { ClipCommands::deleteMidiClips(session); }
    void deleteSelectedAudioAndMidi() { ClipCommands::deleteSelected(session); }
    void deleteSelectedCrossfade()    { ClipCommands::deleteCrossfade(session); }
    void deleteSelectionRange()       { ClipCommands::deleteRange(session); }
    void nudgeSelectedClips(double seconds) { ClipCommands::nudge(session, seconds); }
    void duplicateSelectedClips()     { ClipCommands::duplicate(session); }
    void copySelectedClips()          { clipboard.copy(session); }
    void cutSelectedClips()           { clipboard.cut(session); }
    void pasteAtPlayhead(Track* preferredTrack = nullptr) { clipboard.paste(session, scene.playheadSecs, preferredTrack); }
    void clearClipboard()             { clipboard.clear(); }
    juce::Array<juce::File> getClipboardFiles() const { return clipboard.files(); }
    void consolidateSelectedClips();
    using FadeOpMode = FadeCommands::Mode;
    void applyCrossfadeToSelection(FadeOpMode mode = FadeOpMode::CrossfadeOnly) { FadeCommands::apply(session, mode, scene.settings.zeroCrossingFade); }
    bool applyClipStretch(Track* track, AudioClip* clip, double ratio, bool anchorEnd, std::optional<int> newKey = {})
    { return ClipStretchTools::apply(session, track, clip, ratio, anchorEnd, newKey); }
    void changeClipKey(const ClipRef& ref, int semitones) { ClipStretchTools::changeKey(session, ref, semitones); }
    int  replaceClipFilesUndoable(const std::map<juce::String, juce::File>& fileMap, const juce::String& undoName)
    { return ClipStretchTools::replaceFiles(session, fileMap, undoName); }

    // ── MIDI ──
    void mergeSelectedMidiClips(Track&);
    void quantizeMidiClip(MidiClip&);                  // グリッドが Off なら何もしない
    // 録音した MIDI を小節単位のクリップにして置く。newTransaction = false なら、直前と同じ Undo 1 回分に含める
    // (複数トラック同時の録音)。置いたら true
    bool placeRecordedMidiClip(Track*, const std::vector<juce::MidiMessage>& events, double stopPos, bool newTransaction = true);

    // ── テイクの採用。選択から (Shift+↑) / 決まった行から (その行の ↑ ボタン) ──
    bool copySelectionRangeToRecLane()                       { return afterTake(TakeCommands::promoteFocused(session)); }
    bool promoteTakeLane(int trackIdx, int laneIdx)          { return afterTake(TakeCommands::promoteLane(session, trackIdx, laneIdx)); }
    bool canPromoteTakeLane(int trackIdx, int laneIdx) const { return TakeCommands::canPromoteLane(session, trackIdx, laneIdx); }
    bool toggleFocusLaneSolo()                               { return TakeCommands::toggleSolo(session); }

    // ── 範囲選択。ルーラーのループ範囲とは別のもの ──
    void   setSelectionRange(double start, double end, bool active);
    bool   hasSelectionRange() const { return range.exists(); }
    double getSelectionStart() const { return range.start; }
    double getSelectionEnd()   const { return range.end; }
    int    getSelectionFocusTrack() const { return range.row().track; }
    int    getSelectionFocusLane()  const { return range.row().lane; }
    void   setSelectionFocus(int trackIdx, int laneIdx) { range.setRow({ trackIdx, laneIdx }); repaint(); }
    bool   moveSelectionFocusLane(int delta);          // 範囲が無ければ、選んでいるクリップの範囲から始める
    // P キー: 範囲選択、無ければ選んでいるクリップ全体。どちらも無ければ false
    bool   getRangeForRulerFromSelection(double& start, double& end) const;
    std::vector<int> getInvolvedTrackIndices() const;  // 選択に関わるトラック (トラック欄の強調に使う・昇順)

    // ── ルーラーとマーカー ──
    void setRulerRange(double start, double end, bool active) { ruler.setLoopRange(start, end, active); }
    void setMarkers(const std::vector<Marker>& m)  { ruler.setMarkers(m); }
    const std::vector<Marker>& getMarkers() const  { return ruler.getMarkers(); }
    void addMarkerAtTime(double secs, const juce::String& name = {});   // グリッドへ寄せ、名前の入力を始める
    void addMarkersNoEdit(const std::vector<std::pair<double, juce::String>>&);   // 取り込み用。寄せず、入力も始めない
    bool jumpToNextMarker(double from, double& found) const;
    bool jumpToPrevMarker(double from, double& found) const;
    void beginMarkerNameEdit(int index);
    void commitMarkerNameEdit() { markerName.close(true); }   // 別の操作で入力を捨てないため

    void paint(juce::Graphics&) override;
    void resized() override;
    bool isInterestedInFileDrag(const juce::StringArray&) override;
    void filesDropped(const juce::StringArray&, int x, int y) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    bool afterTake(bool promoted) { if (promoted) refresh(); return promoted; }
    void repaintInRow(int trackIdx, double from, double to);
    void takeFocus() { if (isShowing() || isOnDesktop()) grabKeyboardFocus(); }   // 画面に載せないテストでは呼ばない

    // ── マウス ──
    void hold(TimelineGestures::Ptr);                            // 操作を始める (空なら、動かすものが無い)
    bool pressOnMidi(const juce::MouseEvent&);
    void pressOnEmptyArea(const juce::MouseEvent&);
    bool pressOnCrossfade(const juce::MouseEvent&, const ClipRef&);
    void pressOnClip(const juce::MouseEvent&, const ClipRef&);
    void selectPressedClip(const ClipRef&);
    void seekOnPress(const juce::MouseEvent&, const ClipRef&, ClipGrip);
    bool editGainPoint(const juce::MouseEvent&, const ClipRef&);
    void splitClip(const ClipRef&, double at);
    void setHovered(AudioClip*, ClipGrip);
    void setCutLine(bool shown, int x);
    juce::MouseCursor cursorAt(const juce::MouseEvent&, const ClipRef&) const;
    void createMidiClipInBar(Track&, double at);

    // ── 右クリックメニュー ──
    void openClipMenu(const ClipRef&);
    void addKeyItems(class ActionMenu&, const AudioClip&);
    void openMidiMenu(const MidiClipRef&);

    // ── 名前の入力 ──
    void editClipName(const ClipRef&);
    void renameMarker(int index, const Marker& was, const juce::String& name);

    // ── 拡大とスクロール ──
    void scrollBarMoved(juce::ScrollBar*, double) override;
    void timerCallback() override;
    void showAt(double newPixelsPerBeat, double newScrollX);
    void zoomAround(double newPixelsPerBeat, double secs, double x);
    void deferWavesWhileZooming();
    void deferWavesWhileScrolling();
    void zoomByButton(double steps);              // steps > 0 で拡大
    void zoomWaves(double steps);                 // 同上 (波形の振幅)
    void resetWaveZoom();
    void scrollByRows(int steps);                 // steps > 0 で下へ
    int  scrollableHeight() const;
    int  maxScrollY() const;
    void scrollVerticallyTo(int y);
    void wheelZoom(int mouseX, double delta);
    void wheelSideways(double delta);
    void wheelRows(double delta);

    // 右の列 (縦のスクロールバー) と下の行 (横のスクロールバー)。拡大のボタンもここに並ぶ
    static constexpr int kBarSpace { 18 };
    TimelineRuler    ruler;
    juce::ScrollBar  hScrollBar { false }, vScrollBar { true };
    enum class ZoomAxis { time, amplitude };
    enum class ZoomAction { out, in, reset };
    struct ZoomButton final : juce::Button
    {
        ZoomButton(ZoomAxis a, ZoomAction z) : juce::Button(juce::String()), axis(a), action(z) {}
        void paintButton(juce::Graphics&, bool over, bool down) override;
        const ZoomAxis axis;
        const ZoomAction action;
    };
    ZoomButton hZoomOutBtn   { ZoomAxis::time, ZoomAction::out };
    ZoomButton hZoomInBtn    { ZoomAxis::time, ZoomAction::in };
    ZoomButton hZoomResetBtn { ZoomAxis::time, ZoomAction::reset };
    ZoomButton vZoomOutBtn   { ZoomAxis::amplitude, ZoomAction::out };
    ZoomButton vZoomInBtn    { ZoomAxis::amplitude, ZoomAction::in };
    ZoomButton vZoomResetBtn { ZoomAxis::amplitude, ZoomAction::reset };

    TimelinePainter       painter { scene };
    TimelineGestures::Ptr gesture;                 // 今の操作 (無ければ空)
    InlineNameEditor      clipName, markerName;
    std::optional<int>    cutLineX;                // Option を押している間の、切る位置の線
    double                wheelLeft { 0.0 };       // 1 行に満たないホイールの残り
    juce::uint32          lastWheelMs { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TimelineView)
};
