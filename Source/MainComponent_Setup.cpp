// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// メイン画面の組み立て: 各部品を作ってつなぎ、音の機器やタイマーを動かし始める

#include "MainComponent.h"
#include "UI/Notice.h"
#include "CallLater.h"
#include "VST/PluginChain.h"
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

// 片付ける順番に意味がある: 知らせを受け取るのを止める → 窓を閉じる → 録音と音の機器を止める
MainComponent::~MainComponent()
{
    // 設定画面を開いたまま終了すると、画面側が破棄済みの audioEngine に触れて落ちる。
    // shuttingDown は画面を閉じた時のサンプリングレート再適用 (警告表示) を止めるため
    shuttingDown = true;
    audioSettingsWindow.deleteAndZero();
    pluginManagerWindow.deleteAndZero();   // スキャン中なら止めてから閉じる
    // VBlank コールバックは message thread で来る。破棄前にここで確実に外し、
    // onVBlank が参照する各メンバ (timelineView / audioEngine 等) より先に切り離す。
    vblankAttachment = {};
    // MIDI 入力コールバックは専用スレッドで来る。audioEngine 等のメンバ破棄より先に閉じる
    midiDeviceListConnection = juce::MidiDeviceListConnection();
    midiKeyboardInput.reset();
   #if JUCE_MAC
    juce::MenuBarModel::setMacMainMenu(nullptr);
   #endif
    // プラグインエディタは trackManager より先に閉じる必要がある（editor がプラグインを参照しているため）
    pluginEditorWindows.clear();
    // ピアノロールも先に閉じる (閉じる時に試聴中の音を止めるため、トラックとエンジンを触る)
    pianoRollWindows.clear();
    araHost.clear();       // ARA インスタンスを trackManager / pluginManager より先に破棄
    closeLyricsWindow();   // 開いたまま終了しても位置/大きさを次回へ引き継ぐ
    stopTimer();
    if (autoSaveTimer) autoSaveTimer->stopTimer();
    removeKeyListener(this);
    if (isRecording) stopRecording();
    // アプリケーショントラックのキャプチャを先に止める (voice 解除 → キャプチャスレッド join)
    appTrackCaptures.stop(audioEngine);
    // 配信ミラーを先に止める (ミラーデバイス停止 + エンジンからリング登録解除の drain)
    streamMirror.stop(audioEngine);
    audioEngine.shutdown();

    // 未保存プロジェクト用の仮フォルダは毎回作るので、録音も自動保存も無ければ片付ける
    // (残すと開くたびに空の Untitled-日時 フォルダが増える)
    if (untitledProjectDir.isDirectory() && isUnusedUntitledFolder(untitledProjectDir))
        untitledProjectDir.deleteRecursively();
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
    toolbar.onPlay              = [this] { togglePlay(); };
    toolbar.onStop              = [this] { stopTransport(); };
    toolbar.onRecord            = [this] { toggleRecord(); };
    toolbar.onRewind            = [this] { rewindToStart(); };
    toolbar.onAudioSettings     = [this] { showAudioSettings(); };
    toolbar.onPreferences       = [this] { showPreferences(); };
    toolbar.onImport            = [this] { showImportAnyDialog(); };
    toolbar.onExport            = [this] { showExportDialog(); };
    toolbar.onMetronomeSettings = [this] { showMetronomeSettings(); };
    toolbar.onBpmChanged        = [this](double newBpm) { setSongBpm(newBpm); };
    toolbar.onLoopToggle        = [this](bool on)       { setLooping(on); };

    toolbar.onSnapModeSelected = [this](int mode)
    {
        changeSetting(&AppSettings::snapMode, (SnapMode) mode);
        timelineView.setAppSettings(appSettings);
        syncSnapLabelToSettings();
    };
    toolbar.onToolModeChanged = [this](int mode)
    {
        changeSetting(&AppSettings::toolMode, (ToolMode) mode);
        timelineView.setAppSettings(appSettings);
        toolbar.setToolMode(mode);
    };
    // カウントインとプリロールは、どちらか片方だけ
    toolbar.onCountInChanged = [this](int bars)
    {
        changeSetting(&AppSettings::countInBars, bars);
        if (bars > 0) changeSetting(&AppSettings::preRollSecs, 0.0);
        toolbar.setCountInBars(appSettings.countInBars);
        toolbar.setPreRollSecs(appSettings.preRollSecs);
    };
    toolbar.onPreRollChanged = [this](double secs)
    {
        changeSetting(&AppSettings::preRollSecs, secs);
        if (secs >= 0.5) changeSetting(&AppSettings::countInBars, 0);
        toolbar.setCountInBars(appSettings.countInBars);
        toolbar.setPreRollSecs(appSettings.preRollSecs);
    };
    // CLICK トラックがあれば、そのミュートを切り替える。エンジンだけを切り替えると、次に
    // どこかのフェーダーを触った時にトラックの状態へ戻って勝手に鳴り出し、書き出しにも残る
    toolbar.onMetronomeToggle = [this](bool on)
    {
        if (auto* t = trackManager.getClickTrack()) applyTrackEditUndoable(t, [t, on] { t->setMuted(! on); });
        else                                        audioEngine.setMetronomeEnabled(on);
    };
}

