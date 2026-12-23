// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <optional>
#include <JuceHeader.h>
#include "../Localisation.h"
#include <algorithm>
#include <vector>
#include <map>
#include <limits>
#include "../Tracks/TrackManager.h"
#include "../AppSettings.h"
#include "../Edit/EditActions.h"
#include "../Tracks/CrossfadeKeeper.h"

struct Marker
{
    double       time   { 0.0 };
    juce::String name;
    juce::Colour colour { juce::Colour(0xffffaa44) };  // デフォルト橙
};

// クロスフェードへの参照（選択・削除で使用）
struct CrossfadeRef
{
    AudioClip* clipA { nullptr };  // 左クリップ（終端が右クリップ内に入る）
    AudioClip* clipB { nullptr };  // 右クリップ（開始が左クリップ内に入る）
    bool valid() const { return clipA != nullptr && clipB != nullptr; }
    void clear()       { clipA = nullptr; clipB = nullptr; }
    bool operator==(const CrossfadeRef& o) const { return clipA == o.clipA && clipB == o.clipB; }
};

// クリップへの参照（選択・編集操作で使用）
struct ClipRef
{
    Track*     track   { nullptr };
    Lane*      lane    { nullptr };
    AudioClip* clip    { nullptr };
    int        trackIdx { -1 };
    int        laneIdx  { -1 };

    bool valid() const { return clip != nullptr; }
    void clear() { track = nullptr; lane = nullptr; clip = nullptr; trackIdx = -1; laneIdx = -1; }
    bool operator==(const ClipRef& o) const { return clip == o.clip; }
};

class TimelineRuler : public juce::Component
{
public:
    TimelineRuler();
    void paint(juce::Graphics&) override;

    void setBpm(double bpm)           { currentBpm = bpm;    repaint(); }
    void setPixelsPerBeat(double ppb) { pixelsPerBeat = ppb; repaint(); }
    void setScrollX(double x)         { scrollX = x;         repaint(); }
    double getPlayheadX() const { return playheadX; }
    void setPlayheadX(double newX)
    {
        if (std::abs(newX - playheadX) < 0.5) return;
        const int oldXi = (int)(playheadX - scrollX);
        const int newXi = (int)(newX      - scrollX);
        playheadX = newX;
        // プレイヘッド線が走る帯だけを repaint（全面 repaint を回避）
        const int x1 = juce::jmin(oldXi, newXi) - 2;
        const int x2 = juce::jmax(oldXi, newXi) + 3;
        repaint(juce::Rectangle<int>(x1, 0, x2 - x1, getHeight()));
    }
    // 次/前のマーカーへのジャンプやドラッグは時刻順が前提。MIDI 取り込み・読み込みの一覧も並べ直す
    void setMarkers(const std::vector<Marker>& m)
    {
        markers = m;
        std::stable_sort(markers.begin(), markers.end(),
                         [](const Marker& a, const Marker& b) { return a.time < b.time; });
        repaint();
    }
    const std::vector<Marker>& getMarkers() const { return markers; }
    void setLoopRange(double startSecs, double endSecs, bool active)
    {
        loopStart = startSecs; loopEnd = endSecs; loopActive = active; repaint();
    }
    void setUseMarkerColors(bool v) { useMarkerColors = v; repaint(); }
    bool getUseMarkerColors() const { return useMarkerColors; }
    void setMeter(int num, int den) { meterNum = num; meterDen = den; repaint(); }
    // 時刻行の表示切替
    void setTimeRowVisible(bool v)  { timeRowVisible = v; repaint(); }
    bool isTimeRowVisible() const   { return timeRowVisible; }
    std::function<void(bool)> onTimeRowVisibilityChanged;
    // 小節（バー番号）行の表示切替
    void setBarsRowVisible(bool v)  { barsRowVisible = v; repaint(); }
    bool isBarsRowVisible() const   { return barsRowVisible; }
    std::function<void(bool)> onBarsRowVisibilityChanged;
    // 現在の必要な高さ（行表示状態から算出）
    // ── 行の高さ (paint / getDesiredHeight / hitTestLoopHandle で共有・drift 防止) ──
    // Marker / Tempo / Meter は常時表示 (固定)。Bars / Time のみ表示切替可。
    static constexpr int hMarkerRow = 16;
    static constexpr int hTempoRow  = 14;
    static constexpr int hMeterRow  = 14;
    static constexpr int hBarsRow   = 20;
    static constexpr int hTimeRow   = 16;
    int  getDesiredHeight() const
    {
        const int hBars = barsRowVisible ? hBarsRow : 0;
        const int hTime = timeRowVisible ? hTimeRow : 0;
        return hMarkerRow + hTempoRow + hMeterRow + hBars + hTime;
    }
    void setMeterChanges(const std::vector<MeterChange>& mc) { meterChanges = mc; repaint(); }
    void setBpmChanges(const std::vector<BpmChange>& bc)     { bpmChanges = bc;   repaint(); }
    const std::vector<BpmChange>&   getBpmChanges()   const { return bpmChanges; }
    const std::vector<MeterChange>& getMeterChanges() const { return meterChanges; }

