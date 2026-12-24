// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 画面の配置と、曲や設定が変わった後の、画面と再生の更新

#include "MainComponent.h"
#include "Audio/TrackSettingsSync.h"
#include "UI/Notice.h"

bool MainComponent::isAnyModalOpen()
{
    auto* modals = juce::ModalComponentManager::getInstanceWithoutCreating();
    return modals != nullptr && modals->getNumModalComponents() > 0;
}

// ── 配置 ────────────────────────────────────────────────────────────

void MainComponent::paint(juce::Graphics& g) { g.fillAll(AppColours::background); }

void MainComponent::resized()
{
    auto b = getLocalBounds();
   #if ! JUCE_MAC
    if (menuBar) menuBar->setBounds(b.removeFromTop(24));
   #endif
    toolbar.setBounds(b.removeFromTop(toolbarHeight));
    statusBar.setBounds(b.removeFromBottom(statusBarHeight));
    masterPanel.setBounds(b.removeFromRight(masterPanel.isCollapsed() ? MasterPanel::kCollapsedWidth : masterPanelWidth));

    // どれかのトラックで INS を開いていれば、トラック欄を広げる
    const auto tracks = trackManager.getTracks();
    const bool inserts = std::any_of(tracks.begin(), tracks.end(), [](const Track* t) { return t->isInsertSlotsVisible(); });
    trackHeaderPanel.setBounds(b.removeFromLeft(trackHeaderWidth + (inserts ? Track::insertAreaWidth : 0)));
    timelineView.setBounds(b);
}

// ── トラック ────────────────────────────────────────────────────────

void MainComponent::refreshViews()
{
    trackHeaderPanel.refresh();
    timelineView.refresh();
}

void MainComponent::tracksEdited()
{
    refreshViews();
    audioEngine.invalidatePlayback();
    trackSettingsChanged();
    markProjectDirty();
}

// 並びが変わると番号がずれるので、トラックそのもので選び直す
void MainComponent::selectTracks(const std::vector<Track*>& tracks)
{
    std::vector<int> indices;
    for (auto* t : tracks)
        if (const int i = trackManager.indexOf(t); i >= 0) indices.push_back(i);
    selectedTrackIndex = indices.empty() ? -1 : indices.front();
    trackHeaderPanel.setSelectedTracks(indices);
}

void MainComponent::refreshTracks()
{
    // 主選択は番号で持っているので、同じトラックを指すように付け直す (消えたら -1)
    const Track* selected = juce::isPositiveAndBelow(selectedTrackIndex, (int) lastTrackOrder.size())
                              ? lastTrackOrder[(size_t) selectedTrackIndex] : nullptr;
    const auto tracks = trackManager.getTracks();
    lastTrackOrder.assign(tracks.begin(), tracks.end());
    if (selected != nullptr) selectedTrackIndex = trackManager.indexOf(selected);

    refreshViews();
    if (playLanesChanged()) audioEngine.invalidatePlayback();
}

// 再生の準備はトラックを番号で持つ。並びや、鳴らすレーン (テイクのソロ) が変わったら作り直す
bool MainComponent::playLanesChanged()
{
    std::vector<std::pair<const Track*, int>> now;
    for (auto* t : trackManager.getTracks()) now.emplace_back(t, t->getPlayLaneIndex());
    if (now == lastPlayLanes) return false;
    lastPlayLanes = std::move(now);
    return true;
}

void MainComponent::trackSettingsChanged()
{
    // 曲を開いた後のプラグインの読み込みも、枠の作り直しを通ってここへ届く。未保存の変更には数えない
    if (! restorer.isRestoring()) markProjectDirty();
    syncInputMonitor();
    if (playLanesChanged()) audioEngine.invalidatePlayback();   // 変わった時だけ (音量のドラッグのたびに作り直さない)
    syncClickTrack();
    resized();                      // INS を出すとトラック欄の幅が変わる
    trackHeaderPanel.resized();
    timelineView.refresh();
}

void MainComponent::syncInputMonitor()
{
    TrackSettingsSync::inputMonitor(audioEngine, trackManager, appPrefs.monitorThroughInserts);
}

