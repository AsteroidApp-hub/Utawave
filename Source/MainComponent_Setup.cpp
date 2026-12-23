// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// メイン画面の組み立て: 各部品を作ってつなぎ、音の機器やタイマーを動かし始める

#include "MainComponent.h"
#include "CallLater.h"
#include "MIDI/MidiRecorder.h"
#include "Localisation.h"
#include "AppColours.h"
#include "Project/RecentProjects.h"
#include "Audio/AudioDeviceSettings.h"
#include "Audio/LufsMeter.h"
#include "Audio/PanLaw.h"
#include "Export/ExportEngine.h"
#include "Export/ExportDialog.h"
#include "VST/PluginChain.h"
#include "Audio/builtin/BuiltInFactory.h"   // 内蔵エフェクトの複製 (formatManager では作れない)
#include "UI/PluginManagerDialog.h"
#include "UI/PianoRollEditor.h"
#include "MIDI/MidiImporter.h"
#include "MIDI/MidiImportDialog.h"
#include "Edit/TrackActions.h"   // フォルダ所属変更の Undo (FolderAssignAction)
#include "Audio/SampleRateCheck.h"
#include <algorithm>

MainComponent::MainComponent()
{
    setSize(1280, 800);
    setWantsKeyboardFocus(true);
    addKeyListener(this);

    // ツールチップ表示の生成 (appPrefs.showTooltips が ON のときのみ)。
    // 描画は UtawaveLookAndFeel（角丸 + アクセント枠 + 余白）を applyTooltipVisibility で適用する。
    applyTooltipVisibility();

    prepareProjectFolders();

    addAndMakeVisible(toolbar);
    addAndMakeVisible(trackHeaderPanel);
    addAndMakeVisible(timelineView);
    addAndMakeVisible(masterPanel);
    addAndMakeVisible(statusBar);

    // 画面の各部品 → この画面の処理 (機器を開く前につなぐ)
    connectStatusBar();
    connectToolbar();
    connectTrackHeader();
    connectTimeline();
    connectMasterPanel();
    connectRuler();
    connectAra();

    startAudioAndMidi();
    startTimers();
    scheduleAraRecheck();
    installKeyHandling();
    installMenuBar();
}

// 録音・取り込みの置き場所
void MainComponent::prepareProjectFolders()
{
    // 未保存プロジェクト用の仮フォルダを作成（録音/インポートはここに溜まる）
    {
        auto root = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                        .getChildFile("Utawave");
        // 以前のバージョンが残した、録音も自動保存も無い仮フォルダを片付ける
        // (プロジェクトを開くたびに空のフォルダが 1 つずつ増えていた)
        for (const auto& old : root.findChildFiles(juce::File::findDirectories, false, "Untitled-*"))
            if (isUnusedUntitledFolder(old))
                old.deleteRecursively();
        auto ts = juce::Time::getCurrentTime().formatted("%Y%m%d_%H%M%S");
        untitledProjectDir = root.getChildFile("Untitled-" + ts);
        untitledProjectDir.getChildFile("Audio").createDirectory();
        untitledProjectDir.getChildFile("Cache").createDirectory();
    }
    // 録音・インポート系をプロジェクトフォルダに連携
    recordingMgr.getAudioFolder = [this] { return getProjectAudioFolder(); };
    fileImporter.getCacheFolderCb = [this] { return getProjectCacheFolder(); };
    recordingMgr.setBitDepth(appSettings.projectBitDepth);
}

// 下部のステータスバー
void MainComponent::connectStatusBar()
{
    // ステータスバーの CPU 表示: AudioDeviceManager の負荷を 0〜100% で返す
    statusBar.getCpuPercent = [this] {
        return audioEngine.getDeviceManager().getCpuUsage() * 100.0;
    };
    statusBar.onHelpClicked = [this] { showShortcutsDialog(); };
    statusBar.onLyricsClicked = [this] { toggleLyricsWindow(); };
    statusBar.onSampleRateClicked = [this]
    {
        srMismatchDismissedFor = 0.0;   // 「変換しない」を選んだ後でも、クリックすれば案内を出し直す
        // 機器の設定を後から直した場合はここで合わせ直す (合えば案内は出ない)。
        // 録音中は機器を再設定しない
        if (! isRecording)
            applyProjectSampleRateToDevice();
        checkAudioSampleRateMismatch();
        updateSampleRateStatus();
    };
}

