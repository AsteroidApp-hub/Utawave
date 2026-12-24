// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 部品をつなぐ / 音の機器やタイマーを動かし始める / 片付ける

#include "MainComponent.h"
#include "CallLater.h"
#include "UI/Notice.h"
#include "VST/PluginChain.h"

MainComponent::MainComponent()
{
    setSize(1280, 800);
    setWantsKeyboardFocus(true);
    addKeyListener(this);
    applyTooltipVisibility();

    addAndMakeVisible(toolbar);
    addAndMakeVisible(trackHeaderPanel);
    addAndMakeVisible(timelineView);
    addAndMakeVisible(masterPanel);
    addAndMakeVisible(statusBar);

    // 機器を開く前に、全てつないでおく
    connectTransport();
    connectRecording();
    connectEditors();
    connectSession();
    connectFiles();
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
    shuttingDown = true;                   // 設定の窓が閉じる時の、サンプリングレートの案内を止める
    audioSettingsWindow.deleteAndZero();
    pluginManagerWindow.deleteAndZero();   // 検索中なら止めてから閉じる
    vblankAttachment = {};
    midiKeyboard.shutDown();               // 弾いた音は別のスレッドで届く
   #if JUCE_MAC
    juce::MenuBarModel::setMacMainMenu(nullptr);
   #endif
    // 窓は、中で使っているプラグインやトラックより先に
    pluginWindows.closeAll();
    pianoRolls.closeAll();
    araHost.clear();
    lyricsPad.close();                     // 開いたまま終了しても、位置と大きさを次回へ引き継ぐ
    stopTimer();
    session.stopAutoSave();
    removeKeyListener(this);
    recording.stop();
    appTrackCaptures.stop(audioEngine);
    streamMirror.stop(audioEngine);
    audioEngine.shutdown();
}

// ── 曲を扱う部品 ────────────────────────────────────────────────────

void MainComponent::connectTransport()
{
    transport.onStateChanged = [this] { showTransportState(); };
    transport.onMoved        = [this](double at) { showPosition(at); };
    transport.onHeard        = [this](double at)
    {
        timelineView.setPlayheadPosition(at);
        pianoRolls.showPlayhead(at);
        if (transport.isRecording()) timelineView.repaintLiveLeadingEdge();   // 録音中の波形の先も、再生バーと一緒に滑らかに伸ばす
    };
    transport.onLoopSet = [this]
    {
        const auto& loop = transport.getLoop();
        timelineView.setRulerRange(loop.start, loop.end, loop.active);
        toolbar.setLoopActive(loop.active);   // LOOP ボタンは押した時に自分で切り替わるので、変えなかった時は戻す
    };
    transport.onLoopEdited = [this] { markProjectDirty(); };
    transport.onStarted    = [this](double from) { recording.playbackStarted(from); };
    transport.onStopping   = [this] { recording.playbackStopping(); };
    transport.onJumped     = [this](double to) { recording.playheadJumped(to); };
}

void MainComponent::connectRecording()
{
    recordingMgr.setBitDepth(appSettings.projectBitDepth);
    recordingMgr.getAudioFolder = [this] { return folders.audio(); };

    recording.getSelectedTrack   = [this] { return selectedTrack(); };
    recording.isChoosingDevice   = [this] { return audioSettingsWindow != nullptr; };
    recording.lengthOfBarsBefore = [this](double at, int bars)   // 途中のテンポと拍子に合わせて、ルーラーの小節で数える
    {
        const auto& ruler = timelineView.getRuler();
        const int   bar   = ruler.barAtTime(at);
        return bar > bars ? ruler.barStartSecs(bar) - ruler.barStartSecs(bar - bars) : at;
    };
    recording.placeMidi = [this](Track& t, const auto& played, double stopPos, bool newTransaction)
        { return timelineView.placeRecordedMidiClip(&t, played, stopPos, newTransaction); };

    recording.onStatus    = [this](const juce::String& text, int ms) { showStatus(text, ms); };
    recording.onArmedByUs = [this]
    {
        syncInputMonitor();
        trackHeaderPanel.refresh();
    };
    recording.onStarted = [this](double from, bool midi, bool rolledFromStop)
    {
        timelineView.setMidiRecordingIndicator(midi, recording.getStart());
        showTransportState();
        if (! transport.isRecording()) return;
        updateLiveMidiTarget();   // 録るトラックの音で、すぐ鳴るようにする
        refreshViews();
        if (rolledFromStop) timelineView.setPlayheadPosition(from);
    };
    // 録音を置くと元のクリップが消えることがある。ドラッグの途中なら打ち切って、消えたクリップを触らせない
    recording.beforePlacingClips = [this]
        { if (juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown()) timelineView.abortMouseDragForExternalEdit(); };
    recording.onStopped = [this]
    {
        timelineView.setMidiRecordingIndicator(false, 0.0);
        markProjectDirty();
        showTransportState();
        refreshViews();
        waveforms.refresh();
    };
    recording.onDiscarded = [this]
    {
        timelineView.setMidiRecordingIndicator(false, 0.0);
        refreshViews();
    };
    recording.onClipsReplaced = [this]
    {
        markProjectDirty();
        refreshViews();
        waveforms.refresh();   // クリップを作り直すので、波形も読み直す
        audioEngine.preparePlayback(trackManager);
    };
}

