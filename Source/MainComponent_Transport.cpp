// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 再生 / 停止 / 位置の移動と、画面の定期更新 (20Hz のタイマーと、画面の更新ごとの再生バー)

#include "MainComponent.h"
#include "VST/PluginChain.h"

// ── 再生と停止 ──────────────────────────────────────────────────────

void MainComponent::togglePlay()
{
    if (isPlaying) { stopTransport(); return; }

    isPlaying    = true;
    playStartPos = audioEngine.getCurrentPositionSeconds();
    audioEngine.preparePlayback(trackManager);
    audioEngine.play();
    // 遡及録音: 録音するトラックがあれば、再生中の声も裏で録っておく
    if (appSettings.retrospectiveEnabled && !isRecording && !recordingMgr.hasRetrospective())
        recordingMgr.startRetrospectiveOnArmedTrack(playStartPos);
    toolbar.setPlaying(true);
}

void MainComponent::stopTransport()
{
    if (isRecording) stopRecording();
    if (recordingMgr.hasRetrospective())
        recordingMgr.stopRetrospective(false, audioEngine.getCurrentPositionSeconds());   // 確定されなかったので捨てる
    haltPlayback();
    toolbar.setRecording(false);

    if (appSettings.returnToStartOnStop)
    {
        audioEngine.setPosition(playStartPos);
        showPlayhead(playStartPos);
    }
    else propagatePlayheadToPianoRolls(audioEngine.getCurrentPositionSeconds());
}

void MainComponent::haltPlayback()
{
    isPlaying = false;
    audioEngine.stop();
    toolbar.setPlaying(false);
}

void MainComponent::rewindToStart()
{
    stopTransport();
    audioEngine.rewind();
    playStartPos = 0.0;   // 次に止めた時、前の位置へ戻さない
    showPlayhead(0.0);
}

// 録音中は動かさない。録音の長さは「止めた位置 − 始めた位置」で決まるので、途中で飛ぶとテイクがずれる
void MainComponent::seekTo(double seconds)
{
    if (isRecording) return;
    const double t = juce::jmax(0.0, seconds);
    audioEngine.setPosition(t);
    restartRetrospectiveAt(t);
    playStartPos = t;
    showPlayhead(t);
}

// 止まっている時の位置を、すべての画面にそろえて出す
void MainComponent::showPlayhead(double seconds)
{
    playPosition = seconds;
    showTime(seconds);
    timelineView.setPlayheadPosition(seconds);
    propagatePlayheadToPianoRolls(seconds);
}

void MainComponent::showTime(double seconds)
{
    int bar, beat;
    appSettings.barAndBeatAtTime(seconds, bar, beat);
    toolbar.setTimePosition(seconds, bar, beat);
}

// 遡及録音のファイルは「始めた位置から途切れず再生した音」として置くので、位置が飛んだら録り直す
void MainComponent::restartRetrospectiveAt(double t)
{
    if (isRecording || !recordingMgr.hasRetrospective()) return;
    recordingMgr.stopRetrospective(false, t);
    if (isPlaying && appSettings.retrospectiveEnabled) recordingMgr.startRetrospectiveOnArmedTrack(t);
}

// ── 20Hz の定期更新 ─────────────────────────────────────────────────
// 選択・Undo・曲の切り替えなど、変わるきっかけが多いものは 1 つずつ拾わず、ここで今の状態に合わせる

void MainComponent::timerCallback()
{
    updateLiveMidiTarget();
    followEdits();
    checkAudioHealth();
    reportPluginTroubles();
    toolbar.setPauseStyle(!appSettings.returnToStartOnStop);   // 止めた位置にとどまる設定なら、再生ボタンを一時停止の絵にする
    if (++srStatusTick >= 20)   // 1 秒ごと
    {
        srStatusTick = 0;
        updateSampleRateStatus();
    }
    appTrackCaptures.sync(trackManager, audioEngine);
    followAra();
    showLevels();
    if (isPlaying) followPlayback();
    else           propagatePlayheadToPianoRolls(audioEngine.getCurrentPositionSeconds());
    if (isRecording) timelineView.repaintRecordingArea();   // 全体を描き直すとちらつく
}

void MainComponent::followEdits()
{
    forEachPianoRoll([this](PianoRollEditor& editor, MidiClip&) { editor.setTiming(appSettings); });

    if (isPlaying) audioEngine.refreshGainEnvelopes();
    if (std::exchange(midiEditedSincePlay, false)) audioEngine.invalidatePlayback();

    // プラグインのつまみを動かしたら「未保存の変更あり」にする
    bool turned = audioEngine.getMasterChain().consumeUserEdits();
    for (auto* t : trackManager.getTracks()) turned = t->getPluginChain().consumeUserEdits() || turned;
    if (turned) markProjectDirty();
}

// 書き出しの間は、書き出しのスレッドが ARA を使っているので触らない
void MainComponent::followAra()
{
    if (exportInProgress) return;
    syncAraNow();
    if (++araAnalysisTick % 4 == 0) timelineView.setAraAnalysing(araHost.getAnalysingFiles());   // 「解析中 n%」
}