void MainComponent::syncClickTrack()
{
    if (! TrackSettingsSync::click(audioEngine, trackManager)) return;
    toolbar.setMetronomeActive(audioEngine.getMetronome().isEnabled());
    metronomeDialog.show({ audioEngine.getMetronome().getVolume(), audioEngine.getMetronome().getPan(),
                           audioEngine.getMetronome().getSound(), audioEngine.getMetronome().getAccent() });
}

// ── クリップ ────────────────────────────────────────────────────────

// クリップが増えた / 消えた (元に戻す / やり直しでも)
void MainComponent::clipsEdited()
{
    markProjectDirty();
    refreshViews();
    audioEngine.invalidatePlayback();
    waveforms.refresh();
}

// 取り込みなどで置き終えた
void MainComponent::clipsPlaced()
{
    refreshViews();
    audioEngine.preparePlayback(trackManager);
    waveforms.refresh();
    markProjectDirty();
}

// ── 再生と位置 ──────────────────────────────────────────────────────

void MainComponent::showTransportState()
{
    toolbar.setPlaying(transport.isPlaying());
    toolbar.setRecording(transport.isRecording());
}

void MainComponent::showTime(double seconds)
{
    int bar, beat;
    appSettings.barAndBeatAtTime(seconds, bar, beat);
    toolbar.setTimePosition(seconds, bar, beat);
}

// 止まっている時の位置を、すべての画面にそろえて出す
void MainComponent::showPosition(double seconds)
{
    showTime(seconds);
    timelineView.setPlayheadPosition(seconds);
    pianoRolls.showPlayhead(seconds);
}

// ── 曲の設定 ────────────────────────────────────────────────────────

void MainComponent::shareSettings()
{
    timelineView.setAppSettings(appSettings);
    audioEngine.setAppSettings(appSettings);
}

// テンポ・拍子・マーカーが変わった
void MainComponent::musicChanged(const MusicState& now)
{
    toolbar.setBpm(music.getBpm());
    timelineView.setBpm(music.getBpm());
    timelineView.setMarkers(now.markers);
    audioEngine.getMetronome().setBpm(music.getBpm());
    audioEngine.getMetronome().setBeatsPerBar(appSettings.meterNumerator);
    shareSettings();
    if (! transport.isPlaying()) showTime(transport.getPosition());   // 止まっていても、同じ秒の小節番号が変わる
    markProjectDirty();
    timelineView.repaint();   // refresh() だと、追加したばかりのマーカーの名前の入力欄が閉じることがある
}