// 上部のツールバー
void MainComponent::connectToolbar()
{
    // Transport
    toolbar.onPlay          = [this] { togglePlay(); };
    toolbar.onStop          = [this] { stopTransport(); };
    toolbar.onRecord        = [this] { toggleRecord(); };
    toolbar.onRewind        = [this] { stopTransport(); audioEngine.rewind();
                                       playPosition = 0.0;
                                       playStartPos = 0.0;   // RTZ 基準も先頭へ (次の停止で旧位置へ戻さない)
                                       toolbar.setTimePosition(0.0, 1, 1);
                                       timelineView.setPlayheadPosition(0.0);
                                       propagatePlayheadToPianoRolls(0.0); };
    toolbar.onAudioSettings = [this] { showAudioSettings(); };
    toolbar.onPreferences   = [this] { showPreferences(); };
    toolbar.onImport        = [this] { showImportAnyDialog(); };
    toolbar.onExport        = [this] { showExportDialog(); };

    toolbar.onClipGainChanged = [this](bool v)
    {
        if (appSettings.showClipGain != v) markProjectDirty();   // プロジェクトに保存する設定
        appSettings.showClipGain = v;
        timelineView.setAppSettings(appSettings);
        timelineView.repaint();
    };
    toolbar.onSnapModeSelected = [this](int mode)
    {
        if (appSettings.snapMode != (SnapMode) mode) markProjectDirty();   // プロジェクトに保存する設定
        appSettings.snapMode = (SnapMode)mode;
        timelineView.setAppSettings(appSettings);
        syncSnapLabelToSettings();
    };

    toolbar.onLoopToggle = [this](bool v)
    {
        // 録音中の LOOP 切替は禁止: 通常録音中に ON にするとラップで位置が巻き戻り
        // 尺計算が壊れ、ループ録音中に OFF にするとテイクスライスの前提が崩れる。
        // ボタンは setClickingTogglesState でクリック時に自前トグル済みなので表示を戻す
        if (isRecording) { toolbar.setLoopActive(loopActive); return; }
        loopActive = v && (loopEndSecs > loopStartSecs + 0.001);
        timelineView.setRulerRange(loopStartSecs, loopEndSecs, loopActive);
        applyLoopRange();
        toolbar.setLoopActive(loopActive);
    };
    toolbar.onToolModeChanged = [this](int mode)
    {
        if (appSettings.toolMode != (ToolMode) mode) markProjectDirty();   // プロジェクトに保存する設定
        appSettings.toolMode = (ToolMode)mode;
        timelineView.setAppSettings(appSettings);
        toolbar.setToolMode(mode);
    };

    toolbar.onBpmChanged = [this](double newBpm)
    {
        // 録音中はテンポを変えない (ユーザー決定 2026-12)。編集欄/タップの表示を元へ戻す
        if (isRecording) { toolbar.setBpm(bpm); showTempoLockedMessage(); return; }
        auto before = captureMusicState();
        bpm = newBpm;
        appSettings.initialBpm = newBpm;
        timelineView.setBpm(bpm);
        timelineView.setAppSettings(appSettings);
        audioEngine.setMetronomeBpm(bpm);
        audioEngine.setAppSettings(appSettings);
        markProjectDirty();
        pushMusicUndo(before);   // BPM ラベル編集 / タップテンポを Undo 対応
    };

    toolbar.onMetronomeToggle = [this](bool on)
    {
        // CLICK トラックがあればそのミュートを切り替える。エンジンだけを切り替えると、次に
        // どこかのフェーダーを触った時にトラックの状態へ戻って勝手に鳴り出し、書き出しにも残る
        if (auto* t = trackManager.getClickTrack())
        {
            applyTrackEditUndoable(t, [t, on] { t->setMuted(! on); });
            return;
        }
        audioEngine.setMetronomeEnabled(on);
    };

    toolbar.onCountInChanged = [this](int bars) {
        if (appSettings.countInBars != bars) markProjectDirty();   // プロジェクトに保存する設定
        appSettings.countInBars = bars;
        // 排他: カウントインを設定したらプリロールはオフ
        if (bars > 0)
        {
            appSettings.preRollSecs = 0.0;
            toolbar.setPreRollSecs(0.0);
        }
        toolbar.setCountInBars(bars);
    };

    toolbar.onPreRollChanged = [this](double secs) {
        if (appSettings.preRollSecs != secs) markProjectDirty();   // プロジェクトに保存する設定
        appSettings.preRollSecs = secs;
        // 排他: プリロールを設定したらカウントインはオフ
        if (secs >= 0.5)
        {
            appSettings.countInBars = 0;
            toolbar.setCountInBars(0);
        }
        toolbar.setPreRollSecs(secs);
    };

    toolbar.onMetronomeSettings = [this] { showMetronomeSettings(); };
}

// トラックの追加/削除/並べ替えの後
void MainComponent::refreshTracks()
{
    // 主選択 (インポート先・Shift+M 等のキー操作の対象) は index で持つので、トラックの
    // 途中追加や並べ替えでずれた分を同じトラックへ付け直す (消えたトラックなら -1)
    {
        const Track* sel = (selectedTrackIndex >= 0 && selectedTrackIndex < (int) lastTrackOrder.size())
                               ? lastTrackOrder[(size_t) selectedTrackIndex] : nullptr;
        lastTrackOrder.clear();
        for (int i = 0; i < trackManager.getTrackCount(); ++i)
            lastTrackOrder.push_back(trackManager.getTrack(i));
        if (sel != nullptr)
            selectedTrackIndex = trackManager.indexOf(sel);
    }
    trackHeaderPanel.refresh();
    timelineView.refresh();
    statusBar.setTrackCount(trackManager.getTrackCount());
    // トラックの追加 (途中への挿入)・並べ替えで index がずれたら再生の準備をやり直す。
    // 再生の準備はトラックを index で持つため、ずれたままだとメーターや MIDI キーボードの
    // 出力先が別トラックになる
    if (playLanesChanged())
        audioEngine.invalidatePlayback();
}