void MainComponent::connectEditors()
{
    undoManager.setMaxNumberOfStoredUnits(30000, 200);   // 多くすると、消したトラックや波形をその分だけ持ち続ける

    inserts.onEdited      = [this] { markProjectDirty(); };
    inserts.onLeaving     = [this](juce::AudioPluginInstance* plugin) { pluginWindows.closeFor(plugin); };
    inserts.finishLoading = [this] { restorer.finishNow(); };

    trackEditor.insertAfter = [this]   // 選んでいるトラックのうち、いちばん下のもののすぐ後ろ
    {
        const auto& selected = trackHeaderPanel.getSelectedTrackIndices();
        return selected.empty() ? -1 : *selected.rbegin();
    };
    trackEditor.onAdded = [this]
    {
        refreshViews();
        audioEngine.invalidatePlayback();
        markProjectDirty();
    };
    trackEditor.onAddedOrRemoved = [this]
    {
        selectTracks({});
        waveforms.refresh();
        tracksEdited();
    };
    trackEditor.onArranged      = [this] { tracksEdited(); };
    trackEditor.onSelect        = [this](const std::vector<Track*>& tracks) { selectTracks(tracks); };
    trackEditor.onValuesChanged = [this]
    {
        trackHeaderPanel.refresh();
        trackSettingsChanged();
        audioEngine.invalidatePlayback();
    };
    trackEditor.onLeaving = [this](Track* t)
    {
        recordingMgr.trackWillBeRemoved(t);
        auto& chain = t->getPluginChain();
        for (int slot = 0; slot < chain.getNumPlugins(); ++slot) pluginWindows.closeFor(chain.getPlugin(slot));
        for (int i = 0; i < t->getMidiClipCount(); ++i) pianoRolls.closeFor(t->getMidiClip(i));
    };
    trackEditor.onClipsEdited = [this] { clipsEdited(); };
    trackEditor.onClipMoved   = [this] { clipsPlaced(); };

    music.getMarkers  = [this] { return timelineView.getMarkers(); };
    music.onChanged   = [this](const MusicState& now) { musicChanged(now); };
    music.isRecording = [this] { return transport.isRecording(); };
    music.onRefused   = [this]
    {
        toolbar.setBpm(music.getBpm());   // 入力した数字を元へ戻す
        showStatus(tr(u8"録音中はテンポと拍子を変更できません"), 3000);
    };

    midiKeyboard.onStepInput = [this](const juce::MidiMessage& m) { playStepInput(m); };
}