void MainComponent::showSnapMode()
{
    // SnapMode (AppSettings.h) の並び
    static const char* const labels[] = { "Off", "1/1", "1/2", "1/4", "1/8", "1/16", "1/32", "1/4 T", "1/8 T", "1/16 T" };
    if (const int mode = (int) appSettings.snapMode; juce::isPositiveAndBelow(mode, juce::numElementsInArray(labels)))
        toolbar.setSnapLabel(labels[mode], mode != 0);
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

// マスター欄とメーターの表示に関わるもの
void MainComponent::showMasterSettings()
{
    masterPanel.setInsertSlotsVisible(appSettings.masterInsertSlotsVisible);
    masterPanel.setCollapsed(appSettings.masterPanelCollapsed);
    masterPanel.setVuReferenceLevel(appSettings.vuReferenceLevel);
    trackHeaderPanel.setVuReferenceLevel(appSettings.vuReferenceLevel);
    trackHeaderPanel.setLoudnessTargetLufs(appSettings.loudnessTargetLufs);
}

// 開いた曲の内容を、画面と再生へ渡す
void MainComponent::showLoadedSong(const ProjectSession::View& view)
{
    // 再生
    transport.loaded();
    audioEngine.getMetronome().setBpm(music.getBpm());
    audioEngine.getMetronome().setBeatsPerBar(appSettings.meterNumerator);
    audioEngine.setAppSettings(appSettings);
    audioEngine.setMasterGain(juce::Decibels::decibelsToGain(appSettings.masterGainDb, -100.0f));

    // ツールバー
    const auto& loop = transport.getLoop();
    toolbar.setBpm(music.getBpm());
    toolbar.setLoopActive(loop.active);
    toolbar.setCountInBars(appSettings.countInBars);
    toolbar.setPreRollSecs(appSettings.preRollSecs);
    showSnapMode();

    // タイムライン
    timelineView.setBpm(music.getBpm());
    timelineView.setMarkers(view.markers);
    timelineView.setRulerRange(loop.start, loop.end, loop.active);
    timelineView.setAppSettings(appSettings);
    timelineView.setHorizontalZoom(view.pixelsPerBeat);
    showRulerRows();
    showPosition(transport.getPosition());

    // トラック欄。refresh() では作り直されないことがある: 読み込み中にトラックを足すたびに作られるが、
    // MIDI などの種類はその後に決まるので、最後のトラックだけ音声トラックの見た目のまま残る
    trackHeaderPanel.forceRebuild();

    // マスター
    showMasterSettings();
    masterPanel.setGainDb(appSettings.masterGainDb);

    lyricsPad.showSong();   // 前の曲の歌詞のままだと、そこで入力した時に新しい曲の歌詞を上書きする

    timelineView.refresh();
    audioEngine.preparePlayback(trackManager);
    syncClickTrack();       // CLICK トラックが無ければメトロノームは止まる
    resized();              // トラック欄とマスターの幅は、INS の表示で変わる
}

// ── アプリの設定 ────────────────────────────────────────────────────

void MainComponent::applyTooltipVisibility()
{
    static UtawaveLookAndFeel look;   // 説明の窓より長生きさせる
    if (! appPrefs.showTooltips) tooltipWindow.reset();   // 1 つも無ければ、アプリ全体で説明が出ない
    else if (tooltipWindow == nullptr)
    {
        tooltipWindow = std::make_unique<juce::TooltipWindow>(this);
        tooltipWindow->setLookAndFeel(&look);
    }
    // 別の窓なので、それぞれが自分の説明の窓を持つ
    pianoRolls.forEach([this](PianoRollEditor& editor, MidiClip&) { editor.setTooltipsEnabled(appPrefs.showTooltips); });
}

// 起動した時と、設定を変えた時。始められなくても設定は OFF に戻さない (機器をつなぎ直して再起動すれば復帰する)
void MainComponent::applyStreamMirror(bool showErrors)
{
    // 配信中に黙って止まったままにならないように知らせる。作業を止めない所に出す
    streamMirror.onLost    = [this] { showStatus(tr(u8"配信ミラー出力の機器が止まりました。つなぎ直すと自動で再開します"), 15000); };
    streamMirror.onResumed = [this] { showStatus(tr(u8"配信ミラー出力を再開しました"), 5000); };

    // 出力先が未選択の間は始めない (勝手に既定の機器を選ばない)
    if (! appPrefs.streamMirrorEnabled || appPrefs.streamMirrorDevice.isEmpty())
    {
        streamMirror.stop(audioEngine);
        return;
    }
    if (const auto error = streamMirror.start(appPrefs.streamMirrorDevice, audioEngine); error.isNotEmpty() && showErrors)
        Notice::warn(tr(u8"配信ミラー出力"), tr(u8"配信ミラー出力を開始できませんでした。") + "\n" + error);
}

// 起動した時・設定を変えた時・機器を抜き差しした時
void MainComponent::applyMidiKeyboard(bool showErrors)
{
    const auto device    = appPrefs.midiInputEnabled ? appPrefs.midiInputDevice : juce::String();
    const bool connected = midiKeyboard.open(device);
    if (! connected && device.isNotEmpty() && showErrors)
        Notice::warn(tr(u8"MIDI入力"), tr(u8"MIDIキーボードを開けませんでした。デバイスの接続を確認してください。"));
    // R ボタンとステップ入力は、つながっている間だけ出す
    trackHeaderPanel.setMidiInputAvailable(connected);
    pianoRolls.forEach([connected](PianoRollEditor& editor, MidiClip&) { editor.setMidiInputAvailable(connected); });
    updateLiveMidiTarget();
}