// 左のトラック欄
void MainComponent::connectTrackHeader()
{
    trackManager.onChanged = [this] { refreshTracks(); };

    trackHeaderPanel.onAddTrack            = [this] { addTrack(); markProjectDirty(); };
    trackHeaderPanel.onAddTrackWithMode    = [this](bool stereo, bool appendAtBottom) {
        const int insertAfter = appendAtBottom ? -1 : newTrackInsertAfter();
        pushTrackAddUndo(trackManager.addTrack({}, stereo, insertAfter));
        markProjectDirty();
    };
    trackHeaderPanel.onAddMidiTrack        = [this] { addMidiTrack(); };
    // フォルダトラック: 環境設定「フォルダトラックを追加できるようにする」ON の時だけメニューに出る
    trackHeaderPanel.folderTracksEnabled   = [this] { return appPrefs.enableFolderTracks; };
    trackHeaderPanel.onAddAppTrack         = [this] { addAppCaptureTrack(); };
    trackHeaderPanel.appTracksEnabled      = [this]
        { return AppAudioCapture::releaseUnlocked && AppAudioCapture::isSupported()
              && appPrefs.enableAppCaptureTracks; };
    // フォルダトラックの Pan/Rev 表示 (環境設定「Pan・Rev をフォルダトラックに表示する」)
    trackHeaderPanel.folderExtrasEnabled   = [this] { return appPrefs.showFolderPanRev; };
    trackHeaderPanel.onAddFolderTrack      = [this] { addFolderTrack(); };
    // 右クリック「フォルダへ移動 / フォルダから出す」(Undo 対応・複数選択はまとめて移動)
    trackHeaderPanel.onTracksMoveToFolder  = [this](const std::vector<int>& trackIdxs, int folderIdx)
    {
        moveTracksToFolder(trackIdxs, folderIdx);
    };
    trackHeaderPanel.onAddClickTrack       = [this] {
        if (auto* t = trackManager.addClickTrack())
        {
            // 既存のメトロノーム音色/アクセントは引き継ぎ、音量は -7 dB を既定にする
            // (生成直後から大きすぎないように。フェーダー (dB) で以後調整できる)。
            t->setClickSound(audioEngine.getMetronomeSound());
            t->setClickAccent(audioEngine.getMetronomeAccent());
            t->setVolume(-7.0f);
            t->setPan(audioEngine.getMetronomePan());
            pushTrackAddUndo(t);
            // ヘッダビューは addClickTrack の onChanged で既定値のまま作られるため、
            // 後から設定した Vol(-7)/Pan/音色を反映するには refresh が要る (MIDI トラックと
            // 同じ「追加直後だけ Vol 表示が 0 dB」不具合の予防)
            trackHeaderPanel.refresh();
        }
        // CLICK トラックを追加したら -7dB をエンジンへ反映し、追加直後から鳴る状態にする
        // (CLICK ボタンの点灯も syncClickTrackToEngine 内で同期される)。
        syncClickTrackToEngine();
        audioEngine.preparePlayback(trackManager);
        markProjectDirty();
    };
    trackHeaderPanel.onTrackSelected = [this](int idx)
    {
        // 主選択 index のみ更新する (インポート先トラック等で使う)。
        // 複数選択のハイライトは selectTrackForUI が既に更新しているので、ここで
        // setSelectedTrack() を呼ぶと Cmd/Shift で広げた選択が単一に潰れてしまう (要注意)。
        selectedTrackIndex = idx;
    };
    trackHeaderPanel.onGetNumInputChannels = [this]() -> int {
        return audioEngine.getNumInputChannels();
    };
    trackHeaderPanel.onGetTrackOutPeakL = [this](int idx) { return audioEngine.getTrackOutputPeakL(idx); };
    trackHeaderPanel.onGetTrackOutPeakR = [this](int idx) { return audioEngine.getTrackOutputPeakR(idx); };
    trackHeaderPanel.onGetTrackOutVUL   = [this](int idx) { return audioEngine.getTrackOutputVUL(idx); };
    trackHeaderPanel.onGetTrackOutVUR   = [this](int idx) { return audioEngine.getTrackOutputVUR(idx); };
    trackHeaderPanel.onPluginAddRequest    = [this](int trackIdx, int slot) { addPluginToTrack(trackIdx, slot); };
    trackHeaderPanel.onPluginEditRequest   = [this](int trackIdx, int slot) { openPluginEditor(trackIdx, slot); };
    trackHeaderPanel.onPluginRemoveRequest = [this](int trackIdx, int slot)
    {
        removePluginFromTrack(trackIdx, slot);
    };
    trackHeaderPanel.onPluginSwapRequest   = [this](int trackIdx, int a, int b)
    {
        swapTrackPluginsUndoable(trackIdx, a, b);
    };
    trackHeaderPanel.onPluginBypassRequest = [this](int trackIdx, int slot)
    {
        togglePluginBypassUndoable(trackIdx, slot);
    };
    trackHeaderPanel.onPluginDropAcrossTracks = [this](int srcTrack, int srcSlot,
                                                      int dstTrack, int dstSlot, bool copy)
    {
        handlePluginDropAcrossTracks(srcTrack, srcSlot, dstTrack, dstSlot, copy);
    };
    trackHeaderPanel.onTracksDeleteRequest = [this](const std::vector<int>& indices)
    {
        deleteTracks(indices);
    };
    trackHeaderPanel.onTrackDuplicateRequest = [this](int trackIdx, bool includeTakeLanes)
    {
        duplicateTrack(trackIdx, includeTakeLanes);
    };
    // トラック並べ替えの Undo (並べ替え自体は performReorder が実施済み)
    trackHeaderPanel.onTracksReordered = [this](std::vector<Track*> before, std::vector<Track*> after,
                                                std::vector<Track*> moved)
    {
        pushTrackReorderUndo(std::move(before), std::move(after), std::move(moved));
    };
    // D&D でフォルダ所属が変わった並べ替えの Undo (適用自体は performReorder が実施済み)
    trackHeaderPanel.onTracksReorderedToFolder =
        [this](std::vector<Track*> before, std::vector<Track*> after, std::vector<Track*> moved,
               std::vector<std::pair<Track*, Track*>> parentBefore, Track* afterParent)
    {
        pushTrackFolderDropUndo(std::move(before), std::move(after), std::move(moved),
                                std::move(parentBefore), afterParent);
    };
    // テイクレーン ↑ ボタン: 範囲選択 or クリップ選択中のテイクを Lane 0 へ採用
    trackHeaderPanel.onLanePromoteRequest = [this](int trackIdx, int laneIdx)
    {
        if (timelineView.promoteTakeLane(trackIdx, laneIdx))
        {
            trackHeaderPanel.refresh();
            audioEngine.preparePlayback(trackManager);  // Shift+↑ と同じ後処理
            markProjectDirty();
        }
    };
    trackHeaderPanel.onCanPromoteLane = [this](int trackIdx, int laneIdx)
    {
        return timelineView.canPromoteTakeLane(trackIdx, laneIdx);
    };
    // トラックのプロパティ編集 (名前/色/シンセ設定) を Undo 対応で適用
    trackHeaderPanel.onTrackEditUndoable = [this](Track* t, std::function<void()> m)
    {
        applyTrackEditUndoable(t, std::move(m));
    };

    // Shift+Option+クリックで S / M を選択中トラックへ一括適用 (1 Undo にまとめる)。
    // クリックされたトラック自身も含め、選択集合の全トラックを同じ値 (value) にそろえる。
    trackHeaderPanel.onTrackSoloBatch = [this](int clickedIdx, bool value)
    { applyToggleToSelectedTracks(clickedIdx, value, /*solo=*/true); };
    trackHeaderPanel.onTrackMuteBatch = [this](int clickedIdx, bool value)
    { applyToggleToSelectedTracks(clickedIdx, value, /*solo=*/false); };

    trackHeaderPanel.onTrackChanged = [this]
    {
        // プラグインの遅延復元中 (chainRestoreQuiet > 0) は dirty 化しない。復元の
        // insertPluginAt がチップ再構築 (callAsync) 経由でここへ届くため、素通しにすると
        // 開いた直後のプロジェクトが「未保存の変更あり」になってしまう
        if (chainRestoreQuiet == 0)
            markProjectDirty();
        // Input monitoring / Rec arm / モニターリバーブ量をエンジンへ反映
        // (Rev スライダー変更も onChanged 経由でここを通るのでモニターリバーブが即追従する)
        syncInputMonitorStateToEngine();

        // テイクレーンのソロ切替・トラックの並べ替えは再生の準備をやり直す
        // (変わった時だけ。音量ドラッグ等のたびに作り直すと毎回つなぎ処理が走る)
        if (playLanesChanged())
            audioEngine.invalidatePlayback();

        // INS スロット表示の切替に追従してレイアウトを更新
        resized();

        // Click track の Vol/Pan/Mute/Sound/Accent をメトロノームへ同期 (無ければ停止)
        syncClickTrackToEngine();

        trackHeaderPanel.resized();
        timelineView.refresh();
        timelineView.repaint();
    };
}