    // ── マーカー / テンポ変更 / 拍子変更の Undo 記録 ──
    // ルーラー内部で直接編集される 3 つのリスト (markers / bpmChanges / meterChanges) を
    // before/after でまとめて捕捉し、ホスト (MainComponent) へ通知する。ドラッグは mouseDown で
    // beginMusicEdit() し mouseUp で commitMusicEdit() することで 1 アクションに集約する。
    struct EditLists
    {
        std::vector<Marker>      markers;
        std::vector<BpmChange>   bpmChanges;
        std::vector<MeterChange> meterChanges;
    };
    EditLists snapshotEditLists() const { return { markers, bpmChanges, meterChanges }; }
    void beginMusicEdit() { pendingBefore = snapshotEditLists(); hasPendingMusicEdit = true; }
    void commitMusicEdit()
    {
        if (! hasPendingMusicEdit) return;
        hasPendingMusicEdit = false;
        if (onMusicEditCommitted) onMusicEditCommitted(pendingBefore, snapshotEditLists());
    }
    // before/after の 3 リストを受け取り、ホストが Undo を記録する
    std::function<void(const EditLists&, const EditLists&)> onMusicEditCommitted;
    // 指定 1-based 小節番号 (1=曲頭) の拍子を返す
    void getMeterAtBar1(int bar1, int& outNum, int& outDen) const;
    // 1-based 小節番号 → 開始時刻（秒）
    double barStartSecs(int bar1) const;
    // 時刻（秒）→ その時刻を含む 1-based 小節番号
    int barAtTime(double secs) const;
    // ピクセル x → 1-based 小節番号（クリック判定用）
    int xToBar1(int x) const;
    // 指定時刻のBPM
    double bpmAt(double t) const;
    std::function<void(int)>    onEditMeter;  // Meter 行 Cmd+クリックで発火（クリックした小節番号を渡す）
    std::function<void(double)> onEditBpm;    // Tempo 行 Cmd+クリックで発火（スナップ後の時刻を渡す）
    // Tempo 行の Cmd+クリック / 旗のドラッグのスナップ。拍の位置は渡したテンポ変更の一覧で決める
    // (旗のドラッグでは、動かしている旗自身を除いて渡す)
    std::function<double(double, const std::vector<BpmChange>&)> onSnapTimeForBpm;
    // ドラッグでマーカー位置を更新（リストを更新して通知）
    std::function<void(const std::vector<BpmChange>&)>   onBpmChangesUpdated;
    std::function<void(const std::vector<MeterChange>&)> onMeterChangesUpdated;
    // true を返す間 (録音中) はテンポ/拍子の追加・編集・ドラッグ・削除を受け付けない
    std::function<bool()> isTempoLocked;
    bool tempoLocked() const { return isTempoLocked && isTempoLocked(); }

    double getPixelsPerBeat() const   { return pixelsPerBeat; }