// 何も鳴らさず何も入れていない間は、メーターの計算を省く。
// すぐには省かず、針が落ち切る 3 秒の間は続けて、最後に 0 まで落とす (途中で省くと点いたままになる)
void MainComponent::showLevels()
{
    const auto tracks = trackManager.getTracks();
    const bool active = isPlaying || isRecording
                     || audioEngine.getLiveMidiTargetTrack() >= 0 || audioEngine.hasAppCaptureVoices()
                     || std::any_of(tracks.begin(), tracks.end(), [](const Track* t) { return t->isRecArmed() || t->isInputMonitor(); });
    idleMeterTicks = active ? 0 : idleMeterTicks + 1;
    constexpr int kFallTicks = 60;
    if (idleMeterTicks > kFallTicks) return;

    const bool out  = idleMeterTicks == kFallTicks;
    const auto shown = [out](float db) { return out ? -96.0f : db; };
    masterPanel.setLevels(shown(audioEngine.getPeakL()), shown(audioEngine.getPeakR()), shown(audioEngine.getVUL()), shown(audioEngine.getVUR()),
                          audioEngine.getPeakHoldL(), audioEngine.getPeakHoldR());
    trackHeaderPanel.updateInputLevels([this, shown](int ch) { return shown(audioEngine.getInputPeak(ch)); },
                                       [this, shown](int ch) { return shown(audioEngine.getInputVU(ch)); });
}

// 再生中の数字の表示と、ループの折り返し。再生バーは onVBlank が動かす
void MainComponent::followPlayback()
{
    playPosition = audioEngine.getCurrentPositionSeconds();
    showTime(playPosition);
    statusBar.setDuration(playPosition);

    if (isRecording && recordingMgr.followLoop())   // 1 周ごとにテイクを 1 つ置く
    {
        trackHeaderPanel.refreshRecArmedTracks();
        timelineView.refresh();
    }
    if (const int wraps = audioEngine.getLoopWrapCount(); wraps != lastLoopWrapCount)
    {
        lastLoopWrapCount = wraps;
        timelineView.repaint();
        restartRetrospectiveAt(playPosition);
    }
}

// ── 再生バー ────────────────────────────────────────────────────────

// 画面が更新されるたびに呼ばれる。timestampSec は、次に画面へ出る時刻
void MainComponent::onVBlank(double timestampSec)
{
    if (!isPlaying)
    {
        updatePlayheadScrub(timestampSec);
        playheadSmoother.reset();
        return;
    }
    scrubDir = 0;

    // 機器の遅れとプラグインの先読みの分だけ遅れて聞こえるので、その分手前に出す
    double heardLater = 0.0;
    if (auto* device = audioEngine.getDeviceManager().getCurrentAudioDevice())
        if (const double sr = device->getCurrentSampleRate(); sr > 0.0)
            heardLater = (device->getOutputLatencyInSamples() + device->getCurrentBufferSizeSamples()) / sr + audioEngine.getPlaybackLatencySecs();

    const double heard = playheadSmoother.advance(timestampSec, audioEngine.getCurrentPositionSeconds(), heardLater,
                                                  { loopActive, loopStartSecs, loopEndSecs });
    timelineView.setPlayheadPosition(heard);
    propagatePlayheadToPianoRolls(heard);
    if (isRecording) timelineView.repaintLiveLeadingEdge();   // 録音中の波形の先も、再生バーと一緒に滑らかに伸ばす
}

// 再生バーを動かすキー (; / テンキー + で進む、- / テンキー - で戻る)。動かさない時は 0
int MainComponent::scrubKeyDirection() const
{
    using Key = juce::KeyPress;
    // キーの状態はアプリの外の分まで見えるので、メイン画面で文字を入力していない時だけにする
    if (!juce::Process::isForegroundProcess()) return 0;
    if (dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr) return 0;
    if (auto* peer = getPeer(); peer == nullptr || !peer->isFocused()) return 0;
    if (const auto mods = juce::ModifierKeys::getCurrentModifiersRealtime(); mods.isCommandDown() || mods.isAltDown() || mods.isCtrlDown()) return 0;

    const bool forward = Key::isKeyCurrentlyDown(';') || Key::isKeyCurrentlyDown(Key::numberPadAdd);
    const bool back    = Key::isKeyCurrentlyDown('-') || Key::isKeyCurrentlyDown(Key::numberPadSubtract);
    return (int) forward - (int) back;
}

// 止まっている間、キーを押し続けると一定の速さで動かす。OS のキーの繰り返しに頼らないので滑らか
void MainComponent::updatePlayheadScrub(double timestampSec)
{
    constexpr double secondsPerSecond = 3.0;
    const int dir = scrubKeyDirection();
    if (dir != 0 && dir == scrubDir)   // 押し始めた時と向きを変えた時は、時刻を控えるだけ
        seekTo(audioEngine.getCurrentPositionSeconds() + dir * secondsPerSecond * juce::jlimit(0.0, 0.05, timestampSec - lastScrubWallSec));
    scrubDir         = dir;
    lastScrubWallSec = timestampSec;
}

// ── ループ (ルーラーの範囲) ─────────────────────────────────────────

// 録音中は変えない: 録音の長さ (止めた位置 − 始めた位置) と、ループ録音をテイクに分ける計算は、
// 録音を始めた時の範囲のまま再生が進むことを前提にしている
void MainComponent::setLoop(double start, double end, bool active)
{
    if (! isRecording)
    {
        const bool changed = start != loopStartSecs || end != loopEndSecs || active != loopActive;
        loopStartSecs = start; loopEndSecs = end; loopActive = active;
        timelineView.setRulerRange(start, end, active);
        audioEngine.setLoopRange(start, end, active);
        if (changed) markProjectDirty();
    }
    toolbar.setLoopActive(loopActive);   // LOOP ボタンは押した時に自分で切り替わるので、変えなかった時は戻す
}

void MainComponent::setLooping(bool on)
{
    setLoop(loopStartSecs, loopEndSecs, on && loopEndSecs > loopStartSecs + 0.001);
}