// 波形・MIDI を並べる欄
void MainComponent::connectTimeline()
{
    // 縦スクロール同期
    timelineView.onVerticalScroll = [this](int y)
    {
        trackHeaderPanel.setScrollY(y);
    };

    // ルーラークリック → プレイヘッドシーク (seekTo が遡及キャプチャの取り直しも行う)
    timelineView.onSeek = [this](double seconds)
    {
        seekTo(seconds);
    };

    // Undo/Redo
    // スナップショット系 Action は getSizeInUnits を override せず既定 10 を返すため、
    // 既定上限 (30000 ユニット ≒ 3000 トランザクション) では延命所有が溜まりやすい。
    // 初心者向け DAW には 200 トランザクションで十分なので明示的に上限を絞る。
    undoManager.setMaxNumberOfStoredUnits (30000, 200);
    timelineView.setUndoManager(&undoManager);
    timelineView.setEditChangeCallback([this]
    {
        markProjectDirty();
        trackHeaderPanel.refresh();
        timelineView.refresh();  // 内部で repaint() するため二重 repaint は不要
        // MIDI クリップ移動/リサイズで小節表示がずれないよう、開いている
        // ピアノロールも再描画する (小節番号は clip.getStartPosition() を毎回読む)。
        for (auto* w : pianoRollWindows)
            if (w && w->getEditor()) w->getEditor()->repaint();
        // 編集で AudioClip/Track が破棄/再生成されうるため、再生中は即 rebuild、
        // 停止中は次の play() で rebuild するよう dirty を立てる (音切れ防止)。
        audioEngine.invalidatePlayback();
    });
    // 破棄系 Undo Action が取り除いた AudioClip を遅延破棄へ渡す (UAF防止 + 再生中でも他トラックを
    // 止めない)。即破棄せず、参照中スナップショットが回収される時に解放させる。
    timelineView.setEditBeforeChangeCallback([this](std::vector<std::unique_ptr<AudioClip>>&& clips)
    {
        audioEngine.deferClipDestruction(std::move(clips));
    });

    // ドラッグ&ドロップ: 複数ファイルも 1 つの「インポート中…」ウィンドウでまとめて変換 → 配置する。
    timelineView.onImportAudioFiles = [this](const juce::Array<juce::File>& srcs,
                                             double dropTime, int targetTrackIdx) {
        importAudioFilesAtDrop(srcs, dropTime, targetTrackIdx);
    };
    timelineView.onMidiClipDoubleClicked = [this](MidiClip* mc, Track* t)
    {
        openPianoRollFor(mc, t);
    };

    // MIDI クリップ破棄前 (分割等) に、そのクリップを参照しているピアノロールを閉じる
    timelineView.onMidiClipWillBeRemoved = [this](MidiClip* mc)
    {
        for (int i = pianoRollWindows.size(); --i >= 0;)
            if (auto* w = pianoRollWindows[i]; w && w->getClip() == mc)
            {
                pianoRollWindows.remove(i);  // OwnedArray が delete → ウィンドウを閉じる
                break;
            }
    };
    // タイムライン側の編集 (クォンタイズ等) でシーケンス内容が書き換わったら、開いている
    // ピアノロールのノート配列を再構築する (undo/redo の外部 reload と同じ経路)
    timelineView.onMidiClipContentChanged = [this](MidiClip* mc)
    {
        for (auto* w : pianoRollWindows)
            if (w && w->getClip() == mc)
                if (auto* ed = w->getEditor())
                    ed->reloadNotesFromClip();
    };
    timelineView.getAudioFolder = [this] { return getProjectAudioFolder(); };
    timelineView.onWaveformRefreshNeeded = [this]
    {
        scheduleWaveformRefresh();
    };
    // クリップを全トラックより下の空き領域へドロップ → 新規トラックを作って移す
    timelineView.onMoveClipToNewTrack = [this](const EditActions::ClipParams& p, bool stereo,
                                               Lane* srcLane, AudioClip* srcClip)
    {
        moveClipToNewTrack(p, stereo, srcLane, srcClip);
    };

    timelineView.onImportMidi = [this](const juce::File& src, double dropTime)
    {
        importMidiFromFile(src, dropTime);
    };

    timelineView.onApplyDetectedBpm = [this](double newBpm)
    {
        if (isRecording) { showTempoLockedMessage(); return; }
        auto before = captureMusicState();
        bpm = newBpm;
        appSettings.initialBpm = newBpm;
        toolbar.setBpm(bpm);
        timelineView.setBpm(bpm);
        timelineView.setAppSettings(appSettings);
        audioEngine.setMetronomeBpm(bpm);
        audioEngine.setAppSettings(appSettings);
        markProjectDirty();
        pushMusicUndo(before);   // テンポ検出の適用を Undo 対応
    };

    timelineView.onSetSelectionRange = [this](double s, double e)
    {
        // クリップ上半分のドラッグで範囲選択。ルーラー範囲 / ループ再生とは独立
        // (選択範囲はループ再生やプロジェクト保存に影響しない = それぞれ別々に機能)。
        timelineView.setSelectionRange(s, e, e > s + 0.001);
    };

    // 選択 (クリップ / 範囲) が変わったらヘッダの ↑ (採用) ボタンの活性表示を更新
    timelineView.onSelectionChanged = [this]
    {
        // クリップ / 範囲を選択したら、そのトラックをヘッダ側でも選択状態にする。
        // (選択が空の時は触らない = 空きクリックで手動のトラック選択を消さない)
        auto tracks = timelineView.getInvolvedTrackIndices();
        if (!tracks.empty())
        {
            trackHeaderPanel.setSelectedTracks(tracks);
            selectedTrackIndex = tracks.front();   // 主選択 index (インポート先等)
        }
        trackHeaderPanel.repaintHeaders();
    };
}

