// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../Localisation.h"
#include <algorithm>
#include <vector>
#include <map>
#include <limits>
#include "../Tracks/TrackManager.h"
#include "../AppSettings.h"
#include "../Edit/ClipClipboard.h"
#include "../Edit/ClipCommands.h"
#include "../Edit/FadeCommands.h"
#include "../Edit/TakeCommands.h"
#include "ClipAraTools.h"
#include "ClipStretchTools.h"
#include "TimelineRuler.h"

class TimelineView : public juce::Component,
                     public juce::ScrollBar::Listener,
                     public juce::FileDragAndDropTarget,
                     private juce::Timer
{
    TrackManager&   trackManager;
    EditSession     session { trackManager };
    ClipSelection&  selection { session.selection };
    RangeSelection& range     { session.range };
    ClipEditor&     edit      { session.edit };
    ClipClipboard   clipboard;

public:
    TimelineView(TrackManager& tm);
    ~TimelineView() override;

    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;
    void fileDragEnter(const juce::StringArray&, int, int) override;
    void fileDragExit(const juce::StringArray&) override;

    // オーディオファイル D&D 取り込み要求。複数ドロップをまとめて MainComponent 側で
    // 変換 (進捗ウィンドウ付き) → dropTime / targetTrackIdx に従い配置する。
    std::function<void(const juce::Array<juce::File>& /*sources*/,
                       double /*dropTime*/, int /*targetTrackIdx*/)> onImportAudioFiles;
    // MIDI ファイル (.mid/.midi) を指定位置に取り込むコールバック
    std::function<void(const juce::File&, double /*dropTime*/)> onImportMidi;
    // 「テンポを検出」メニューから検出された BPM をプロジェクトへ適用するコールバック
    std::function<void(double /*bpm*/)> onApplyDetectedBpm;
    // MIDI クリップをダブルクリックした時のコールバック (ピアノロール起動用)
    std::function<void(class MidiClip* /*clip*/, Track* /*track*/)> onMidiClipDoubleClicked;
    ClipAraTools ara { session };   // ARA (クリップ単位)。プラグインの一覧や編集画面は MainComponent がつなぐ
    // ARA プラグインが解析中の音声ファイル (絶対パス → 進み具合 0..1・不明は -1)。変化した時だけ再描画
    void setAraAnalysing(std::map<juce::String, float> m)
    {
        auto pct = [](const std::map<juce::String, float>& x)
        {
            std::map<juce::String, int> r;
            for (auto& [k, v] : x) r[k] = v < 0.0f ? -1 : juce::roundToInt(v * 100.0f);
            return r;
        };
        if (pct(m) == pct(araAnalysing)) return;
        araAnalysing = std::move(m);
        repaint();
    }
    // MIDI クリップを破棄する直前に通知 (開いているピアノロールを閉じる等)
    std::function<void(class MidiClip* /*clip*/)> onMidiClipWillBeRemoved;
    // MIDI クリップのシーケンス内容がタイムライン側の編集 (クォンタイズ等) で書き換わった時の
    // 通知。MainComponent が開いているピアノロールへ reloadNotesFromClip を届ける
    std::function<void(class MidiClip* /*clip*/)> onMidiClipContentChanged;
    // MIDI 録音 (キーボード) 中の表示: Rec アーム済み MIDI トラックの行に録音開始位置 →
    // 再生バーの赤い領域を描く (描画のみ・録音状態の真実源は MainComponent)
    void setMidiRecordingIndicator(bool active, double startPos)
    {
        midiRecIndicator      = active;
        midiRecIndicatorStart = startPos;
        repaint();
    }
    // MIDI 録音の確定配置: キャプチャ列 (タイムライン秒タイムスタンプ) を小節単位のクリップに
    // して track へ置く。重なった既存クリップは置換 (音声のパンチインと同じ作法・テイク無し)。
    // newTransaction = false は、直前と同じ Undo 1 回分に含める (複数トラック同時の録音)。置いたら true
    bool placeRecordedMidiClip(Track* track, const std::vector<juce::MidiMessage>& absEvents,
                               double stopPos, bool newTransaction = true);
    // クリップを全トラックより下の空き領域へドロップした時: 新規トラックを作って移す。
    // MainComponent が Undo (TrackAdd + ClipDelete + ClipAdd) を 1 トランザクションで配線する。
    std::function<void(const ClipState& /*p*/, bool /*stereo*/,
                       Lane* /*srcLane*/, AudioClip* /*srcClip*/)> onMoveClipToNewTrack;
    // 波形ファイルが差し替わった時 (キー変更等) に MainComponent 側で
    // 完了までポーリングして波形を再描画させるためのコールバック
    std::function<void()> onWaveformRefreshNeeded;

    void paint(juce::Graphics&) override;
    void resized() override;
    void scrollBarMoved(juce::ScrollBar*, double) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    void refresh();
    void setBpm(double bpm);
    void setSampleRate(double sr) { sampleRate = sr; }
    // 録音中のライブ波形が伸びる領域だけを部分 repaint する (全面 repaint のちらつき防止)
    void repaintRecordingArea();
    // 録音中、再生バー付近の「新着波形が載る先端の狭い帯」だけを vblank ごとに部分 repaint する。
    // ライブ波形レーンは 20Hz の repaintRecordingArea でしか描き直されないため、vblank で滑らかに
    // 進む再生バーに対して波形の先端が 50ms + レイテンシ分カクついて追従する (Windows の大きめ音声
    // バッファ + Direct2D で顕著)。先端の狭い帯に絞れば全波形を毎フレーム描き直さずコストを抑えつつ
    // (draw は clip 域だけパス化する)、波形の先端を再生バーに密着させられる。
    void repaintLiveLeadingEdge();
    // 指定の時間範囲 [startSec, endSec] を覆う縦帯だけを部分 repaint する。
    // サムネイル非同期ロードの進捗通知で、変わったクリップの領域だけを描き直す用途
    // (全面 repaint だと巨大クリップ全体を fillPath で描き直して数百 ms 固まるため)。
    void repaintTimeRange(double startSec, double endSec);
    void setPlayheadPosition(double seconds);
    void setScrollY(int y);
    // 指定トラックのメイン部が見えるまで縦スクロールする (テンキーの選択移動で使用)。
    // 既に見えていれば何もしない。ヘッダ側へも onVerticalScroll で同期する。
    void scrollTrackIntoView(int trackIdx);

    double getScrollX() const { return scrollX; }
    int    getScrollY() const { return scrollY; }

    // 横ズーム量 (px / beat)。プロジェクトに保存して次回ロード時に復元するため公開。
    double getHorizontalZoom() const { return pixelsPerBeat; }
    // 横ズームの上限 (px/beat)。最大でも約 4 拍がビュー幅に収まる所までに制限する
    // (極端な拡大は描画が重くなる割に用途が無いため)。未レイアウト時はハード上限を返す。
    double maxPixelsPerBeat() const;
    void   setHorizontalZoom(double ppb)
    {
        pixelsPerBeat = juce::jlimit(1.0, maxPixelsPerBeat(), ppb);
        ruler.setPixelsPerBeat(pixelsPerBeat);
        resized();
        repaint();
    }

    // 編集操作（MainComponent から呼ぶ）
    // 構造編集 (Undo/Redo 等) の後に呼ぶ。選択中の生ポインタ (clip / crossfade) が
    // 解放済みクリップを指したまま残るのを防ぎ、Delete 時の UAF を回避する。
    // 外部の編集 (Undo / 別プロジェクトの読み込み等) の後: 選択を外し、開いているクリップ名の
    // 入力欄も取り消して閉じる (対象のクリップが消えていることがある)
    void clearSelectionsAfterExternalEdit() { finishNameEditing(false); selection.clear(); repaint(); }
    // ドラッグ中にクリップを消しうる処理 (録音停止の上書き等) の直前に呼ぶ。掴んでいる
    // クリップの生ポインタとドラッグ前の状態を捨て、以後のドラッグ/離した時に触らせない
    void abortMouseDragForExternalEdit()
    {
        dragMode = DragMode::None;
        rubberBandActive = false;
        swipeActive = false;
        stretchActive = false;
        midiDrag = {};
        crossfadeNeighbor = nullptr;
        draggedGainPointIdx = -1;
        preDragStates.clear();
        preDragOrder.clear();
        clearSelectionsAfterExternalEdit();
    }
    juce::Rectangle<int> getContentAreaForTests() const { return getContentArea(); }
    // ── 編集操作 (キーとメニューから)。中身は Source/Edit の …Commands ──
    bool hasSelectedClip()      const { return selection.primary.valid(); }
    bool hasSelectedCrossfade() const { return selection.crossfade.valid(); }
    bool hasSelectedMidiClip()  const { return selection.hasMidi(); }
    // 現在の選択 (オーディオ/MIDI クリップ + 範囲選択のフォーカス) が属するトラック index 群。
    // トラックヘッダの選択ハイライトを timeline 選択に追従させるのに使う (昇順・重複なし)。
    std::vector<int> getInvolvedTrackIndices() const;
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
    void pasteAtPlayhead(Track* preferredTrack = nullptr) { clipboard.paste(session, playheadSecs, preferredTrack); }
    void clearClipboard()             { clipboard.clear(); }
    juce::Array<juce::File> getClipboardFiles() const { return clipboard.files(); }
    void consolidateSelectedClips();
    std::function<juce::File()> getAudioFolder;   // プロジェクトの Audio フォルダ (結合した音声の保存先)
    using FadeOpMode = FadeCommands::Mode;
    void applyCrossfadeToSelection(FadeOpMode mode = FadeOpMode::CrossfadeOnly) { FadeCommands::apply(session, mode, appSettings.zeroCrossingFade); }
    EditSession& getSession() { return session; }

    void setMarkers(const std::vector<Marker>& m)
    {
        ruler.setMarkers(m);
    }
    const std::vector<Marker>& getMarkers() const { return ruler.getMarkers(); }
    // ルーラー範囲（ロケーター / ループ範囲）: ルーラーの帯だけを更新する。
    // 選択範囲とは独立 (それぞれ別々に機能させる要望のため)。
    void setRulerRange(double s, double e, bool active)
    {
        ruler.setLoopRange(s, e, active);   // ruler 自身が repaint する
    }
    // 選択範囲（クリップ域のドラッグ / Shift+Enter）: 選択だけを更新する。
    // ルーラー帯は触らない。
    void setSelectionRange(double s, double e, bool active)
    {
        range.start = s; range.end = e; range.active = active;
        if (range.exists()) selection.setMidi(range.midiInside());   // 範囲を縮めれば外れる
        repaint();
        selection.notify();  // 範囲変化 → ヘッダの採用ボタン活性表示を更新
    }
    bool hasSelectionRange() const { return range.exists(); }
    double getSelectionStart() const { return range.start; }
    double getSelectionEnd()   const { return range.end; }
    // P キー用: 範囲選択があればその範囲、無ければ選択クリップ群 (primary + 追加選択) の
    // 全体 [start,end] を返す。どちらも無ければ false。
    bool getRangeForRulerFromSelection(double& start, double& end) const;

    // 範囲選択が対象にする行 (テイクの聞き比べ)。詳しくは RangeSelection
    int  getSelectionFocusTrack() const { return range.row().track; }
    int  getSelectionFocusLane()  const { return range.row().lane; }
    void setSelectionFocus(int trackIdx, int laneIdx) { range.setRow({ trackIdx, laneIdx }); repaint(); }
    bool moveSelectionFocusLane(int delta);

    // テイクの採用。範囲選択かクリップの選択から (Shift+↑) / 決まった行から (その行の ↑ ボタン)
    bool copySelectionRangeToRecLane()               { return afterTake(TakeCommands::promoteFocused(session)); }
    bool promoteTakeLane(int trackIdx, int laneIdx)  { return afterTake(TakeCommands::promoteLane(session, trackIdx, laneIdx)); }
    bool canPromoteTakeLane(int trackIdx, int laneIdx) const { return TakeCommands::canPromoteLane(session, trackIdx, laneIdx); }
    bool toggleFocusLaneSolo()                       { return TakeCommands::toggleSolo(session); }
    // スワイプ・コンピング (環境設定・既定 OFF)。ON の間はテイクレーン上の素のドラッグが
    // 「ドラッグした範囲をそのテイクから Lane 0 へ採用」になる (クリップの移動は Lane 0 で行う)
    void setSwipeCompEnabled(bool on) { swipeCompEnabled = on; }
    // テイクレーンで Lane 0 に採用中の区間を強調表示する (環境設定・既定 ON・表示のみ)
    void setHighlightUsedTakes(bool on) { highlightUsedTakes = on; repaint(); }
    // 波形の描画用画像のメモリ上限 (既定 256MB・計測ツールとテスト用に変えられる)
    void setWaveformImageBudgetBytes(size_t b) { waveformImageBudgetBytes = b; }
    // タイムストレッチ (環境設定・既定 OFF)。OFF の間は下側の角のドラッグ / ホバー表示を出さない
    void setTimeStretchEnabled(bool on) { timeStretchEnabled = on; if (! on) stretchActive = false; repaint(); }

    // クリップの伸縮 / キー変更 (ClipStretchTools)
    bool applyClipStretch(Track* track, AudioClip* clip, double ratio, bool anchorEnd, std::optional<int> newKey = {})
    { return ClipStretchTools::apply(session, track, clip, ratio, anchorEnd, newKey); }
    void changeClipKey(const ClipRef& ref, int semitones) { ClipStretchTools::changeKey(session, ref, semitones); }
    int  replaceClipFilesUndoable(const std::map<juce::String, juce::File>& fileMap, const juce::String& undoName)
    { return ClipStretchTools::replaceFiles(session, fileMap, undoName); }
    TimelineRuler& getRuler() { return ruler; }
    const TimelineRuler& getRuler() const { return ruler; }
    double snapTimePublic(double secs) const { return snapTime(secs); }
    double snapTimeWithTempoMap(double secs, const std::vector<BpmChange>& changes) const;

    // 全体表示: 末尾コンテンツ + 2 小節がビューに収まるよう pixelsPerBeat を設定
    void zoomToFitAll();

    // マーカー操作（MainComponent から呼ぶ）
    void addMarkerAtTime(double time, const juce::String& name = {});
    // 取り込み用 (MIDI ファイルのマーカー等): 位置をスナップせず、名前の入力欄も開かずにまとめて足す
    void addMarkersNoEdit(const std::vector<std::pair<double, juce::String>>& list);
    bool jumpToNextMarker(double currentTime, double& outTime);
    bool jumpToPrevMarker(double currentTime, double& outTime);
    void beginMarkerNameEdit(int markerIdx);
    // 入力中のマーカー名があれば確定する (別の操作で入力を捨てないため)
    void commitMarkerNameEdit() { finishMarkerNameEdit(true); }

    std::function<void(int)>            onVerticalScroll;
    std::function<void(double)>         onSeek;
    std::function<void(double, double)> onSetSelectionRange; // クリップ上部ドラッグで選択範囲設定
    // 選択 (クリップ / 範囲) が変化したとき通知。ヘッダのテイク採用ボタンの活性表示更新に使う。
    std::function<void()>               onSelectionChanged;

    void setAppSettings(const AppSettings& s)
    {
        appSettings = s;
        ruler.setUseMarkerColors(s.useMarkerColors);
        ruler.setMeter(s.meterNumerator, s.meterDenominator);
        ruler.setMeterChanges(s.meterChanges);
        ruler.setBpmChanges(s.bpmChanges);
        repaint();  // GRID / 拍子 / BPM 変更を背景グリッド等へ即反映
    }
    void setUndoManager(juce::UndoManager* um)           { edit.setUndoManager(um); }
    void setEditChangeCallback(std::function<void()> cb) { edit.onEdited = std::move(cb); }
    // 取り除いた AudioClip を、再生が読み終わるまで預ける先 (AudioEngine::deferClipDestruction)
    void setEditBeforeChangeCallback(EditActions::ClipSink cb) { edit.discard = std::move(cb); }

private:
    bool afterTake(bool promoted) { if (promoted) refresh(); return promoted; }

    std::map<juce::String, float> araAnalysing;   // setAraAnalysing (ARA の解析中ファイル)
    // ルーラー高さ: ruler の表示状態から動的に決まる
    int rulerHeight() const { return ruler.getDesiredHeight(); }
    static constexpr int scrollBarSize { 12 };
    // 右側 / 下側: vScrollBar 列 + 縦/横ズームボタンが入る固定幅 (resized() と一致させる)
    static constexpr int scrollLaneSize { 18 };

    // 「意図的なクロスフェード」と判定するフェード長の下限。クロスフェードのフェードは
    // 約 30ms で作られるが、overlap = end - start を大きな位置 (例: 9.3s) から引くと float の
    // 桁落ちで 0.0299999... と 30ms をわずかに下回ることがある。そこで判定はデフォルトの
    // クリック防止フェード (5〜10ms) と確実に区別できる 20ms を閾値にする (描画/カーソル共通)。
    static constexpr double kCrossfadeFadeMinSecs { 0.020 };
    // ヒット判定の許容値 (カーソル判定 mouseMove / 掴み判定 mouseDown / 描画で共通)
    static constexpr int    kXfadeHandleHitPx    { 8 };      // クロスフェード両端ハンドル半径
    static constexpr int    kDragStartPx         { 3 };      // これ未満の横の動きはクリックとみなす
    std::vector<std::pair<Lane*, std::vector<AudioClip*>>> preDragOrder;   // 掴む前の並び (動かさなければ戻す)
    double mouseDownContentX { 0.0 };                        // mouseDown の位置 (スクロール込み px)
    bool   isClickJitter(const juce::MouseEvent& e) const
    { return std::abs((e.x + scrollX) - mouseDownContentX) < (double) kDragStartPx; }
    // 波形クリップを置いて音が鳴るトラックか
    static bool canHoldAudioClips(const Track* t) { return t != nullptr && t->isAudioTrack(); }
    static constexpr int    kHandleHitPx         { 6 };      // フェードチップ / GainPoint 半径
    static constexpr int    kStretchHitPx        { 12 };     // 下側の角 (タイムストレッチ) の高さ

    // クロスフェードを「視覚化・操作対象」として扱うかの単一の真実源 (#L3)。
    // autoCrossfade ON、または ≥kCrossfadeFadeMinSecs のフェードを持つ実クロスフェードのみ。
    // カーソル判定 (mouseMove) / ヒット判定 (mouseDown) / Lane0 オーバーレイ描画で共用する。
    // 条件を変える時はここだけ直す (旧実装は 3 箇所に同じ式が複製されズレるバグの温床だった)。
    bool isCrossfadeInteractive(const AudioClip* a, const AudioClip* b) const
    {
        // 片方がもう片方の中に収まる重なりはクロスフェードの境界ではない (掴むと長いクリップの
        // 真ん中が「クロスフェードの中央」になり、両方がゆがんでいた)
        if (b->getStartPosition() <= a->getStartPosition() || b->getEndPosition() <= a->getEndPosition()) return false;
        return appSettings.autoCrossfade
            || a->getFadeOutSecs() >= kCrossfadeFadeMinSecs
            || b->getFadeInSecs()  >= kCrossfadeFadeMinSecs;
    }

    void timerCallback() override;

    // ── 描画: 行 (TimelineView_Drawing.cpp) ──
    void drawTrackRows(juce::Graphics& g, juce::Rectangle<int> area);
    void drawGrid(juce::Graphics& g, juce::Rectangle<int> area);
    void collectGridLines(juce::Rectangle<int> area, int clipL, int clipR);
    void drawFolderRow(juce::Graphics& g, Track& folder, juce::Rectangle<int> bounds);
    void drawTrackRow(juce::Graphics& g, Track& track, juce::Rectangle<int> bounds);
    void drawLaneRow(juce::Graphics& g, Track& track, int laneIdx, juce::Rectangle<int> bounds);
    void drawLaneClips(juce::Graphics& g, Track& track, int laneIdx, juce::Rectangle<int> bounds);
    void drawMidiRecording(juce::Graphics& g, const Track& track, juce::Rectangle<int> bounds);
    void drawLiveRecording(juce::Graphics& g, Track& track, juce::Rectangle<int> bounds);
    // 重なり領域に X 字のクロスフェードカーブを上書き描画
    void drawCrossfadeOverlay(juce::Graphics& g, struct Lane* lane, juce::Rectangle<int> laneBounds);
    void drawCrossfadeHandles(juce::Graphics& g, const Lane& lane, juce::Rectangle<int> bounds);
    // テイクレーンのうち Lane 0 に採用中の区間を緑で強調 (TakeUsage::usedRanges)
    void drawUsedTakeRanges(juce::Graphics& g, const Lane& takeLane, const Lane& lane0, juce::Rectangle<int> laneBounds);
    void drawMidiClip(juce::Graphics& g, class MidiClip& clip, juce::Rectangle<int> laneBounds, juce::Colour trackColour);
    void drawSelectedRange(juce::Graphics& g, juce::Rectangle<int> area);
    void drawSwipeRange(juce::Graphics& g);

    // ── 描画: 波形クリップ 1 つ (TimelineView_DrawClip.cpp)。上から順に描く ──
    struct ClipPaint { AudioClip& clip; juce::Rectangle<int> rect; juce::Colour colour; bool selected; };
    struct WaveLook  { juce::Rectangle<int> rect; juce::Colour colour; float zoom { 1.0f }; float pixelScale { 1.0f }; };
    void drawClip(juce::Graphics& g, AudioClip& clip, juce::Rectangle<int> laneBounds, juce::Colour trackColour,
                  bool isSelected = false, Lane* ownerLane = nullptr);
    void drawClipWaveImage(juce::Graphics& g, const ClipPaint& p, float alpha);
    void drawWholeWaveImage(juce::Graphics& g, AudioClip& clip, const WaveLook& look, int scaledW, int scaledH);
    void drawWaveBand(juce::Graphics& g, AudioClip& clip, const WaveLook& look);
    static void pasteWave(juce::Graphics& g, const juce::Image& image, juce::Rectangle<int> rect, double left, double width);
    // 波形の形そのものを area へ描く。サムネイルの min/max をフロート座標の Path 塗りに
    // することで、整数矩形の櫛状エッジを滑らかにする
    void drawClipWaveform(juce::Graphics& g, AudioClip& clip, juce::Rectangle<int> area,
                          double fileStart, double durationSecs, float verticalZoom, juce::Colour colour);
    void drawClipFades(juce::Graphics& g, const ClipPaint& p, const Lane* lane);
    void drawFadeHandles(juce::Graphics& g, const ClipPaint& p);
    void drawStretchCorners(juce::Graphics& g, const ClipPaint& p);
    void drawClipBadges(juce::Graphics& g, const ClipPaint& p);
    void drawClipGainLine(juce::Graphics& g, const ClipPaint& p);
    void drawClipGainValue(juce::Graphics& g, const ClipPaint& p);
    void drawClipGripsAndName(juce::Graphics& g, const ClipPaint& p);
    void drawClipFrame(juce::Graphics& g, const ClipPaint& p);

    // クリップの画面上の左端と幅 (波形 / MIDI 共通。描画と掴む判定で同じ値を使う)
    template <typename Clip> int clipLeftX(const Clip& c) const   { return (int) (c.getStartPosition() * (bpm / 60.0) * pixelsPerBeat - scrollX); }
    template <typename Clip> int clipWidthPx(const Clip& c) const { return juce::jmax(4, (int) (c.getDuration() * (bpm / 60.0) * pixelsPerBeat)); }
    // 音量の線の高さ (-1..1): 0dB = 中央、+12dB = 上端、-60dB (無音) = 下端
    static float gainLineNorm(float dB) { return dB >= 0.0f ? juce::jlimit(0.0f, 1.0f, dB / 12.0f) : juce::jlimit(-1.0f, 0.0f, dB / 60.0f); }

    // マウス操作
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;

    // ヒットテスト
    ClipRef getClipAt(int x, int y) const;
    // MIDI クリップヒット: ヘッダ領域 (isHeader) / 左右端 (leftEdge/rightEdge) を判定
    struct MidiClipHit { MidiClip* clip { nullptr }; Track* track { nullptr }; int trackIdx { -1 };
                         bool isHeader { false }; bool leftEdge { false }; bool rightEdge { false }; };
    MidiClipHit getMidiClipAt(int x, int y) const;
    // クリップの有無に関わらず、y にある MIDI トラックを返す (空エリアでのクリップ作成用)
    Track* midiTrackAtY(int y, int& outTrackIdx) const;
    // 現在の GRID 設定の 1 単位の秒数 (GRID:Off のときは 1 拍を返す = 最小サイズ用)
    double gridUnitSecs() const;
    // 右クリックメニューから。どちらもグリッドに合わせる
    void   splitMidiClip(Track* track, MidiClip* clip, double absSplitTime);
    void   quantizeMidiClip(Track* track, MidiClip* clip);
    // MIDI 録音インジケータ (setMidiRecordingIndicator)
    bool   midiRecIndicator { false };
    double midiRecIndicatorStart { 0.0 };
    enum class DragMode { None, Move, FadeIn, FadeOut, ResizeLeft, ResizeRight, CrossfadeLeft, CrossfadeRight, CrossfadeCenter, Gain, GainPoint, Selection, StretchLeft, StretchRight };
    DragMode getDragMode(const ClipRef& ref, int mouseX, int mouseY) const;
    // その中身: フェードの角 / 左右の端と伸縮の角 / 音量 / それ以外 (選んでいるツール)。該当しなければ None
    struct ClipBox { int left, width, top, bottom; };
    DragMode fadeHandleAt(const ClipRef& ref, const ClipBox& box, int x, int y) const;
    DragMode edgeAt(const ClipRef& ref, const ClipBox& box, int x, int y) const;
    DragMode gainAt(const ClipRef& ref, const ClipBox& box, int x, int y) const;
    DragMode toolAt(const ClipBox& box, int y) const;
    // 重なりの X のうち、x で掴めるもの (無ければ mode = None)
    struct CrossfadeHit { AudioClip* left { nullptr }; AudioClip* right { nullptr }; DragMode mode { DragMode::None }; };
    CrossfadeHit crossfadeAt(const ClipRef& ref, int x) const;
    juce::MouseCursor cursorAt(const juce::MouseEvent& e, const ClipRef& ref) const;
    void setCutLine(bool shown, int x);
    juce::Rectangle<int> getContentArea() const;

    double positionToX(double seconds) const;
    double xToPosition(int x) const;
    double snapTime(double secs) const;  // グリッドスナップ


    TimelineRuler ruler;
    juce::ScrollBar hScrollBar { false };
    juce::ScrollBar vScrollBar { true };
    // 横ズーム / 縦ズーム (波形振幅) のスライダ
    // 横/縦ズーム用の +/- ボタン (Cmd+スクロールと同等の挙動・再生バー起点)
    juce::TextButton hZoomOutBtn { tr(u8"−") };
    juce::TextButton hZoomInBtn  { "+" };
    juce::TextButton hZoomResetBtn { tr(u8"↺") };  // 横ズームを全体表示にリセット (Shift+F と同じ)
    juce::TextButton vZoomOutBtn { tr(u8"−") };
    juce::TextButton vZoomInBtn  { "+" };
    juce::TextButton vZoomResetBtn { tr(u8"↺") };  // 波形振幅を既定 (1.0) に戻す
    // 拡大・縮小とスクロール (TimelineView_Zoom.cpp)
    void showAt(double newPixelsPerBeat, double newScrollX);
    void zoomAround(double newPixelsPerBeat, double secs, double x);
    void deferWavesWhileZooming();
    void applyHorizontalZoomStep(double steps);   // steps > 0 で拡大
    void applyVerticalZoomStep(double steps);     // 同上 (波形の振幅)
    void resetVerticalZoom();
    void scrollByTracks(int steps);               // steps > 0 で下へ
    int  scrollableHeight() const;
    int  maxScrollY() const;
    void scrollVerticallyTo(int y);
    void wheelZoom(int mouseX, double delta);
    void wheelSideways(double delta);
    void wheelRows(double delta);

    // 画面上の行の位置 (この部品の座標)。見えない行 (閉じたフォルダの中) は高さ 0 = どの y も含まない
    struct RowSpan
    {
        int  top { 0 }, height { 0 };
        int  bottom() const        { return top + height; }
        bool contains(int y) const { return y >= top && y < bottom(); }
    };
    RowSpan trackRow(int trackIdx) const;                 // トラック全体 (テイクレーン込み)
    RowSpan laneRow(int trackIdx, int laneIdx) const;     // 1 レーン
    // 画面の y にある行。どの行の上でもなければ false (端へ寄せる laneRowAtY とは別)
    bool rowUnder(int y, int& trackIdx, int& laneIdx) const;

    // コンテンツ域相対 y (スクロール込み) から (トラック, 可視レーン) 行を推定する。
    // トラック域の外は端の行へクランプ (上 = 先頭トラック Lane 0 / 下 = 末尾トラックの
    // 最終可視レーン)。トラックが 1 本も無ければ false。範囲選択の縦ドラッグで使う。
    bool laneRowAtY(int relY, int& trackIdx, int& laneIdx) const;

    void restorePreDragOrder();

    // ── マウス操作。mouseDown / mouseDrag / mouseUp (TimelineView_Mouse.cpp) が振り分け、下の 1 つずつが受け持つ ──
    // MIDI の上 (TimelineView_MouseMidi.cpp)。受け持ったら true
    bool pressOnMidi(const juce::MouseEvent& e);
    bool dragMidi(const juce::MouseEvent& e);
    bool finishMidiDrag();
    struct MidiDrag   // 掴んでいる MIDI クリップと、掴んだ時の状態
    {
        enum class Kind { move, resizeLeft, resizeRight, create };
        Kind      kind { Kind::move };
        MidiClip* clip { nullptr };   // nullptr = 掴んでいない
        Track*    track { nullptr };
        int       startX { 0 };
        double    origStart { 0.0 }, origDuration { 0.0 };
        juce::MidiMessageSequence origNotes;
    };
    void selectOnlyMidiClip(MidiClip* clip, Track* track);
    void toggleMidiSelection(MidiClip* clip, Track* track);
    void pressMidiClip(const juce::MouseEvent& e, const MidiClipHit& hit);
    void beginMidiDrag(MidiDrag::Kind kind, MidiClip* clip, Track* track, int x);
    bool beginMidiPencil(const juce::MouseEvent& e);
    void commitMidiDrag(const MidiDrag& d);
    void finishMidiPencil(const MidiDrag& d);
    void showMidiClipContextMenu(MidiClip* clip, Track* track);
    void openMidiClipMenu(MidiClip* clip, Track* track);

    // 押した時 (TimelineView_MousePress.cpp)
    bool openAudioClipMenu(const juce::MouseEvent& e);
    void pressOnEmptyArea(const juce::MouseEvent& e);
    void toggleClipSelection(const ClipRef& ref);
    bool grabCrossfade(const juce::MouseEvent& e, const ClipRef& ref);
    void selectPressedClip(const ClipRef& ref);
    void seekOnPress(const juce::MouseEvent& e, const ClipRef& ref);
    void raisePressedClips(const ClipRef& ref);
    bool pressOnGainLine(const juce::MouseEvent& e, const ClipRef& ref);
    void rememberBeforeDrag(const ClipRef& ref);
    void splitPressedClip(const ClipRef& ref);
    static void bringToFront(Lane* lane, AudioClip* clip);

    // 動かしている間 (TimelineView_MouseDrag.cpp)
    struct DragStep
    {
        double curSec { 0.0 };     // 今のマウス位置 (秒)
        double delta  { 0.0 };     // 押した所からの差 (秒)
        bool   jitter { false };   // クリックの手ぶれ程度しか動いていない
        bool   noSnap { false };   // Cmd / Ctrl = グリッドへの吸着を一時解除
    };
    double snapEdge(const DragStep& step, double t) const;
    void keepEnvelopeInPlace(AudioClip* c, double shift);
    void dragRubberBand(const juce::MouseEvent& e);
    void dragMove(const juce::MouseEvent& e, const DragStep& step);
    void dragResizeLeft(const DragStep& step);
    void dragResizeRight(const DragStep& step);
    void dragCrossfadeLeft(const DragStep& step);
    void dragCrossfadeRight(const DragStep& step);
    void dragCrossfadeCentre(const DragStep& step);
    void dragGain(const juce::MouseEvent& e);
    void dragGainPoint(const juce::MouseEvent& e, const DragStep& step);
    void dragSelection(const juce::MouseEvent& e, const DragStep& step);

    // 離した時 (TimelineView_MouseRelease.cpp)
    struct GroupMove;
    struct BeforeDrag
    {
        std::vector<AudioClip*>         dragged;   // 掴んだクリップ
        std::map<AudioClip*, ClipState> clips;     // 影響するレーンの全クリップの、動かす前の状態
        bool isDragged(const AudioClip* c) const { return std::find(dragged.begin(), dragged.end(), c) != dragged.end(); }
    };
    bool dropOnOtherRow(int mouseY);
    bool dropBelowAllTracks(int mouseY);
    std::vector<GroupMove> planMoveToRow(int destTrackIdx, int destLaneIdx);
    void moveClipsToRows(std::vector<GroupMove>& moves);
    void finishClipDrag();
    void syncMovedCrossfades(Lane& lane, const BeforeDrag& before);
    void releaseResizedCrossfade(const ClipRef& ref);
    void cutClipsUnder(const ClipRef& ref, const BeforeDrag& before);

    double pixelsPerBeat  { 80.0 };
    double scrollX        { 0.0 };
    int    scrollY        { 0 };
    // 縦スクロールのトラックスナップ用: ホイール delta を累積し、しきい値ごとに 1 トラック送る。
    // ゆっくり=1 トラックずつ (スナップ維持)、速いフリック=スクロール量に比例して複数トラック。
    // アイドル (前回ホイールから一定時間経過) で端数をリセットし、ゆっくり時は厳密に 1:1 にする。
    double       wheelAccumY  { 0.0 };
    juce::uint32 lastWheelMs  { 0 };
    // 横ズーム中フラグ: 連続ズーム中は波形キャッシュを再生成せず既存を拡縮 blit するだけにし、
    // ズームが止まって (アイドルタイマー) から 1 度だけ綺麗に再描画する (もたつき防止)。
    bool         zoomActive   { false };
    // 横スクロール中フラグ: 巨大クリップ (Path-2) の帯再生成は重い fillPath なので、スクロール中に
    // 走ると一瞬カクつく。スクロール中は速度に依らず再生成を遅延し (既存帯を blit して滑らかに流す)、
    // 止まってからタイマーで 1 度だけ綺麗に再描画する (詳細は noteHorizontalScroll)。
    bool         deferBigClipRegen { false };
    void noteHorizontalScroll();  // スクロール中の Path-2 帯再生成を遅延 (TimelineView.cpp)
    double playheadSecs   { 0.0 };
    double bpm            { 120.0 };
    double sampleRate     { 44100.0 };
    double waveformZoom   { 1.0 };

    // 描画用の使い回しスクラッチ (毎描画のヒープ確保を回避)
    std::vector<juce::Point<float>> samplePtsScratch;  // サンプル単位描画の点列 (スプライン用)
    std::vector<float>              waveTopScratch;     // 波形シルエットの上辺 (max)
    std::vector<float>              waveBotScratch;     // 波形シルエットの下辺 (min)
    std::vector<float>              gridBarXScratch;    // 背景グリッドの小節線 X (毎 paint 確保を避け再利用)
    std::vector<float>              gridLineXScratch;   // 背景グリッドの GRID 単位線 X

    // 編集状態
    // マウスが乗っているクリップ（フェードハンドルをホバー時のみ強調表示するため）
    AudioClip* hoveredClip { nullptr };
    // カーソルが当たっているフェードハンドル (FadeIn / FadeOut / None)。
    // その三角だけを強くハイライトして「掴める」ことを示す。
    DragMode   hoveredHandle { DragMode::None };
    void mergeSelectedMidiClips(Track* track);
    DragMode   dragMode        { DragMode::None };
    double     dragStartSecs   { 0.0 };
    double     clipOrigStart   { 0.0 };
    double     clipOrigEnd     { 0.0 };
    double     clipBOrigEnd    { 0.0 };
    double     origFadeIn      { 0.0 };
    double     origFadeOut     { 0.0 };
    double     origFileOffset  { 0.0 };
    float      origClipGain    { 1.0f };
    // 複数選択ドラッグ用
    std::vector<double> extraOrigStarts;
    // Move ドラッグ中のホバー先トラック/レーン（ゴースト表示用）
    int dragHoverTrackIdx { -1 };
    int dragHoverLaneIdx  { -1 };
    // ラバーバンド範囲選択
    bool       rubberBandActive { false };

    // スワイプ・コンピング: mouseDown でテイクレーンを掴んだ時だけ swipeActive。
    // track は mouseUp 時に indexOf で生存確認してから使う (ドラッグ中の削除に備える)
    bool    swipeCompEnabled { false };
    bool    highlightUsedTakes { true };
    // 波形画像のメモリ上限 (WaveformImageBudget)。新しく画像を作った描画のあとだけ確かめる
    size_t  waveformImageBudgetBytes { (size_t) 256 * 1024 * 1024 };
    bool    waveImagesGrew { false };
    void    trimWaveformImages();
    bool    swipeActive { false };
    Track*  swipeTrack { nullptr };
    int     swipeLaneIdx { -1 };
    double  swipeAnchorSecs { 0.0 };
    double  swipeCurSecs { 0.0 };
    int     swipeStartX { 0 };
    int     swipeCurX { 0 };
    bool    swipeNoSnap { false };
    ClipRef swipeClickRef;   // ドラッグせず離した時は従来どおりこのクリップを選択する
    bool beginSwipeComp(const juce::MouseEvent& e, const ClipRef& ref);

    // タイムストレッチ: クリップ下側の角 (左下 / 右下) のドラッグ。ドラッグ中はクリップを
    // 変えずプレビューだけ描き、離した時に元ファイルから 1 回レンダーして差し替える
    bool    timeStretchEnabled { false };
    bool    stretchActive { false };
    ClipRef stretchRef;
    bool    stretchAnchorEnd { false };   // true = 右端固定 (左下角)
    double  stretchOrigStart { 0.0 }, stretchOrigEnd { 0.0 };
    double  stretchSpanDur { 0.0 };       // source 上の尺 (倍率の基準)
    double  stretchPreviewRatio { 1.0 };
    void beginClipStretch(const ClipRef& ref, bool anchorEnd);
    void updateClipStretch(const juce::MouseEvent& e);
    void finishClipStretch();
    void drawStretchPreview(juce::Graphics& g);
    void finishSwipeComp();
    void swipeRange(double& t1, double& t2) const;
    juce::Point<int> rubberBandStart;
    juce::Point<int> rubberBandEnd;
    bool clipStillExists(const AudioClip* clip) const { return ClipLookup::locate(trackManager, clip).valid(); }
    // 波形クリップの右クリックメニュー
    void showAudioClipContextMenu(const ClipRef& ref);
    void addKeyItems(class ActionMenu& menu, const AudioClip& clip);
    bool midiClipStillExists(const MidiClip* clip, const Track* owner) const { return owner != nullptr && ClipLookup::ownerOf(trackManager, clip) == owner; }
    AudioClip*   crossfadeNeighbor { nullptr };
    int          draggedGainPointIdx { -1 };  // GainPoint ドラッグ中のインデックス

    // クリップ名編集
    std::unique_ptr<juce::TextEditor> nameEditor;
    AudioClip*                        editingNameClip { nullptr };
    void beginNameEditing(const ClipRef& ref);
    void finishNameEditing(bool commit);

    // マーカー名編集（インライン TextEditor）
    std::unique_ptr<juce::TextEditor> markerNameEditor;
    int                               editingMarkerIdx { -1 };
    // 編集開始時のマーカー (時刻 + 名前)。編集中にマーカーが追加/移動されて並びが変わっても、
    // 確定時に index でなくこれで探し直して別のマーカーの名前を書き換えないようにする
    Marker                            editingMarkerOrig;
    void finishMarkerNameEdit(bool commit);

    std::vector<ClipState> preDragStates;

    // カット操作プレビュー
    bool showCutLine { false };
    int  cutLineX    { 0 };

    // D&D ハイライト
    bool fileDragActive { false };
    int  fileDragHoverTrack { -1 };

    AppSettings appSettings;

    MidiDrag midiDrag;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TimelineView)
};