// 曲のファイル
void MainComponent::connectSession()
{
    const auto stop = [this] { if (transport.isRunning()) transport.stop(); };
    session.fillIn = [this](ProjectManager::State& s)
    {
        s.pluginManager = &pluginManager;
        music.fillIn(s);
        transport.fillIn(s);
    };
    session.getView      = [this] { return ProjectSession::View { timelineView.getMarkers(), timelineView.getHorizontalZoom() }; };
    session.isRecording  = [this] { return transport.isRecording(); };
    session.isBusy       = [this] { return isModalTaskBusy(); };
    session.stopPlayback = stop;
    session.onStatus     = [this](const juce::String& text, int ms) { showStatus(text, ms); };
    session.onSaved      = [this] { timelineView.refresh(); };
    session.onClosing    = [this]
    {
        undoManager.clearUndoHistory();
        timelineView.clearClipboard();
        timelineView.clearSelectionsAfterExternalEdit();
        timelineView.setSelectionRange(0.0, 0.0, false);   // 範囲選択が残ると、Delete で新しい曲を削る
        pianoRolls.closeAll();
        pluginWindows.closeAll();   // プラグイン本体より先に
        sampleRate.forgetSong();
    };
    session.onLoaded        = [this](const ProjectSession::View& view) { showLoadedSong(view); };
    session.onFormatDecided = [this]
    {
        sampleRate.matchDeviceToSong();
        recordingMgr.setBitDepth(appSettings.projectBitDepth);
        statusBar.setBitDepth(appSettings.projectBitDepth);
        syncInputMonitor();   // 保存されていた I / R。前の曲の状態もここで消える
    };
    session.onReady  = [this] { waveforms.refresh(); };
    session.onOpened = [this]
    {
        sampleRate.warnIfMismatched();
        secondTick = 20;      // 下の帯の表示も、次の定期処理で新しくする
    };

    restorer.onStatus   = [this](const juce::String& text, int ms) { showStatus(text, ms); };
    restorer.onFinished = [this] { audioEngine.invalidatePlayback(); };   // 遅れの補正を、読み込んだプラグインで作り直す

    audioFiles.prepareToChange = [this, stop]
    {
        if (transport.isRecording() || isModalTaskBusy()) return false;
        stop();
        return true;
    };
    audioFiles.filesOnClipboard = [this] { return timelineView.getClipboardFiles(); };

    lyricsPad.getText       = [this] { return juce::String::fromUTF8(appSettings.lyrics.c_str()); };
    lyricsPad.onTextChanged = [this](const juce::String& text) { appSettings.lyrics = text.toStdString(); markProjectDirty(); };
}

// 音声ファイルの取り込み・書き出し・レートの変換・波形
void MainComponent::connectFiles()
{
    fileImporter.getCacheFolderCb = [this] { return folders.cache(); };

    importer.getSelectedTrack = [this] { return selectedTrack(); };
    importer.onClipsEdited    = [this] { clipsEdited(); };
    importer.onPlaced         = [this] { clipsPlaced(); };
    importer.addMarkers       = [this](const auto& markers) { timelineView.addMarkersNoEdit(markers); };
    importer.onDialogDone     = [this] { grabKeyboardFocus(); };   // Space などのキーがすぐ効くように

    exporter.prepare = [this]
    {
        restorer.finishNow();   // プラグインの欠けた書き出しを防ぐ
        syncAra();
        return ! araHost.isAnalysisPending();
    };
    exporter.barAt      = [this](double sec) { return timelineView.getRuler().barAtTime(sec); };
    exporter.startOfBar = [this](int bar)    { return timelineView.getRuler().barStartSecs(bar); };

    sampleRate.audioFolder      = [this] { return folders.audio(); };
    sampleRate.onStatus         = [this](const juce::String& text, int ms) { showStatus(text, ms); };
    sampleRate.prepareToConvert = [this]
    {
        if (transport.isRecording()) return false;
        if (transport.isPlaying()) transport.stop();
        return true;
    };
    sampleRate.replaceFiles = [this](const std::map<juce::String, juce::File>& converted)
    {
        const int changed = timelineView.replaceClipFilesUndoable(converted, tr(u8"サンプリングレートを変換"));
        audioEngine.invalidatePlayback();
        waveforms.refresh();
        return changed;
    };

    waveforms.onRedrawAll = [this] { timelineView.repaint(); };
    waveforms.onClipGrew  = [this](const AudioClip& c) { timelineView.repaintTimeRange(c.getStartPosition(), c.getStartPosition() + c.getDuration()); };
    waveforms.onProgress  = [this](int pending, int total) { statusBar.setWaveformProgress(pending, total); };
    waveforms.onAllLoaded = [this]
    {
        showStatus(tr(u8"波形の読み込みが完了しました"), 3000);
        // そろった波形を保存しておくと、次に開いた時に読み直さずに済む。音声が同じでも必ず書く
        // (読み込みの途中で保存した、欠けたものが残っていることがある)
        if (folders.isSaved()) trackManager.saveThumbnailCache(folders.waveforms(), folders.audio(), /*force*/ true);
    };
}

// ── 画面の部品 ──────────────────────────────────────────────────────