// 右のマスター欄
void MainComponent::connectMasterPanel()
{
    // Master fader
    masterPanel.onMasterGainChanged = [this](double gain)
    {
        audioEngine.setMasterGain((float)gain);
        const float db = juce::jlimit(-60.0f, 6.0f, juce::Decibels::gainToDecibels((float) gain, -60.0f));
        if (std::abs(db - appSettings.masterGainDb) < 0.001f) return;
        appSettings.masterGainDb = db;   // プロジェクトに保存する
        markProjectDirty();
    };

    // マスターチェーンを MasterPanel に渡す
    masterPanel.onResetPeakHold = [this] { audioEngine.resetPeakHold(); };
    masterPanel.setPluginChain(&audioEngine.getMasterChain());
    masterPanel.onPluginAddRequest    = [this](int slot) { addPluginToMaster(slot); };
    masterPanel.onPluginEditRequest   = [this](int slot) { openMasterPluginEditor(slot); };
    masterPanel.onPluginRemoveRequest = [this](int slot) { removeMasterPlugin(slot); };
    masterPanel.onPluginSwapRequest   = [this](int a, int b)
    {
        swapMasterPluginsUndoable(a, b);
    };
    masterPanel.onPluginBypassRequest = [this](int slot)
    {
        togglePluginBypassUndoable(-1, slot);   // -1 = マスター
    };
    masterPanel.onPluginDropFromOtherTrack = [this](int srcTrack, int srcSlot, int dstSlot, bool copy)
    {
        handlePluginDropFromTrackToMaster(srcTrack, srcSlot, dstSlot, copy);
    };

    // マスター INS スロット表示設定の永続化
    masterPanel.setInsertSlotsVisible(appSettings.masterInsertSlotsVisible);
    masterPanel.onInsertSlotsVisibilityChanged = [this](bool v)
    {
        if (appSettings.masterInsertSlotsVisible != v) markProjectDirty();   // プロジェクトに保存する設定
        appSettings.masterInsertSlotsVisible = v;
    };

    // マスターパネルの折りたたみ
    // ※ コールバックを先に張ってから setCollapsed を呼ぶ。
    //    こうしないと、初回の false→true 遷移で MainComponent::resized() が
    //    呼ばれず、パネル幅が 155 のまま collapsed 描画になる。
    masterPanel.onCollapseToggled = [this](bool v)
    {
        if (appSettings.masterPanelCollapsed != v) markProjectDirty();   // プロジェクトに保存する設定
        appSettings.masterPanelCollapsed = v;
        resized();
    };
    masterPanel.setCollapsed(appSettings.masterPanelCollapsed);

    // VU メータ基準レベル
    masterPanel.setVuReferenceLevel(appSettings.vuReferenceLevel);
    trackHeaderPanel.setVuReferenceLevel(appSettings.vuReferenceLevel);
    // ラウドネス自動調整ターゲット
    trackHeaderPanel.setLoudnessTargetLufs(appSettings.loudnessTargetLufs);
}