    // クリック/ドラッグで時間位置をシーク
    std::function<void(double)> onSeek;
    // タイムラインルーラーを上下ドラッグして横方向にズーム
    // 引数: 新しい pixelsPerBeat, クリック時刻 (秒), ルーラー上のクリック x 座標
    std::function<void(double /*newPpb*/, double /*centerTime*/, int /*centerXLocal*/)> onZoomDragged;
    std::function<void(double)>          onAddMarker;
    std::function<void(int)>             onEditMarkerName;
    std::function<double(double)>        onSnapTime;       // マーカードラッグ時のスナップ
    std::function<void(bool)>            onToggleMarkerColors;
    std::function<void(double)>          onSetLoopStart;
    std::function<void(double)>          onSetLoopEnd;
    std::function<void(double, double)>  onSetLoopRange;  // ドラッグで両端
    std::function<void()>                onClearLoop;
    std::function<void()>                onClearMarkers;

    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseEnter(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void modifierKeysChanged(const juce::ModifierKeys&) override;

private:
    double xToSeconds(int x) const;

    double currentBpm   { 120.0 };
    double pixelsPerBeat { 80.0 };
    double scrollX       { 0.0 };
    double playheadX     { 0.0 };
    std::vector<Marker> markers;
    double loopStart    { 0.0 };
    double loopEnd      { 0.0 };
    bool   loopActive   { false };
    bool   timeRowVisible { true };
    bool   barsRowVisible { true };

    // ループ範囲ドラッグ用
    double dragStartTime  { 0.0 };
    int    dragStartX     { 0 };
    int    dragStartY     { 0 };
    bool   isDraggingLoop { false };
    // ルーラー範囲（ループ範囲を兼用）の端ハンドル
    // (Studio One / Cubase のロケーターのように左右端を掴んでリサイズ。全体移動は廃止 =
    //  範囲内の通常クリックは上下ドラッグのズーム/シークに使うため)
    int    draggingLoopHandle { 0 };   // 0=なし 1=左端 2=右端
    // ルーラー範囲の端ヒットテスト (1=左端 2=右端 0=外)
    int    hitTestLoopHandle(int x, int y) const;
    // 上下ドラッグでズーム
    bool   isDraggingZoom { false };
    double zoomStartPpb   { 80.0 };
    double zoomCenterTime { 0.0 };
    int    zoomCenterXLocal { 0 };
    // クリックでのシークは mouseUp で確定する。マウスダウン即シークだと、上下ドラッグでの
    // ズーム (や横ドラッグでのループ範囲指定) の最中に再生バーがクリック位置へ飛んでしまい、
    // 再生中の操作で再生位置が乱れるため。ドラッグがズーム/ループに化けたら予約を取り消す。
    bool   seekArmed { false };
    // マーカードラッグ用
    int    draggingMarkerIdx { -1 };
    int    markerDragStartX  { 0 };
    bool   markerDragMoved   { false };
    bool   useMarkerColors   { true };
    int    meterNum { 4 };
    int    meterDen { 4 };
    std::vector<MeterChange> meterChanges;
    std::vector<BpmChange>   bpmChanges;

    // Undo 用: 編集開始時点の 3 リストのスナップショット
    EditLists pendingBefore;
    bool      hasPendingMusicEdit { false };

    // テンポ/拍子マーカーのドラッグ
    int  draggingBpmIdx   { -1 };
    int  draggingMeterIdx { -1 };
    int  hitTestBpmMarker(int x, int y) const;     // bpmChanges のインデックス、外れたら -1
    int  hitTestMeterMarker(int x, int y) const;   // meterChanges のインデックス、外れたら -1

    int  hitTestMarker(int x, int y) const;
    void showMarkerContextMenu(int idx);
    // 右クリック位置に応じた各種メニュー (マーカー/テンポ/拍子/共通)。macOS で mouseDown 内の
    // 同期表示が即閉じされるのを避けるため、mouseDown から callAsync で遅延呼び出しする
    void showRulerContextMenuAt(int x, int y);

    // 左クリックでのシーク + ドラッグ初期化 (Bars/Time 行・Tempo 行・Meter 行で共用)
    void beginSeekDrag(const juce::MouseEvent& e);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TimelineRuler)
};