// 左のトラック欄
void MainComponent::connectTrackHeader()
{
    auto& panel = trackHeaderPanel;
    trackManager.onChanged = [this] { refreshTracks(); };

    // 追加・削除・並べ替え。並べ替えはトラック欄が済ませているので、Undo に積むだけ
    panel.onAddTrackWithMode        = [this](bool stereo, bool atBottom) { addAudioTrack(stereo, atBottom); };
    panel.onAddMidiTrack            = [this] { addMidiTrack(); };
    panel.onAddClickTrack           = [this] { addClickTrack(); };
    panel.onAddFolderTrack          = [this] { addFolderTrack(); };
    panel.onAddAppTrack             = [this] { addAppCaptureTrack(); };
    panel.onTracksDeleteRequest     = [this](const std::vector<int>& tracks) { deleteTracks(tracks); };
    panel.onTrackDuplicateRequest   = [this](int track, bool withTakes)      { duplicateTrack(track, withTakes); };
    panel.onTracksMoveToFolder      = [this](const std::vector<int>& tracks, int folder) { moveTracksToFolder(tracks, folder); };
    panel.onTracksReordered         = [this](auto before, auto after, auto moved)
        { pushTrackReorderUndo(std::move(before), std::move(after), std::move(moved)); };
    panel.onTracksReorderedToFolder = [this](auto before, auto after, auto moved, auto parentsBefore, Track* newParent)
        { pushTrackFolderDropUndo(std::move(before), std::move(after), std::move(moved), parentsBefore, newParent); };

    // メニューや表示の出し分け (環境設定)
    panel.folderTracksEnabled = [this] { return appPrefs.enableFolderTracks; };
    panel.folderExtrasEnabled = [this] { return appPrefs.showFolderPanRev; };
    panel.appTracksEnabled    = [this]
        { return AppAudioCapture::releaseUnlocked && AppAudioCapture::isSupported() && appPrefs.enableAppCaptureTracks; };

    // 選択と編集。主選択の番号だけを控える (ここで setSelectedTrack() を呼ぶと、Cmd / Shift で広げた選択が 1 本に戻る)
    panel.onTrackSelected     = [this](int track) { selectedTrackIndex = track; };
    panel.onTrackEditUndoable = [this](Track* t, std::function<void()> change) { applyTrackEditUndoable(t, std::move(change)); };
    panel.onTrackSoloBatch    = [this](int clicked, bool on) { applyToggleToSelectedTracks(clicked, on, /*solo=*/true); };
    panel.onTrackMuteBatch    = [this](int clicked, bool on) { applyToggleToSelectedTracks(clicked, on, /*solo=*/false); };
    panel.onTrackChanged      = [this] { trackSettingsChanged(); };

    // テイクの ↑ ボタン
    panel.onCanPromoteLane     = [this](int track, int lane) { return timelineView.canPromoteTakeLane(track, lane); };
    panel.onLanePromoteRequest = [this](int track, int lane)
    {
        if (! timelineView.promoteTakeLane(track, lane)) return;
        trackHeaderPanel.refresh();
        audioEngine.preparePlayback(trackManager);
        markProjectDirty();
    };

    // 音の機器とメーター
    panel.onGetNumInputChannels = [this] { return audioEngine.getNumInputChannels(); };
    panel.onGetTrackOutPeakL    = [this](int track) { return audioEngine.getTrackOutputPeakL(track); };
    panel.onGetTrackOutPeakR    = [this](int track) { return audioEngine.getTrackOutputPeakR(track); };
    panel.onGetTrackOutVUL      = [this](int track) { return audioEngine.getTrackOutputVUL(track); };
    panel.onGetTrackOutVUR      = [this](int track) { return audioEngine.getTrackOutputVUR(track); };

    // INS のプラグイン
    panel.onPluginAddRequest       = [this](int track, int slot)     { choosePluginFor(track, slot); };
    panel.onPluginEditRequest      = [this](int track, int slot)     { openPluginEditor(track, slot); };
    panel.onPluginRemoveRequest    = [this](int track, int slot)     { removePlugin(track, slot); };
    panel.onPluginSwapRequest      = [this](int track, int a, int b) { swapPlugins(track, a, b); };
    panel.onPluginBypassRequest    = [this](int track, int slot)     { togglePluginBypassUndoable(track, slot); };
    panel.onPluginDropAcrossTracks = [this](int fromTrack, int fromSlot, int toTrack, int toSlot, bool copy)
        { handlePluginDropAcrossTracks(fromTrack, fromSlot, toTrack, toSlot, copy); };
}