// 下部のステータスバー
void MainComponent::connectStatusBar()
{
    // ステータスバーの CPU 表示: AudioDeviceManager の負荷を 0〜100% で返す
    statusBar.getCpuPercent = [this] {
        return audioEngine.getDeviceManager().getCpuUsage() * 100.0;
    };
    statusBar.onHelpClicked = [this] { showShortcutsDialog(); };
    statusBar.onLyricsClicked = [this] { lyricsPad.toggle(); };
    statusBar.onSampleRateClicked = [this]
    {
        sampleRate.askAgain();   // 「変換しない」を選んだ後でも、クリックすれば案内を出し直す
        // 機器の設定を後から直した場合はここで合わせ直す (合えば案内は出ない)。録音中は機器を触らない
        if (! transport.isRecording()) sampleRate.matchDeviceToSong();
        sampleRate.warnIfMismatched();
        secondTick = 20;
    };
}

// 上部のツールバー
void MainComponent::connectToolbar()
{
    toolbar.onPlay              = [this] { transport.toggle(); };
    toolbar.onStop              = [this] { transport.stop(); };
    toolbar.onRecord            = [this] { recording.toggle(); };
    toolbar.onRewind            = [this] { transport.rewind(); };
    toolbar.onAudioSettings     = [this] { showAudioSettings(); };
    toolbar.onPreferences       = [this] { showPreferences(); };
    toolbar.onImport            = [this] { importer.choose(SongImporter::Kind::Any); };
    toolbar.onExport            = [this] { exporter.openDialog(); };
    toolbar.onMetronomeSettings = [this] { openMetronomeDialog(); };
    toolbar.onBpmChanged        = [this](double newBpm) { music.setBpm(newBpm); };
    toolbar.onLoopToggle        = [this](bool on)       { transport.setLooping(on); };

    toolbar.onSnapModeSelected = [this](int mode)
    {
        changeSetting(&AppSettings::snapMode, (SnapMode) mode);
        timelineView.setAppSettings(appSettings);
        showSnapMode();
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
        if (auto* t = trackManager.getClickTrack()) trackEditor.change(t, [t, on] { t->setMuted(! on); });
        else                                        audioEngine.getMetronome().setEnabled(on);
    };
}