class TimelineView : public juce::Component,
                     public juce::ScrollBar::Listener,
                     public juce::FileDragAndDropTarget,
                     private juce::Timer
{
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
    // ── ARA (クリップ単位) ──
    // 右クリック「ARA」サブメニューに出すプラグイン (pluginId, 表示名)。空なら再スキャンを案内
    std::function<std::vector<std::pair<juce::String, juce::String>>()> getAraPluginChoices;
    // ARA 適用済みクリップの波形部分をダブルクリック / メニュー「ARA エディタを開く」
    std::function<void(Track* /*track*/, AudioClip* /*clip*/)> onOpenAraEditor;
    // 再生中/録音中か。ARA の適用・バイパス・解除はプラグインを一時停止して音が途切れるため
    // その間はメニューで押せないようにする
    std::function<bool()> isTransportRunning;
    // ARA レンダー: クリップの修正済みの音を書き出したファイルを返す (失敗は空 File + err)
    std::function<juce::File(Track*, AudioClip*, juce::String& err)> renderAraClip;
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
    void clearSelectionsAfterExternalEdit() { finishNameEditing(false); clearAllSelections(); repaint(); }
    // ドラッグ中にクリップを消しうる処理 (録音停止の上書き等) の直前に呼ぶ。掴んでいる
    // クリップの生ポインタとドラッグ前の状態を捨て、以後のドラッグ/離した時に触らせない
    void abortMouseDragForExternalEdit()
    {
        dragMode = DragMode::None;
        rubberBandActive = false;
        swipeActive = false;
        stretchActive = false;
        draggingMidiClip = nullptr;
        resizingMidiClip = nullptr;
        creatingMidiClip = nullptr;
        crossfadeNeighbor = nullptr;
        draggedGainPointIdx = -1;
        preDragStates.clear();
        preDragOrder.clear();
        clearSelectionsAfterExternalEdit();
    }
    juce::Rectangle<int> getContentAreaForTests() const { return getContentArea(); }
    bool hasSelectedClip()       const { return selectedClip.valid(); }
    bool hasSelectedCrossfade()  const { return selectedCrossfade.valid(); }
    // 現在の選択 (オーディオ/MIDI クリップ + 範囲選択のフォーカス) が属するトラック index 群。
    // トラックヘッダの選択ハイライトを timeline 選択に追従させるのに使う (昇順・重複なし)。
    std::vector<int> getInvolvedTrackIndices() const;
    bool hasSelectedMidiClip()   const { return selectedMidiClip != nullptr; }
    bool hasClipboardClip()      const { return !clipboard.empty() || !midiClipboard.empty(); }
    // 別プロジェクトへ切り替える時に呼ぶ (旧プロジェクトのトラック/音声/ARA 状態を指すため)
    void clearClipboard() { clipboard.clear(); midiClipboard.clear(); clipboardRangeStart = -1.0; }
    void deleteSelectedClips();
    void deleteSelectedMidiClip();   // 選択中の MIDI クリップを削除
    void deleteSelectedAudioAndMidi();   // 音声と MIDI の選択をまとめて削除 (1 Undo)
    void deleteSelectedCrossfade();
    // 範囲選択内の波形を削除 (Delete/Backspace)。対象はハイライト表示と一致:
    // 単一トラック選択はフォーカスレーンのみ、複数トラックまたぎはスパン内の全トラック・
    // 全レーン、フォーカス無効なら全トラック・全レーン。範囲を跨ぐクリップは
    // トリム / 分割し、切り口には小さな既定フェードを置く。範囲選択自体は残す
    // (↑↓ でフォーカスレーンを移して別テイクも続けて削除できる)。
    void deleteSelectionRange();
    void nudgeSelectedClips(double seconds);
    void copySelectedClips();
    void cutSelectedClips();
    void pasteAtPlayhead(Track* preferredTrack = nullptr);
    void duplicateSelectedClips();
    void selectAllClips();
    // コピー中のクリップが使う音声ファイル (タイムストレッチの元ファイルを含む)
    juce::Array<juce::File> getClipboardFiles() const
    {
        juce::Array<juce::File> out;
        for (const auto& e : clipboard)
        {
            out.add(e.clip.file);
            if (e.clip.stretch.source != juce::File()) out.add(e.clip.stretch.source);
        }
        return out;
    }
    void consolidateSelectedClips();
    std::function<juce::File()> getAudioFolder;   // プロジェクトの Audio フォルダ (結合した音声の保存先)
    void showStripSilenceDialog(const ClipRef& ref);
    void stripSilence(const ClipRef& ref, double thresholdDb, double minSilence, double padBefore, double padAfter, double fade);
    // F = fade-in / fade-out のみ、X = crossfade のみ
    enum class FadeOpMode { FadesOnly, CrossfadeOnly };
    void applyCrossfadeToSelection(FadeOpMode mode = FadeOpMode::CrossfadeOnly);

    double getPlayheadSecs() const { return playheadSecs; }

    void setMarkers(const std::vector<Marker>& m)
    {
        ruler.setMarkers(m);
    }
    const std::vector<Marker>& getMarkers() const { return ruler.getMarkers(); }
    // ルーラー範囲（ロケーター / ループ範囲）: ルーラーの帯だけを更新する。
    // 選択範囲 (loopStartTV/...) とは独立 (それぞれ別々に機能させる要望のため)。
    void setRulerRange(double s, double e, bool active)
    {
        ruler.setLoopRange(s, e, active);   // ruler 自身が repaint する
    }
    // 選択範囲（クリップ域のドラッグ / Shift+Enter）: 選択だけを更新する。
    // ルーラー帯は触らない。
    void setSelectionRange(double s, double e, bool active)
    {
        loopStartTV = s; loopEndTV = e; loopActiveTV = active;
        syncMidiSelectionToRange();  // 範囲内の MIDI クリップも選択される (2026-07 要望)
        repaint();
        notifySelectionChanged();  // 範囲変化 → ヘッダの採用ボタン活性表示を更新
    }
    bool hasSelectionRange() const { return loopEndTV > loopStartTV + 0.001; }
    double getSelectionStart() const { return loopStartTV; }
    double getSelectionEnd()   const { return loopEndTV; }
    // P キー用: 範囲選択があればその範囲、無ければ選択クリップ群 (primary + 追加選択) の
    // 全体 [start,end] を返す。どちらも無ければ false。
    bool getRangeForRulerFromSelection(double& start, double& end) const;

    // 選択範囲のフォーカスレーン（テイク比較用）
    int  getSelectionFocusTrack() const { return selectionFocusTrackIdx; }
    int  getSelectionFocusLane()  const { return selectionFocusLaneIdx;  }
    void setSelectionFocus(int trackIdx, int laneIdx);
    // 範囲選択のトラックスパン [lo, hi] (複数トラックまたぎドラッグ対応)。
    // 単一トラックなら lo == hi == フォーカストラック。フォーカス無効
    // (どのトラック上でもない場所からの選択) なら false。
    bool getSelectionTrackSpan(int& lo, int& hi) const;
    // 範囲選択が対象にしている行 (trackIdx, laneIdx) の一覧 (視覚順)。
    // アンカー行〜もう一端の行の間の全「可視」行 (途中トラックが折りたたみ中なら
    // Lane 0 のみ・展開中ならテイクレーンも視覚どおり含む)。単一行選択なら
    // フォーカス行 1 件。フォーカス無効なら空 (呼び出し側で全トラック扱い)。
    std::vector<std::pair<int, int>> getSelectionLaneRows() const;
    // 範囲選択の対象レーン (ハイライトと一致。フォーカス無効なら全トラック・全レーン)。
    // 範囲削除 / X / F / 右クリックのクロスフェード判定が共有する
    std::vector<std::pair<Track*, Lane*>> getSelectionTargetLanes() const;
    // 範囲選択が複数行 (トラック/テイクレーンまたぎ) か (true ならフォーカス
    // レーン単体の強調ではなく行スパンでハイライト/編集する)
    bool isSelectionMultiRow() const;
    // 範囲選択がこのトラックを対象にしているか (ハイライト表示と一致)。
    // 範囲なし = false / スパン内 = true / フォーカス無効 (どのトラック上でもない選択
    // = 全トラックが全高でハイライト) = true。テイク採用ボタンの活性などで
    // 「別トラックの範囲選択に反応しない」ために使う。
    bool selectionRangeCoversTrack(int trackIdx) const;
    // ±delta だけフォーカスレーンを上下に移動。範囲が合えば true
    bool moveSelectionFocusLane(int delta);
    // フォーカスレーンの選択範囲を Lane 0（録音レーン）にコピー
    bool copySelectionRangeToRecLane();
    // テイクレーン (laneIdx>0) の ↑ ボタン用: 指定レーンから Lane 0 へ採用する。
    // 範囲選択中はその範囲を、無ければ選択中クリップ全体を当てこむ。フォーカス状態に依存しない。
    bool promoteTakeLane(int trackIdx, int laneIdx);
    // ↑ ボタンの活性条件: 範囲選択がそのレーンのクリップと重なる、または
    // 選択中クリップがそのトラック・レーン上にある時 true。
    bool canPromoteTakeLane(int trackIdx, int laneIdx) const;
    // スワイプ・コンピング (環境設定・既定 OFF)。ON の間はテイクレーン上の素のドラッグが
    // 「ドラッグした範囲をそのテイクから Lane 0 へ採用」になる (クリップの移動は Lane 0 で行う)
    void setSwipeCompEnabled(bool on) { swipeCompEnabled = on; }
    // テイクレーンで Lane 0 に採用中の区間を強調表示する (環境設定・既定 ON・表示のみ)
    void setHighlightUsedTakes(bool on) { highlightUsedTakes = on; repaint(); }
    // 波形の描画用画像のメモリ上限 (既定 256MB・計測ツールとテスト用に変えられる)
    void setWaveformImageBudgetBytes(size_t b) { waveformImageBudgetBytes = b; }
    // タイムストレッチ (環境設定・既定 OFF)。OFF の間は下側の角のドラッグ / ホバー表示を出さない
    void setTimeStretchEnabled(bool on) { timeStretchEnabled = on; if (! on) stretchActive = false; repaint(); }

    // クリップを伸縮する / キーを変える (元の音から 1 回で作り直す・Undo 対応)。ratio は元の長さに対する
    // 倍率 (0.5〜2.0)、anchorEnd = true で右端を固定。newKey を省くと今のキーを保つ。失敗 / キャンセルで false
    bool applyClipStretch(Track* track, AudioClip* clip, double ratio, bool anchorEnd,
                          std::optional<int> newKey = {});
    void changeClipKey(const ClipRef& ref, int semitones);
    // 参照ファイル (再生ファイル / 伸縮の元ファイル) を対応表どおりに一括で差し替え、1 つの
    // Undo にまとめる (サンプリングレート変換用)。キーは getFullPathName()。差し替えた数を返す
    int replaceClipFilesUndoable(const std::map<juce::String, juce::File>& fileMap,
                                 const juce::String& transactionName);
    // フォーカスレーンの Solo をトグル（lane 1 以降のみ有効）
    bool toggleFocusLaneSolo();
    TimelineRuler& getRuler() { return ruler; }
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
    void setUndoManager(juce::UndoManager* um)        { undoManager = um != nullptr ? um : &ownUndo; }
    void setEditChangeCallback(std::function<void()> cb) { editChangeCb = std::move(cb); }
    // 破棄系の Undo Action (Snapshot/Split/StripSilence) が取り除いた AudioClip の所有権を受け取る
    // 遅延破棄シンク。MainComponent 側で audioEngine.deferClipDestruction() を割り当てる。即破棄せず
    // 参照中スナップショットの寿命に合わせて回収させることで、再生中編集でも他トラックを止めない。
    void setEditBeforeChangeCallback(std::function<void(std::vector<std::unique_ptr<AudioClip>>&&)> cb)
    { editBeforeChangeCb = std::move(cb); }

private:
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
    // 差し込み (ドラッグ別トラック / ペースト) で接合部に作る最小クロスフェード長。
    // 幾何計算は ClipInsertGeometry::planInsertOverlap、末尾分割は makeSplitTail に一本化。
    static constexpr double kMinCrossfadeSecs    { 0.030 };

    // ヒット判定の許容値 (カーソル判定 mouseMove / 掴み判定 mouseDown / 描画で共通)
    static constexpr int    kXfadeHandleHitPx    { 8 };      // クロスフェード両端ハンドル半径
    static constexpr int    kDragStartPx         { 3 };      // これ未満の横の動きはクリックとみなす
    std::vector<std::pair<Lane*, std::vector<AudioClip*>>> preDragOrder;   // 掴む前の並び (動かさなければ戻す)
    double mouseDownContentX { 0.0 };                        // mouseDown の位置 (スクロール込み px)
    bool   isClickJitter(const juce::MouseEvent& e) const
    { return std::abs((e.x + scrollX) - mouseDownContentX) < (double) kDragStartPx; }
    // 波形クリップを置いて音が鳴るトラックか
    static bool canHoldAudioClips(const Track* t)
    { return t != nullptr && ! t->isFolderTrack() && ! t->isAppCaptureTrack() && ! t->isMidiTrack() && ! t->isClickTrack(); }
    static constexpr int    kHandleHitPx         { 6 };      // フェードチップ / GainPoint 半径
    static constexpr int    kStretchHitPx        { 12 };     // 下側の角 (タイムストレッチ) の高さ
    static constexpr double kOverlapEpsilonSecs  { 0.001 };  // 「重なりあり」とみなす下限 (1ms)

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
    // MIDI クリップを absSplitTime (小節頭にスナップ) で 2 つに分割する
    void   splitMidiClip(Track* track, MidiClip* clip, double absSplitTime);
    // MIDI クリップの全ノートを GRID にクォンタイズする (開始位置のみ・長さ維持。
    // クリップのインスタンスは保つ = 開いているピアノロールは reload で追従)
    void   quantizeMidiClip(Track* track, MidiClip* clip);
    // MIDI 録音インジケータ (setMidiRecordingIndicator)
    bool   midiRecIndicator { false };
    double midiRecIndicatorStart { 0.0 };
    // 構造編集 (分割/削除/Undo) 後、selectedMidiClip が実在しなくなっていたら選択を解除する
    // (作り直しや破棄で生ポインタがダングリングするのを防ぐ)
    void   clearMidiSelectionIfStale();
    // 波形クリップの選択 (selectedClip / extraSelections) を実在するクリップだけに絞り、
    // track/lane/index を現在の位置で引き直す。Undo/Redo 等でクリップが作り直された後の
    // ダングリング参照でコピー/カット/削除が落ちるのを防ぐ (クラッシュ id174)
    void   pruneStaleClipSelections();
    // 範囲選択の対象行にある MIDI クリップを選択へ同期する (範囲ドラッグで MIDI も選ばれる)
    void   syncMidiSelectionToRange();
    // c と重なる同じトラックの他の MIDI クリップの重なった部分を取り除く (今の Undo のまとまりに足す)
    void   replaceMidiUnderClip(MidiClip* c);
    // MIDI クリップを取り除いて置き換える (分割 / 削除 / 作成)。元に戻すと同じクリップそのものが戻る
    void   pushMidiReplaceAction(Track* track,
                                 std::vector<MidiClip*> toRemove,
                                 std::vector<EditActions::MidiClipReplaceAction::NewMidiClip> toAdd,
                                 bool newTransaction = true);
    enum class DragMode { None, Move, FadeIn, FadeOut, ResizeLeft, ResizeRight, CrossfadeLeft, CrossfadeRight, CrossfadeCenter, Gain, GainPoint, Selection, StretchLeft, StretchRight };
    DragMode getDragMode(const ClipRef& ref, int mouseX, int mouseY) const;
    juce::Rectangle<int> getContentArea() const;

    double positionToX(double seconds) const;
    double xToPosition(int x) const;
    double snapTime(double secs) const;  // グリッドスナップ

    TrackManager& trackManager;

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

    // ── クリップを変える操作の共通部品 (TimelineView_ClipEdits.cpp) ──
    enum class UndoStep { New, Same };             // 新しい 1 回にする / 今のまとまりに足す
    enum class CutEdge  { KeepFade, ShortFade };   // 切り口のフェード: 元のまま / 短いフェード
    struct JoinFades { double left { 0.0 }, right { 0.0 }; };
    struct Placement { Track* track; Lane* lane; ClipState clip; };
    ClipRef locate(const AudioClip* clip) const;   // 今の場所。もう無ければ valid() が false
    // clips を change で変え、変わった分を Undo に積む。返り値は変わった数
    int  editClips(const std::vector<AudioClip*>& clips, const std::function<void(AudioClip&)>& change,
                   const juce::String& name = {}, UndoStep step = UndoStep::New);
    // もう変えてある時に使う。touched = 変える前に控えたもの
    int  recordClipEdits(const std::vector<ClipState>& touched, const juce::String& name = {}, UndoStep step = UndoStep::New);
    void deleteClip(Lane& lane, AudioClip* clip);
    JoinFades clearSpace(Track& track, Lane& lane, double from, double to, double crossfade,
                         const std::vector<AudioClip*>& keep, CutEdge edge = CutEdge::KeepFade);
    std::vector<AudioClip*> placeClips(const std::vector<Placement>& list);
    void keepCrossfades(Lane& lane, const CrossfadeKeeper::Snapshot& beforeCut, const std::vector<AudioClip*>& added = {});
    static ClipState withoutCrossfades(AudioClip& clip, const Lane& lane);
    void restorePreDragOrder();

    // ── マウス操作。mouseDown / mouseDrag / mouseUp (TimelineView_Mouse.cpp) が振り分け、下の 1 つずつが受け持つ ──
    // MIDI の上 (TimelineView_MouseMidi.cpp)。受け持ったら true
    bool pressOnMidi(const juce::MouseEvent& e);
    bool dragMidi(const juce::MouseEvent& e);
    bool finishMidiDrag();
    void showMidiClipContextMenu(MidiClip* clip, Track* track);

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
    double loopStartTV    { 0.0 };
    double loopEndTV      { 0.0 };
    bool   loopActiveTV   { false };

    // 描画用の使い回しスクラッチ (毎描画のヒープ確保を回避)
    std::vector<juce::Point<float>> samplePtsScratch;  // サンプル単位描画の点列 (スプライン用)
    std::vector<float>              waveTopScratch;     // 波形シルエットの上辺 (max)
    std::vector<float>              waveBotScratch;     // 波形シルエットの下辺 (min)
    std::vector<float>              gridBarXScratch;    // 背景グリッドの小節線 X (毎 paint 確保を避け再利用)
    std::vector<float>              gridLineXScratch;   // 背景グリッドの GRID 単位線 X

    // 編集状態
    ClipRef    selectedClip;
    std::vector<ClipRef> extraSelections;  // 追加選択（プライマリ以外）
    // マウスが乗っているクリップ（フェードハンドルをホバー時のみ強調表示するため）
    AudioClip* hoveredClip { nullptr };
    // カーソルが当たっているフェードハンドル (FadeIn / FadeOut / None)。
    // その三角だけを強くハイライトして「掴める」ことを示す。
    DragMode   hoveredHandle { DragMode::None };
    // MIDI クリップ選択 (AudioClip とは別系統)。Shift/Cmd+クリックで複数選択できる
    // (extraMidiSelections = プライマリ以外。トラックをまたいでもよい)
    MidiClip*  selectedMidiClip  { nullptr };
    Track*     selectedMidiTrack { nullptr };
    std::vector<std::pair<MidiClip*, Track*>> extraMidiSelections;
    bool isMidiClipSelected(const MidiClip* c) const
    {
        return c != nullptr && (c == selectedMidiClip
            || std::any_of(extraMidiSelections.begin(), extraMidiSelections.end(), [c](auto& p) { return p.first == c; }));
    }
    int selectedMidiClipCount() const { return (selectedMidiClip != nullptr ? 1 : 0) + (int) extraMidiSelections.size(); }
    void setMidiSelection(std::vector<std::pair<MidiClip*, Track*>> clips);   // 先頭が主の選択
    std::vector<std::pair<MidiClip*, Track*>> liveMidiSelection() const;
    std::vector<std::pair<Track*, std::vector<MidiClip*>>> selectedMidiByTrack() const;
    Track* ownerOfMidiClip(const MidiClip* clip) const;
    std::vector<ClipRef> selectedClips() const;             // 主の選択 + 追加の選択
    std::vector<Track*>  selectionTargetTracks() const;     // 範囲選択の対象のトラック
    // 選択中の MIDI クリップのうち track 上のものを結合して 1 クリップにする (右クリックメニュー)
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
    std::vector<ClipRef> araTargets(const ClipRef& clicked) const;
    std::vector<ClipRef> changeAra(const ClipRef& clicked, const std::function<void(const ClipRef&, ClipAra&)>& change);
    void applyAra(const ClipRef& clicked, const juce::String& pluginId);
    void toggleAraBypass(const ClipRef& clicked);
    void renderAraClips(const ClipRef& clicked);
    void drawStretchPreview(juce::Graphics& g);
    void finishSwipeComp();
    void swipeRange(double& t1, double& t2) const;
    juce::Point<int> rubberBandStart;
    juce::Point<int> rubberBandEnd;
    bool isClipInSelection(const AudioClip* clip) const;
    bool clipStillExists(const AudioClip* clip) const { return locate(clip).valid(); }
    // ClipsPropertyAction 用: 通し番号から今レーンにあるクリップを探す (無ければ nullptr)。
    // ClipsPropertyAction を生成する全経路で必ず渡すこと (v0.5.6 redo UAF クラッシュの再発防止)
    EditActions::ClipResolver clipResolver()
    {
        return [this](juce::int64 uid) { return findClipByUid(uid); };
    }
    AudioClip* findClipByUid(juce::int64 uid) const;
    // 波形クリップの右クリックメニュー
    void showAudioClipContextMenu(const ClipRef& ref);
    void addKeyItems(class ActionMenu& menu, const AudioClip& clip);
    void addAraItems(class ActionMenu& menu, const ClipRef& ref);
    std::function<void()> forClip(const AudioClip& clip, std::function<void(const ClipRef&)> action);
    void detectClipTempo(const ClipRef& ref);
    void matchClipLoudness(const ClipRef& ref);
    bool hasJointInSelectionRange() const;
    bool midiClipStillExists(const MidiClip* clip, const Track* owner) const { return owner != nullptr && ownerOfMidiClip(clip) == owner; }
    void clearAllSelections();
    // 選択変化を owner へ通知 (callback only。各サイトの repaint() は据え置き)
    void notifySelectionChanged() { if (onSelectionChanged) onSelectionChanged(); }
    // copySelectionRangeToRecLane / promoteTakeLane の共通実体。
    // track / srcLane と挿入範囲 [t1, t2] を受け取り Lane 0 へ採用する。
    bool promoteRangeToLane0(Track* track, Lane* srcLane, double t1, double t2);
    void addToSelection(const ClipRef& ref);
    AudioClip*   crossfadeNeighbor { nullptr };
    CrossfadeRef selectedCrossfade;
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

    // Undo/Redo
    juce::UndoManager                   ownUndo;                       // 渡されていない時に使う (undoManager は常に有効)
    juce::UndoManager*                  undoManager { &ownUndo };
    std::function<void()>               editChangeCb;
    std::function<void(std::vector<std::unique_ptr<AudioClip>>&&)> editBeforeChangeCb;  // 破棄系: 取り除いたクリップの遅延破棄
    std::vector<ClipState> preDragStates;

    // クリップボード（コピー＆ペースト用）
    struct ClipboardEntry
    {
        ClipState clip;
        Track* sourceTrack { nullptr };   // 比較にだけ使う (参照外ししない)
        int    sourceLaneIdx { 0 };       // レーンは index で持つ (貼り付け時に今のトラックから引き直す)
    };
    std::vector<ClipboardEntry> clipboard;
    // MIDI クリップのクリップボード (startPos はコピー元のタイムライン絶対位置)
    struct MidiClipboardEntry
    {
        EditActions::MidiClipReplaceAction::NewMidiClip clip;
        Track* sourceTrack { nullptr };   // 比較にだけ使う (参照外ししない)
    };
    std::vector<MidiClipboardEntry> midiClipboard;
    double clipboardRangeStart { -1.0 };   // 範囲をコピーした時の、範囲の始まり (負 = クリップを丸ごとコピー)
    void copyWholeClips();
    void copyRange();
    void copyRangeOfLane(Track& track, int laneIdx);
    void copyRangeOfMidi(Track& track);
    std::pair<Track*, Lane*> pasteTarget(const ClipboardEntry& e, Track* preferred) const;
    void pasteMidiClipboard(Track* preferred, double shift);
    void placeMidiClips(Track& track, std::vector<EditActions::MidiClipReplaceAction::NewMidiClip> clips);

    // カット操作プレビュー
    bool showCutLine { false };
    int  cutLineX    { 0 };

    // D&D ハイライト
    bool fileDragActive { false };
    int  fileDragHoverTrack { -1 };

    // 選択範囲のフォーカスレーン（テイク比較）
    int selectionFocusTrackIdx { -1 };
    int selectionFocusLaneIdx  { -1 };
    // 範囲選択の縦スパンの「もう一端」の行 (トラック, 可視レーン)。複数トラック /
    // 複数テイクレーンまたぎドラッグ用。EndIdx が -1 なら単一行選択 (従来動作・
    // フォーカスレーンのみ)。選択される行は視覚順でアンカー行〜この行の全可視行
    // (Lane 0 で止めればテイクレーンは含まれない = WYSIWYG)。実際の行集合は
    // getSelectionLaneRows() が解決し、ハイライト/削除/ヘッダ連動が追従する
    int selectionFocusTrackEndIdx { -1 };
    int selectionFocusLaneEndIdx  { -1 };

    AppSettings appSettings;

    // MIDI クリップ移動ドラッグ
    MidiClip* draggingMidiClip { nullptr };
    double    midiDragOrigStart { 0.0 };
    int       midiDragStartX    { 0 };

    // MIDI クリップ 左右リサイズ
    MidiClip* resizingMidiClip   { nullptr };
    bool      midiResizeLeft     { false };
    double    midiResizeOrigStart{ 0.0 };
    double    midiResizeOrigEnd  { 0.0 };
    double    midiResizeOrigDur { 0.0 };
    juce::MidiMessageSequence midiResizeOrigSeq;   // 左端リサイズ中もノートをタイムライン上で動かさないための元の並び

    // MIDI クリップ 新規作成 (Option+ドラッグ)。anchor は小節スナップ済みの開始位置。
    MidiClip* creatingMidiClip   { nullptr };
    double    midiCreateAnchor   { 0.0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TimelineView)
};