// トラックの音量・パン・ミュート・I / R・INS などが変わった後
void MainComponent::trackSettingsChanged()
{
    // 曲を開いた後のプラグインの読み込みも、枠の作り直しを通ってここへ届く。未保存の変更には数えない
    if (chainRestoreQuiet == 0) markProjectDirty();
    syncInputMonitorStateToEngine();
    if (playLanesChanged()) audioEngine.invalidatePlayback();   // 変わった時だけ (音量のドラッグのたびに作り直さない)
    syncClickTrackToEngine();
    resized();                      // INS を出すとトラック欄の幅が変わる
    trackHeaderPanel.resized();
    timelineView.refresh();
}

// 波形・MIDI を並べる欄
void MainComponent::connectTimeline()
{
    auto& view = timelineView;
    view.onVerticalScroll = [this](int y)      { trackHeaderPanel.setScrollY(y); };
    view.onSeek           = [this](double sec) { seekTo(sec); };

    // 編集と Undo。Undo は 200 回まで (多くすると、消したトラックや波形をその分だけ持ち続ける)
    undoManager.setMaxNumberOfStoredUnits(30000, 200);
    view.setUndoManager(&undoManager);
    view.setEditChangeCallback([this]
    {
        markProjectDirty();
        refreshViews();
        forEachPianoRoll([](PianoRollEditor& editor, MidiClip&) { editor.repaint(); });   // クリップが動くと小節番号が変わる
        audioEngine.invalidatePlayback();
    });
    // 編集で外した波形クリップは、再生が使い終わってから消す
    view.setEditBeforeChangeCallback([this](std::vector<std::unique_ptr<AudioClip>>&& clips)
        { audioEngine.deferClipDestruction(std::move(clips)); });
    view.onMoveClipToNewTrack    = [this](const ClipState& clip, bool stereo, Lane* from, AudioClip* moved)
        { moveClipToNewTrack(clip, stereo, from, moved); };
    view.onApplyDetectedBpm      = [this](double newBpm) { setSongBpm(newBpm); };
    view.onWaveformRefreshNeeded = [this] { scheduleWaveformRefresh(); };
    view.getAudioFolder          = [this] { return getProjectAudioFolder(); };

    // ファイルを落とした時
    view.onImportAudioFiles = [this](const juce::Array<juce::File>& files, double sec, int track) { importAudioFilesAtDrop(files, sec, track); };
    view.onImportMidi       = [this](const juce::File& file, double sec) { importMidiFromFile(file, sec); };

    // MIDI クリップとピアノロール
    view.onMidiClipDoubleClicked  = [this](MidiClip* clip, Track* t) { openPianoRollFor(clip, t); };
    view.onMidiClipWillBeRemoved  = [this](MidiClip* clip) { closePianoRollFor(clip); };
    view.onMidiClipContentChanged = [this](MidiClip* clip) { reloadPianoRollFor(clip); };

    // 選択。範囲選択は、ルーラーの範囲 (ループ) とは別のもの
    view.onSetSelectionRange = [this](double s, double e) { timelineView.setSelectionRange(s, e, e > s + 0.001); };
    view.onSelectionChanged  = [this]
    {
        // 選んだクリップや範囲のトラックを、トラック欄でも選ぶ (何も選んでいない時は、トラックの選択を変えない)
        if (const auto tracks = timelineView.getInvolvedTrackIndices(); ! tracks.empty())
        {
            trackHeaderPanel.setSelectedTracks(tracks);
            selectedTrackIndex = tracks.front();
        }
        trackHeaderPanel.repaintHeaders();   // テイクの ↑ ボタンの明るさが変わる
    };
}