// 左のトラック欄
void MainComponent::connectTrackHeader()
{
    auto& panel = trackHeaderPanel;
    trackManager.onChanged = [this] { refreshTracks(); };

    // 追加・削除・並べ替え。並べ替えはトラック欄が済ませているので、Undo に積むだけ
    panel.onAddTrackWithMode        = [this](bool stereo, bool atBottom) { trackEditor.addAudio(stereo, atBottom); };
    panel.onAddMidiTrack            = [this] { trackEditor.addMidi(); };
    panel.onAddClickTrack           = [this] { trackEditor.addClick(); syncClickTrack(); };
    panel.onAddFolderTrack          = [this] { trackEditor.addFolder(); };
    panel.onAddAppTrack             = [this] { trackEditor.addAppCapture(); };
    panel.onTracksDeleteRequest     = [this](const std::vector<int>& tracks) { if (! transport.isRecording()) trackEditor.remove(tracks); };
    panel.onTrackDuplicateRequest   = [this](int track, bool withTakes)      { trackEditor.duplicate(track, withTakes); };
    panel.onTracksMoveToFolder      = [this](const std::vector<int>& tracks, int folder) { trackEditor.moveToFolder(tracks, folder); };
    panel.onTracksReordered         = [this](auto before, auto after, auto moved)
        { trackEditor.recordReorder(std::move(before), std::move(after), std::move(moved)); };
    panel.onTracksReorderedToFolder = [this](auto before, auto after, auto moved, auto parentsBefore, Track* newParent)
        { trackEditor.recordFolderDrop(std::move(before), std::move(after), std::move(moved), parentsBefore, newParent); };

    // メニューや表示の出し分け (環境設定)
    panel.folderTracksEnabled = [this] { return appPrefs.enableFolderTracks; };
    panel.folderExtrasEnabled = [this] { return appPrefs.showFolderPanRev; };
    panel.appTracksEnabled    = [this]
        { return AppAudioCapture::releaseUnlocked && AppAudioCapture::isSupported() && appPrefs.enableAppCaptureTracks; };

    // 選択と編集。主選択の番号だけを控える (ここで setSelectedTrack() を呼ぶと、Cmd / Shift で広げた選択が 1 本に戻る)
    panel.onTrackSelected     = [this](int track) { selectedTrackIndex = track; };
    panel.onTrackEditUndoable = [this](Track* t, std::function<void()> change) { trackEditor.change(t, change); };
    // Shift+Option+クリック: 押したトラックと選んでいるトラックを、まとめて同じ値にする
    const auto withSelected = [this](int clicked)
    {
        auto all = trackHeaderPanel.getSelectedTrackIndices();
        all.insert(clicked);
        return std::vector<int>(all.begin(), all.end());
    };
    panel.onTrackSoloBatch    = [this, withSelected](int clicked, bool on) { trackEditor.soloAll(withSelected(clicked), on); };
    panel.onTrackMuteBatch    = [this, withSelected](int clicked, bool on) { trackEditor.muteAll(withSelected(clicked), on); };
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
    panel.onGetTrackOutPeakL    = [this](int track) { return audioEngine.getMeters().getTrackPeakL(track); };
    panel.onGetTrackOutPeakR    = [this](int track) { return audioEngine.getMeters().getTrackPeakR(track); };
    panel.onGetTrackOutVUL      = [this](int track) { return audioEngine.getMeters().getTrackVUL(track); };
    panel.onGetTrackOutVUR      = [this](int track) { return audioEngine.getMeters().getTrackVUR(track); };

    // INS のプラグイン
    panel.onPluginAddRequest       = [this](int track, int slot)     { choosePluginFor(track, slot); };
    panel.onPluginEditRequest      = [this](int track, int slot)     { openPluginEditor(track, slot); };
    panel.onPluginRemoveRequest    = [this](int track, int slot)     { inserts.remove(inserts.chainAt(track), slot); };
    panel.onPluginSwapRequest      = [this](int track, int a, int b) { inserts.swap(inserts.chainAt(track), a, b); };
    panel.onPluginBypassRequest    = [this](int track, int slot)     { inserts.toggleBypass(inserts.chainAt(track), slot); };
    panel.onPluginDropAcrossTracks = [this](int fromTrack, int fromSlot, int toTrack, int toSlot, bool copy)
        { dropPlugin(fromTrack, fromSlot, toTrack, toSlot, copy); };
}