// ルーラー (小節・時刻・マーカー・テンポ・拍子・ループ範囲)
void MainComponent::connectRuler()
{
    // マーカー / ループ範囲のルーラー右クリックメニュー
    auto& ruler = timelineView.getRuler();
    // 時刻行 / 小節行の表示状態を AppSettings から復元 + 変更を保存
    ruler.setTimeRowVisible(appSettings.rulerTimeRowVisible);
    ruler.setBarsRowVisible(appSettings.rulerBarsRowVisible);
    trackHeaderPanel.setRulerHeight(ruler.getDesiredHeight());
    ruler.onTimeRowVisibilityChanged = [this](bool v)
    {
        if (appSettings.rulerTimeRowVisible != v) markProjectDirty();   // プロジェクトに保存する設定
        appSettings.rulerTimeRowVisible = v;
        timelineView.resized();
        timelineView.repaint();
        trackHeaderPanel.setRulerHeight(timelineView.getRuler().getDesiredHeight());
    };
    ruler.onBarsRowVisibilityChanged = [this](bool v)
    {
        if (appSettings.rulerBarsRowVisible != v) markProjectDirty();   // プロジェクトに保存する設定
        appSettings.rulerBarsRowVisible = v;
        timelineView.resized();
        timelineView.repaint();
        trackHeaderPanel.setRulerHeight(timelineView.getRuler().getDesiredHeight());
    };
    // ルーラー内編集 (マーカー/テンポ/拍子の削除・ドラッグ・色変更・名前変更) の Undo 記録
    ruler.onMusicEditCommitted = [this](const TimelineRuler::EditLists& before,
                                        const TimelineRuler::EditLists& after)
    {
        pushMusicUndoFromLists(before, after);
    };
    ruler.onAddMarker = [this](double t)
    {
        timelineView.commitMarkerNameEdit();   // 入力中の名前を先に確定 (追加の Undo に混ぜない)
        auto before = captureMusicState();
        timelineView.addMarkerAtTime(t);   // マーカー追加 (同期) + 名前編集開始
        pushMusicUndo(before);             // 追加を Undo 登録 (名前は finishMarkerNameEdit で別途)
    };
    ruler.onEditMarkerName = [this](int idx)
    {
        timelineView.beginMarkerNameEdit(idx);
    };
    ruler.onSnapTime = [this](double t) { return timelineView.snapTimePublic(t); };
    ruler.onToggleMarkerColors = [this](bool v)
    {
        if (appSettings.useMarkerColors != v) markProjectDirty();   // プロジェクトに保存する設定
        appSettings.useMarkerColors = v;
        timelineView.setAppSettings(appSettings);
    };
    // 録音中のルーラー範囲 (ロケーター) 変更は禁止: エンジンのループラップは範囲の
    // atomic を毎ブロック見るが、ループ録音のテイクスライスは録音開始時のスナップショット
    // を使うため、途中で範囲が変わると全テイクが累積的にずれる。通常録音中にラップ範囲を
    // 作る/動かすのも尺計算 (停止位置 − 開始位置) を壊すので、停止まで一律に無視する
    ruler.onSetLoopStart = [this](double t)
    {
        if (isRecording) return;
        loopStartSecs = t;
        if (loopEndSecs <= loopStartSecs) loopEndSecs = loopStartSecs + 1.0;
        loopActive = true;
        timelineView.setRulerRange(loopStartSecs, loopEndSecs, loopActive);
        applyLoopRange();
    };
    ruler.onSetLoopEnd = [this](double t)
    {
        if (isRecording) return;
        loopEndSecs = t;
        if (loopEndSecs < loopStartSecs) std::swap(loopStartSecs, loopEndSecs);
        loopActive = true;
        timelineView.setRulerRange(loopStartSecs, loopEndSecs, loopActive);
        applyLoopRange();
    };
    ruler.onSetLoopRange = [this](double s, double e)
    {
        // ルーラー範囲のドラッグでは範囲だけを更新（ループ再生は LOOP ボタンで切替）。
        // 選択範囲とは独立 (ルーラー帯のみ更新)。
        if (isRecording) return;
        loopStartSecs = s;
        loopEndSecs   = e;
        timelineView.setRulerRange(loopStartSecs, loopEndSecs, loopActive);
        applyLoopRange();
    };

    ruler.onClearLoop = [this]
    {
        if (isRecording) return;   // 録音中のループ範囲変更は禁止 (ロケーター操作と同じ凍結ルール)
        loopActive = false;
        loopStartSecs = 0.0;
        loopEndSecs   = 0.0;
        timelineView.setRulerRange(0.0, 0.0, false);
        applyLoopRange();
        toolbar.setLoopActive(false);   // LOOP ボタンが点いたまま残らないように
    };
    ruler.onClearMarkers = [this]
    {
        auto before = captureMusicState();
        timelineView.setMarkers({});
        pushMusicUndo(before);
    };

    ruler.onSnapTimeForBpm = [this](double t, const std::vector<BpmChange>& changes)
    { return timelineView.snapTimeWithTempoMap(t, changes); };
    ruler.isTempoLocked = [this] { return isRecording; };

    ruler.onBpmChangesUpdated = [this](const std::vector<BpmChange>& list) {
        appSettings.bpmChanges = list;
        std::sort(appSettings.bpmChanges.begin(), appSettings.bpmChanges.end(),
                  [](const BpmChange& a, const BpmChange& b) { return a.timeSec < b.timeSec; });
        timelineView.setAppSettings(appSettings);
        audioEngine.setAppSettings(appSettings);
    };
    ruler.onMeterChangesUpdated = [this](const std::vector<MeterChange>& list) {
        appSettings.meterChanges = list;
        std::sort(appSettings.meterChanges.begin(), appSettings.meterChanges.end(),
                  [](const MeterChange& a, const MeterChange& b) { return a.barIndex < b.barIndex; });
        timelineView.setAppSettings(appSettings);
        audioEngine.setAppSettings(appSettings);
    };

    ruler.onEditBpm   = [this](double clickedTime) { showTempoDialog(clickedTime); };
    ruler.onEditMeter = [this](int clickedBar)     { showMeterDialog(clickedBar); };
}

// ARA (Melodyne 等)
void MainComponent::connectAra()
{
    // ── ARA ──
    timelineView.getAraPluginChoices = [this]
    {
        std::vector<std::pair<juce::String, juce::String>> out;
        for (auto& c : araHost.getAraPlugins())
            out.emplace_back(c.pluginId, c.name);
        return out;
    };
    timelineView.onOpenAraEditor = [this](Track* t, AudioClip* clip)
    {
        // 適用直後はまだ同期前のことがあるので、その場で同期してからインスタンスを取る
        if (araHost.sync(appSettings, audioEngine.getSampleRate(), audioEngine.getBufferSize()))
            onAraRenderersChanged();
        if (auto* inst = araHost.getEditorInstance(t))
        {
            closePluginEditorFor(inst);   // 二重に開かない (開いていれば前面へ出し直す)
            showPluginEditorWindow(*inst);
            // 前回の位置/大きさで開き、閉じる時に覚える (ARA の編集画面はどのトラックでも共通)
            for (auto* w : pluginEditorWindows)
            {
                if (w == nullptr || w->getPlugin() != inst) continue;
                placeWindowFromState(*w, appPrefs.araEditorWindowState);
                w->onWillDestroy = [this](PluginEditorWindow& win)
                {
                    appPrefs.araEditorWindowState = win.getWindowStateAsString();
                    appPrefs.save();
                };
            }
            araHost.selectForEditor(t, clip);   // 表示するクリップを伝える (窓を開いた後)
        }
    };
    timelineView.isTransportRunning = [this] { return isPlaying || isRecording; };
    timelineView.renderAraClip = [this](Track* t, AudioClip* clip, juce::String& err) -> juce::File
    {
        if (araHost.sync(appSettings, audioEngine.getSampleRate(), audioEngine.getBufferSize()))
            onAraRenderersChanged();
        const auto out = getProjectAudioFolder().getNonexistentChildFile(
            clip->getFile().getFileNameWithoutExtension() + "_ara", ".wav", false);
        juce::MouseCursor::showWaitCursor();
        const bool ok = araHost.renderClipToFile(t, clip, out, audioEngine.getSampleRate(),
                                                 audioEngine.getBufferSize(), err);
        juce::MouseCursor::hideWaitCursor();
        return ok ? out : juce::File();
    };
    // Melodyne 等からの再生操作の依頼 (小節バーのクリック = 位置移動 / 再生 / 停止 / ループ)。
    // 録音中は seekTo / ループ変更と同じくトランスポートを凍結する
    {
        // プラグインの画面をユーザーが操作している (編集画面が前面) ときだけ受け付ける。
        // Melodyne は読み込み時に自分の初期状態 (位置 0 / ループ無し) を送ってくるため、
        // そのまま受けると開いたプロジェクトの再生位置とループ範囲が消える
        AraHost::TransportRequests r;
        r.seek = [this](double t) { if (isPluginEditorWindowActive()) seekTo(t); };
        r.play = [this] { if (isPluginEditorWindowActive() && ! isPlaying && ! isRecording) togglePlay(); };
        r.stop = [this] { if (isPluginEditorWindowActive() && isPlaying && ! isRecording) togglePlay(); };
        r.setLoopRange = [this](double st, double en)
        {
            if (! isPluginEditorWindowActive() || isRecording || en <= st) return;
            loopStartSecs = st;
            loopEndSecs   = en;
            timelineView.setRulerRange(loopStartSecs, loopEndSecs, loopActive);
            applyLoopRange();
        };
        r.enableLoop = [this](bool on)
        {
            if (! isPluginEditorWindowActive() || isRecording) return;
            loopActive = on && (loopEndSecs > loopStartSecs + 0.001);
            timelineView.setRulerRange(loopStartSecs, loopEndSecs, loopActive);
            applyLoopRange();
            toolbar.setLoopActive(loopActive);
        };
        araHost.setTransportRequests(std::move(r));
    }
    araHost.onInstanceWillBeDestroyed = [this](juce::AudioPluginInstance* p) { closePluginEditorFor(p); };
    araHost.onEdited = [this] { markProjectDirty(); };   // 自動保存と閉じる確認の対象にする
    araHost.onError = [](const juce::String& msg)
    {
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::WarningIcon)
            .withTitle("ARA")
            .withMessage(msg)
            .withButton("OK", 0), nullptr);
    };
}