// 右のマスター欄
void MainComponent::connectMasterPanel()
{
    auto& panel = masterPanel;
    panel.setPluginChain(&audioEngine.getMasterChain());
    panel.onResetPeakHold     = [this] { audioEngine.resetPeakHold(); };
    panel.onMasterGainChanged = [this](double gain)
    {
        audioEngine.setMasterGain((float) gain);
        const float db = juce::jlimit(-60.0f, 6.0f, juce::Decibels::gainToDecibels((float) gain, -60.0f));
        if (std::abs(db - appSettings.masterGainDb) >= 0.001f) changeSetting(&AppSettings::masterGainDb, db);
    };
    panel.onPluginAddRequest         = [this](int slot)     { choosePluginFor(-1, slot); };
    panel.onPluginEditRequest        = [this](int slot)     { openPluginEditor(-1, slot); };
    panel.onPluginRemoveRequest      = [this](int slot)     { removePlugin(-1, slot); };
    panel.onPluginSwapRequest        = [this](int a, int b) { swapPlugins(-1, a, b); };
    panel.onPluginBypassRequest      = [this](int slot)     { togglePluginBypassUndoable(-1, slot); };
    panel.onPluginDropFromOtherTrack = [this](int fromTrack, int fromSlot, int toSlot, bool copy)
        { handlePluginDropAcrossTracks(fromTrack, fromSlot, -1, toSlot, copy); };

    panel.onInsertSlotsVisibilityChanged = [this](bool on) { changeSetting(&AppSettings::masterInsertSlotsVisible, on); };
    panel.onCollapseToggled = [this](bool on)
    {
        changeSetting(&AppSettings::masterPanelCollapsed, on);
        resized();   // マスター欄の幅が変わる
    };
    showMasterSettings();
}

// 曲の設定のうち、マスター欄とメーターの表示に関わるもの
void MainComponent::showMasterSettings()
{
    masterPanel.setInsertSlotsVisible(appSettings.masterInsertSlotsVisible);
    masterPanel.setCollapsed(appSettings.masterPanelCollapsed);
    masterPanel.setVuReferenceLevel(appSettings.vuReferenceLevel);
    trackHeaderPanel.setVuReferenceLevel(appSettings.vuReferenceLevel);
    trackHeaderPanel.setLoudnessTargetLufs(appSettings.loudnessTargetLufs);
}