// 波形・MIDI を並べる欄
void MainComponent::connectTimeline()
{
    auto& view = timelineView;
    view.onVerticalScroll = [this](int y)      { trackHeaderPanel.setScrollY(y); };
    view.onSeek           = [this](double sec) { transport.seek(sec); };

    // 編集と Undo
    view.setUndoManager(&undoManager);
    view.setEditChangeCallback([this]
    {
        markProjectDirty();
        refreshViews();
        pianoRolls.repaint();   // クリップが動くと小節番号が変わる
        audioEngine.invalidatePlayback();
    });
    // 編集で外した波形クリップは、再生が使い終わってから消す
    view.setEditBeforeChangeCallback([this](std::vector<std::unique_ptr<AudioClip>>&& clips)
        { audioEngine.deferClipDestruction(std::move(clips)); });
    view.onMoveClipToNewTrack    = [this](const ClipState& clip, bool stereo, Lane* from, AudioClip* moved)
        { trackEditor.moveClipToNewTrack(clip, stereo, from, moved); };
    view.onApplyDetectedBpm      = [this](double newBpm) { music.setBpm(newBpm); };
    view.onWaveformRefreshNeeded = [this] { waveforms.refresh(); };
    view.getAudioFolder          = [this] { return folders.audio(); };

    // ファイルを落とした時
    view.onImportAudioFiles = [this](const juce::Array<juce::File>& files, double sec, int track) { importer.dropAudio(files, sec, track); };
    view.onImportMidi       = [this](const juce::File& file, double sec) { importer.openMidi(file, sec); };

    // MIDI クリップとピアノロール
    view.onMidiClipDoubleClicked  = [this](MidiClip* clip, Track* t) { openPianoRollFor(clip, t); };
    view.onMidiClipWillBeRemoved  = [this](MidiClip* clip) { pianoRolls.closeFor(clip); };
    view.onMidiClipContentChanged = [this](MidiClip* clip) { pianoRolls.reload(clip); };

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
    panel.onResetPeakHold     = [this] { audioEngine.getMeters().resetPeakHold(); };
    panel.onMasterGainChanged = [this](double gain)
    {
        audioEngine.setMasterGain((float) gain);
        const float db = juce::jlimit(-60.0f, 6.0f, juce::Decibels::gainToDecibels((float) gain, -60.0f));
        if (std::abs(db - appSettings.masterGainDb) >= 0.001f) changeSetting(&AppSettings::masterGainDb, db);
    };
    panel.onPluginAddRequest         = [this](int slot)     { choosePluginFor(-1, slot); };
    panel.onPluginEditRequest        = [this](int slot)     { openPluginEditor(-1, slot); };
    panel.onPluginRemoveRequest      = [this](int slot)     { inserts.remove(inserts.chainOf(nullptr), slot); };
    panel.onPluginSwapRequest        = [this](int a, int b) { inserts.swap(inserts.chainOf(nullptr), a, b); };
    panel.onPluginBypassRequest      = [this](int slot)     { inserts.toggleBypass(inserts.chainOf(nullptr), slot); };
    panel.onPluginDropFromOtherTrack = [this](int fromTrack, int fromSlot, int toSlot, bool copy)
        { dropPlugin(fromTrack, fromSlot, -1, toSlot, copy); };

    panel.onInsertSlotsVisibilityChanged = [this](bool on) { changeSetting(&AppSettings::masterInsertSlotsVisible, on); };
    panel.onCollapseToggled = [this](bool on)
    {
        changeSetting(&AppSettings::masterPanelCollapsed, on);
        resized();   // マスター欄の幅が変わる
    };
    showMasterSettings();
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
        const auto before = music.now();
        timelineView.addMarkerAtTime(t);       // 続けて名前の入力欄が開く (名前は別の Undo)
        music.record(before);
    };
    ruler.onEditMarkerName     = [this](int index) { timelineView.beginMarkerNameEdit(index); };
    ruler.onClearMarkers       = [this] { music.clearMarkers(); };
    ruler.onToggleMarkerColors = [this](bool on)
    {
        changeSetting(&AppSettings::useMarkerColors, on);
        timelineView.setAppSettings(appSettings);
    };

    // ルーラー上でのドラッグや削除。動かしている間は一覧だけが届き、終わった時に Undo へ積む
    ruler.onMusicEditCommitted  = [this](const TimelineRuler::EditLists& before, const TimelineRuler::EditLists& after)
    {
        const auto with = [now = music.now()](const TimelineRuler::EditLists& lists)   // 曲の頭のテンポと拍子は変わらない
        {
            auto changed = now;
            changed.bpmChanges   = lists.bpmChanges;
            changed.meterChanges = lists.meterChanges;
            changed.markers      = lists.markers;
            return changed;
        };
        music.record(with(before), with(after));
    };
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
    ruler.onEditBpm        = [this](double sec) { TempoDialogs::openBpm(music, appSettings, sec); };
    ruler.onEditMeter      = [this](int bar)    { TempoDialogs::openMeter(music, appSettings, bar); };
    ruler.isTempoLocked    = [this] { return transport.isRecording(); };
    ruler.onSnapTime       = [this](double t) { return timelineView.getScene().snap(t); };
    ruler.onSnapTimeForBpm = [this](double t, const std::vector<BpmChange>& changes) { return timelineView.getScene().snap(t, changes); };

    // ループ範囲 (LOOP のオン / オフは変えない)
    ruler.onSetLoopRange = [this](double s, double e) { transport.setLoop(s, e, transport.getLoop().active); };
    ruler.onClearLoop    = [this] { transport.setLoop(0.0, 0.0, false); };
}