// 音の機器・配信ミラー・MIDI キーボードを開き、アプリ設定を反映する
void MainComponent::startAudioAndMidi()
{
    toolbar.setBpm(bpm);
    audioEngine.setMetronomeBpm(bpm);
    toolbar.setTimePosition(0.0, 1, 1);
    statusBar.setSampleRate((int) appSettings.projectSampleRate);
    statusBar.setBitDepth(appSettings.projectBitDepth);
    statusBar.setTrackCount(0);

    audioEngine.initialise();

    // 録音レイテンシ補正の設定 (アプリ全体設定) をエンジンへ反映
    audioEngine.setRecordingLatencyComp(appPrefs.recLatencyAutoComp,
                                        appPrefs.recLatencyManualMs);
    // ディスクストリーミング (再生の音声読み込みを先読みスレッドへ分離) の ON/OFF を反映
    audioEngine.setDiskStreamingEnabled(appPrefs.diskStreaming);
    // オーディオのマルチコア処理 (トラック描画を複数コアへ分散) の ON/OFF を反映
    audioEngine.setMulticoreAudioEnabled(appPrefs.multicoreAudio);
    timelineView.setSwipeCompEnabled(appPrefs.swipeComping);
    applyUsedTakeHighlightFromPrefs();
    timelineView.setTimeStretchEnabled(appPrefs.enableTimeStretch);
    // 配信ミラー出力 (最終ミックスを別デバイスへ複製) を設定に応じて開始。起動時の失敗
    // (デバイス取り外し等) は稀だが配信前に気付けるようダイアログで知らせる
    applyStreamMirrorFromPrefs(/*showErrors*/ true);

    // MIDI キーボード入力を設定に応じて開く。起動時はキーボードの電源が入っていないのが普通
    // なのでエラーは出さない (抜き差しリスナーが後から繋がったデバイスを自動で開き直す)
    midiKeyboardCallback.owner     = this;
    midiKeyboardCallback.ownerSafe = this;   // WeakReference の master を message thread で作る
    applyMidiInputFromPrefs(/*showErrors*/ false);
    midiDeviceListConnection = juce::MidiDeviceListConnection::make([this]
    {
        if (! appPrefs.midiInputEnabled) return;
        // 使っているキーボードがつながったままなら開き直さない (別の機器の抜き差しでも呼ばれる。
        // 開き直すと、その間に離した鍵の note-off が届かず音が鳴りっぱなしになる)
        if (midiKeyboardInput != nullptr)
            for (const auto& d : juce::MidiInput::getAvailableDevices())
                if (d.identifier == midiKeyboardInput->getIdentifier()) return;
        applyMidiInputFromPrefs(/*showErrors*/ false);
    });

    if (auto* dev = audioEngine.getDeviceManager().getCurrentAudioDevice())
    {
        int sr = (int)dev->getCurrentSampleRate();
        statusBar.setSampleRate(sr);
        timelineView.setSampleRate((double)sr);
    }
}

// 画面の更新・自動保存・プラグイン一覧
void MainComponent::startTimers()
{
    // 20Hz: メーター/数値表示/ループ検出/録音オーバーレイの更新。再生バー自体は
    // VBlankAttachment (onVBlank) 側でディスプレイのリフレッシュに同期して動かす。
    startTimerHz(20);

    // 再生バーをディスプレイの垂直同期に合わせて更新 (60/120Hz 等に自動追従)。
    // タイムスタンプ付きコールバックで「次フレームの提示時刻」を受け取り等速補間する。
    vblankAttachment = juce::VBlankAttachment(this, [this](double ts) { onVBlank(ts); });

    // 自動保存タイマー
    autoSaveTimer = std::make_unique<AutoSaveTickTimer>();
    autoSaveTimer->tick = [this] { performAutoSave(); };
    restartAutoSaveTimer();

    deviceAutoSaver = std::make_unique<AudioDeviceSettings::AutoSaver>(
        audioEngine.getDeviceManager());

    pluginManager.initialise();
}