// ルーラー (小節・時刻・マーカー・テンポ・拍子・ループ範囲)
void MainComponent::connectRuler()
{
    auto& ruler = timelineView.getRuler();
    showRulerRows();
    ruler.onTimeRowVisibilityChanged = [this](bool on) { changeSetting(&AppSettings::rulerTimeRowVisible, on); showRulerRows(); };
    ruler.onBarsRowVisibilityChanged = [this](bool on) { changeSetting(&AppSettings::rulerBarsRowVisible, on); showRulerRows(); };

    // マーカー
    ruler.onAddMarker = [this](double t)
    {
        timelineView.commitMarkerNameEdit();   // 入力中の名前を先に確定する (追加の Undo に混ぜない)
        const auto before = captureMusicState();
        timelineView.addMarkerAtTime(t);       // 続けて名前の入力欄が開く (名前は別の Undo)
        pushMusicUndo(before);
    };
    ruler.onEditMarkerName     = [this](int index) { timelineView.beginMarkerNameEdit(index); };
    ruler.onClearMarkers       = [this] { editMusic([](MusicState& music) { music.markers.clear(); }); };
    ruler.onToggleMarkerColors = [this](bool on)
    {
        changeSetting(&AppSettings::useMarkerColors, on);
        timelineView.setAppSettings(appSettings);
    };

    // ルーラー上でのドラッグや削除。動かしている間は一覧だけが届き、終わった時に Undo へ積む
    ruler.onMusicEditCommitted  = [this](const auto& before, const auto& after) { pushMusicUndoFromLists(before, after); };
    ruler.onBpmChangesUpdated   = [this](const std::vector<BpmChange>& list)
    {
        appSettings.bpmChanges = list;
        std::sort(appSettings.bpmChanges.begin(), appSettings.bpmChanges.end(), [](auto& a, auto& b) { return a.timeSec < b.timeSec; });
        shareSettings();
    };
    ruler.onMeterChangesUpdated = [this](const std::vector<MeterChange>& list)
    {
        appSettings.meterChanges = list;
        std::sort(appSettings.meterChanges.begin(), appSettings.meterChanges.end(), [](auto& a, auto& b) { return a.barIndex < b.barIndex; });
        shareSettings();
    };
    ruler.onEditBpm        = [this](double sec) { showTempoDialog(sec); };
    ruler.onEditMeter      = [this](int bar)    { showMeterDialog(bar); };
    ruler.isTempoLocked    = [this] { return isRecording; };
    ruler.onSnapTime       = [this](double t) { return timelineView.snapTimePublic(t); };
    ruler.onSnapTimeForBpm = [this](double t, const std::vector<BpmChange>& changes) { return timelineView.snapTimeWithTempoMap(t, changes); };

    // ループ範囲 (LOOP のオン / オフは変えない)
    ruler.onSetLoopRange = [this](double s, double e) { setLoop(s, e, loopActive); };
    ruler.onClearLoop    = [this] { setLoop(0.0, 0.0, false); };
}

void MainComponent::showRulerRows()
{
    auto& ruler = timelineView.getRuler();
    ruler.setTimeRowVisible(appSettings.rulerTimeRowVisible);
    ruler.setBarsRowVisible(appSettings.rulerBarsRowVisible);
    trackHeaderPanel.setRulerHeight(ruler.getDesiredHeight());
    timelineView.resized();
    timelineView.repaint();
}

// 曲の設定を、タイムラインと再生へ渡す
void MainComponent::shareSettings()
{
    timelineView.setAppSettings(appSettings);
    audioEngine.setAppSettings(appSettings);
}