// ARA (Melodyne 等)
void MainComponent::connectAra()
{
    timelineView.ara.plugins = [this]
    {
        std::vector<std::pair<juce::String, juce::String>> plugins;
        for (auto& p : araHost.getAraPlugins()) plugins.emplace_back(p.pluginId, p.name);
        return plugins;
    };
    timelineView.ara.openEditor = [this](Track* t, AudioClip* clip) { openAraEditor(t, clip); };
    timelineView.ara.isTransportRunning = [this] { return transport.isRunning(); };
    timelineView.ara.render = [this](Track* t, AudioClip* clip, juce::String& error) { return renderAraClip(t, clip, error); };

    // プラグインの画面からの再生の操作 (小節バーのクリックなど)。その画面が前にある時だけ受け付ける:
    // Melodyne は読み込み時に自分の初期状態 (位置 0 / ループ無し) を送ってくるため、そのまま受けると、
    // 開いた曲の再生位置とループ範囲が消える。録音中は、再生位置やループを変えない
    const auto allowed = [this] { return pluginWindows.isActive() && ! transport.isRecording(); };
    AraHost::TransportRequests requests;
    requests.seek         = [this, allowed](double t) { if (allowed()) transport.seek(t); };
    requests.play         = [this, allowed] { if (allowed() && ! transport.isPlaying()) transport.toggle(); };
    requests.stop         = [this, allowed] { if (allowed() && transport.isPlaying()) transport.toggle(); };
    requests.setLoopRange = [this, allowed](double s, double e) { if (allowed() && e > s) transport.setLoop(s, e, transport.getLoop().active); };
    requests.enableLoop   = [this, allowed](bool on) { if (allowed()) transport.setLooping(on); };
    araHost.setTransportRequests(std::move(requests));

    araHost.onInstanceWillBeDestroyed = [this](juce::AudioPluginInstance* p) { pluginWindows.closeFor(p); };
    araHost.onEdited = [this] { markProjectDirty(); };   // 自動保存と閉じる確認の対象にする
    araHost.onError  = [](const juce::String& text) { Notice::warn("ARA", text); };
}

// 音の機器・配信ミラー・MIDI キーボードを開き、アプリ設定を反映する
void MainComponent::startAudioAndMidi()
{
    toolbar.setBpm(music.getBpm());
    audioEngine.getMetronome().setBpm(music.getBpm());
    toolbar.setTimePosition(0.0, 1, 1);
    statusBar.setBitDepth(appSettings.projectBitDepth);

    audioEngine.initialise();

    // 録音レイテンシ補正の設定 (アプリ全体設定) をエンジンへ反映
    audioEngine.getLatency().setPreference(appPrefs.recLatencyAutoComp,
                                        appPrefs.recLatencyManualMs);
    // ディスクストリーミング (再生の音声読み込みを先読みスレッドへ分離) の ON/OFF を反映
    audioEngine.setDiskStreamingEnabled(appPrefs.diskStreaming);
    // オーディオのマルチコア処理 (トラック描画を複数コアへ分散) の ON/OFF を反映
    audioEngine.setMulticoreAudioEnabled(appPrefs.multicoreAudio);
    timelineView.setSwipeCompEnabled(appPrefs.swipeComping);
    timelineView.setHighlightUsedTakes(appPrefs.highlightUsedTakes);
    timelineView.setTimeStretchEnabled(appPrefs.enableTimeStretch);
    // 配信ミラー出力 (最終ミックスを別デバイスへ複製) を設定に応じて開始。起動時の失敗
    // (デバイス取り外し等) は稀だが配信前に気付けるようダイアログで知らせる
    applyStreamMirror(/*showErrors*/ true);

    // MIDI キーボード入力を設定に応じて開く。起動時はキーボードの電源が入っていないのが普通
    // なのでエラーは出さない (抜き差しリスナーが後から繋がったデバイスを自動で開き直す)
    applyMidiKeyboard(/*showErrors*/ false);
    midiKeyboard.watchDevices([this]
    {
        // つながったままなら、開き直さない (その間に離した鍵の知らせが届かず、鳴ったままになる)
        if (appPrefs.midiInputEnabled && ! midiKeyboard.isStillPluggedIn()) applyMidiKeyboard(/*showErrors*/ false);
    });

    if (auto* dev = audioEngine.getDeviceManager().getCurrentAudioDevice())
    {
        int sr = (int)dev->getCurrentSampleRate();
        timelineView.setSampleRate((double)sr);
    }
}

// 画面の更新・自動保存・プラグイン一覧
void MainComponent::startTimers()
{
    // 20Hz: メーター/数値表示/ループ検出/録音オーバーレイの更新。再生バー自体は
    // vblankAttachment 側でディスプレイのリフレッシュに同期して動かす。
    startTimerHz(20);

    // 再生バーをディスプレイの垂直同期に合わせて更新 (60/120Hz 等に自動追従)。
    // タイムスタンプ付きコールバックで「次フレームの提示時刻」を受け取り等速補間する。
    vblankAttachment = juce::VBlankAttachment(this, [this](double nextFrame)
        { transport.frame(nextFrame, [this] { return scrubKeyDirection(); }); });

    session.restartAutoSave();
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