// ARA 対応プラグインの読み直し (1 回だけ)
void MainComponent::scheduleAraRecheck()
{
    // 以前のバージョンでスキャン済みの VST3 は ARA 対応の印が付いていないので、起動して
    // 少し後に裏で 1 回だけ読み直す (「全て再スキャン」をしなくても ARA メニューに出るように)。
    // 途中で止まった (終了 / プラグインの管理でスキャン開始) 場合は次回の起動でやり直す
    if (AraHost::isCompiledIn() && ! appPrefs.araRecheckDone)
    {
        bool anyVst3 = false;
        for (const auto& d : pluginManager.getKnownPluginList().getTypes())
            if (d.pluginFormatName == "VST3") { anyVst3 = true; break; }
        if (! anyVst3)
        {
            appPrefs.araRecheckDone = true;   // 一覧が空 = これからのスキャンで正しく判定される
            appPrefs.save();
        }
        else
        {
            callLater(5000, [safe = juce::Component::SafePointer<MainComponent>(this)]
            {
                if (safe == nullptr || safe->pluginManager.isScanning()) return;
                safe->pluginManager.startAraRecheck([safe](int found, bool completed)
                {
                    if (safe == nullptr) return;
                    if (completed)
                    {
                        safe->appPrefs.araRecheckDone = true;
                        safe->appPrefs.save();
                    }
                    if (found > 0)
                        safe->statusBar.setMessage(tr(u8"ARA 対応プラグインが見つかりました: ")
                                                   + juce::String(found), 6000);
                });
            });
        }
    }
}

// キー操作とメニューの受付
void MainComponent::installKeyHandling()
{
    // ApplicationCommandManager にトランスポートコマンドを登録し、
    // MainComponent およびプラグインエディタ越しでも効くキー入力受付を仕込む
    commandManager.registerAllCommandsForTarget(this);
    addKeyListener(commandManager.getKeyMappings());

    // プラグインのネイティブ Cocoa UI 越しでも Space 等が効くよう、
    // NSEvent ローカルモニターを設置（macOS のみ実体動作）
    // キー処理は後で (非同期に) 実行するので、その時点でこの画面が残っているか確かめる
    // (プロジェクトを閉じた直後のキーが、破棄済みの画面を触らないように)。
    // 初期化キャプチャの this は MSVC が外側ラムダと解釈するため、別名で渡す
    globalKeyMonitor = std::make_unique<GlobalKeyMonitor>(
        [this, self = this](int unicode, int mods) -> bool
        {
            // 書き出し中は transport を叩かない (書き出しスレッドと同一チェーンの並行処理 =
            // 書き出し破損の防止)。イベントは消費せずモーダルの進捗ウィンドウへ流す
            if (isModalTaskBusy()) return false;
            // テキスト入力中は GlobalKeyMonitor 側で既に除外されている
            // 録音中にドラッグしながら停止すると、録音の上書き (トリム) で掴んだクリップが消えうる
            if (isRecording && juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown()
                && (unicode == ' ' || ((unicode == 's' || unicode == 'S') && mods == 0)))
                return true;
            switch (unicode)
            {
                case ' ':           // Space
                    juce::MessageManager::callAsync([sp = juce::Component::SafePointer<MainComponent>(self)] { if (sp != nullptr) sp->togglePlay(); });
                    return true;
                case 's': case 'S':
                    if (mods == 0) { juce::MessageManager::callAsync([sp = juce::Component::SafePointer<MainComponent>(self)] { if (sp != nullptr) sp->stopTransport(); }); return true; }
                    // プラグインの編集画面 (Melodyne 等) が前面のときの Cmd+S / Cmd+Shift+S は
                    // プラグインのネイティブ画面に吸われて保存されないため、ここで受け取る
                    // (メイン画面は keyPressed が処理するので触らない)
                    if ((mods == juce::ModifierKeys::commandModifier
                         || mods == (juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier))
                        && isPluginEditorWindowActive())
                    {
                        const bool saveAs = (mods & juce::ModifierKeys::shiftModifier) != 0;
                        // ラムダの初期化キャプチャ内の this は MSVC が外側ラムダを指すと解釈するため、先に作る
                        juce::Component::SafePointer<MainComponent> sp(this);
                        juce::MessageManager::callAsync([sp, saveAs]
                        {
                            if (sp == nullptr || sp->isModalTaskBusy()) return;
                            if (saveAs) sp->saveProjectAs();
                            else        sp->saveProject();
                        });
                        return true;
                    }
                    return false;
                case 'r': case 'R':
                    // プラグインの画面では効かせない (プリセット名などの文字入力欄で R を打つと録音が
                    // 始まってしまうため・ユーザー決定 2026-12)。ダイアログ表示中も録音は始めない
                    // (キーはそのまま画面側へ渡す)
                    if (isPluginEditorWindowActive()
                        || juce::Component::getNumCurrentlyModalComponents() > 0)
                        return false;
                    // ドラッグ中の録音停止はクリップの上書き (トリム) でドラッグ中のクリップを消しうる
                    if (juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown()) return mods == 0;
                    if (mods == 0) { juce::MessageManager::callAsync([sp = juce::Component::SafePointer<MainComponent>(self)] { if (sp != nullptr) sp->toggleRecord(); }); return true; }
                    return false;
                case 'q': case 'Q':
                    // リテイクは録音中のみ (録音中でなければキーを消費しない)。ダイアログ表示中は効かせない
                    if (juce::Component::getNumCurrentlyModalComponents() > 0) return false;
                    if (mods == 0 && isRecording && juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown()) return true;
                    if (mods == 0 && isRecording)
                    { juce::MessageManager::callAsync([sp = juce::Component::SafePointer<MainComponent>(self)] { if (sp != nullptr) sp->retakeRecording(); }); return true; }
                    return false;
                default:
                    return false;
            }
        });
}

// メニューバー
void MainComponent::installMenuBar()
{
   #if JUCE_MAC
    juce::MenuBarModel::setMacMainMenu(this);
   #else
    // Windows / Linux: ウィンドウ上端にメニューバーを表示
    menuBar = std::make_unique<juce::MenuBarComponent>(this);
    addAndMakeVisible(*menuBar);
   #endif
}