// ARA (Melodyne 等)
void MainComponent::connectAra()
{
    timelineView.getAraPluginChoices = [this]
    {
        std::vector<std::pair<juce::String, juce::String>> plugins;
        for (auto& p : araHost.getAraPlugins()) plugins.emplace_back(p.pluginId, p.name);
        return plugins;
    };
    timelineView.onOpenAraEditor = [this](Track* t, AudioClip* clip) { openAraEditor(t, clip); };
    timelineView.isTransportRunning = [this] { return isPlaying || isRecording; };
    timelineView.renderAraClip      = [this](Track* t, AudioClip* clip, juce::String& error) -> juce::File
    {
        syncAraNow();
        const auto out = getProjectAudioFolder().getNonexistentChildFile(
            clip->getFile().getFileNameWithoutExtension() + "_ara", ".wav", false);
        juce::MouseCursor::showWaitCursor();
        const bool ok = araHost.renderClipToFile(t, clip, out, audioEngine.getSampleRate(), audioEngine.getBufferSize(), error);
        juce::MouseCursor::hideWaitCursor();
        return ok ? out : juce::File();
    };

    // プラグインの画面からの再生の操作 (小節バーのクリックなど)。その画面が前にある時だけ受け付ける:
    // Melodyne は読み込み時に自分の初期状態 (位置 0 / ループ無し) を送ってくるため、そのまま受けると、
    // 開いた曲の再生位置とループ範囲が消える。録音中は、再生位置やループを変えない
    const auto allowed = [this] { return isPluginEditorWindowActive() && ! isRecording; };
    AraHost::TransportRequests requests;
    requests.seek         = [this, allowed](double t) { if (allowed()) seekTo(t); };
    requests.play         = [this, allowed] { if (allowed() && ! isPlaying) togglePlay(); };
    requests.stop         = [this, allowed] { if (allowed() && isPlaying) togglePlay(); };
    requests.setLoopRange = [this, allowed](double s, double e) { if (allowed() && e > s) setLoop(s, e, loopActive); };
    requests.enableLoop   = [this, allowed](bool on) { if (allowed()) setLooping(on); };
    araHost.setTransportRequests(std::move(requests));

    araHost.onInstanceWillBeDestroyed = [this](juce::AudioPluginInstance* p) { closePluginEditorFor(p); };
    araHost.onEdited = [this] { markProjectDirty(); };   // 自動保存と閉じる確認の対象にする
    araHost.onError  = [](const juce::String& text) { Notice::warn("ARA", text); };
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
    midiDeviceListConnection = juce::MidiDeviceListConnection::make([this] { midiDevicesChanged(); });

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
    // 以前のバージョンで見つけた VST3 には ARA 対応の印が付いていないので、起動して少し後に
    // 裏で 1 回だけ読み直す (「全て再スキャン」をしなくても ARA のメニューに出るように)。
    // 途中で止まった時 (終了 / プラグインの検索を始めた) は、次に起動した時にやり直す
    if (! AraHost::isCompiledIn() || appPrefs.araRecheckDone) return;
    const auto known = pluginManager.getKnownPluginList().getTypes();
    if (std::none_of(known.begin(), known.end(), [](auto& d) { return d.pluginFormatName == "VST3"; }))
    {
        finishAraRecheck();   // まだ何も見つけていない。これからの検索で正しく印が付く
        return;
    }
    callLater(5000, [safe = juce::Component::SafePointer<MainComponent>(this)]
    {
        if (safe == nullptr || safe->pluginManager.isScanning()) return;
        safe->pluginManager.startAraRecheck([safe](int found, bool completed)
        {
            if (safe == nullptr) return;
            if (completed) safe->finishAraRecheck();
            if (found > 0) safe->statusBar.setMessage(tr(u8"ARA 対応プラグインが見つかりました: ") + juce::String(found), 6000);
        });
    });
}

void MainComponent::finishAraRecheck()
{
    appPrefs.araRecheckDone = true;
    appPrefs.save();
}

// キー操作とメニューの受付
void MainComponent::installKeyHandling()
{
    commandManager.registerAllCommandsForTarget(this);
    addKeyListener(commandManager.getKeyMappings());
    globalKeyMonitor = std::make_unique<GlobalKeyMonitor>([this](int key, int mods) { return handleGlobalKey(key, mods); });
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
