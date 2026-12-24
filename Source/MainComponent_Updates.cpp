// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 定期処理。選択・Undo・曲の切り替えなど、変わるきっかけが多いものは 1 つずつ拾わず、ここで今の状態に合わせる

#include "MainComponent.h"
#include "Audio/SampleRateCheck.h"
#include "VST/PluginChain.h"

// 20Hz。再生バーは transport.frame (画面の更新ごと) が動かす
void MainComponent::timerCallback()
{
    updateLiveMidiTarget();
    followEdits();
    recording.watchDevice();
    if (! isModalTaskBusy() && ! transport.isRecording()   // 書き出しのスレッドが使っている間は、終わってから
        && restorer.reportTroubles([this] { return araHost.takeFailedPlugins(); }))
        audioEngine.invalidatePlayback();   // 止めた分の遅れを除いて、遅れの補正を作り直す
    toolbar.setPauseStyle(! appSettings.returnToStartOnStop);   // 止めた位置にとどまる設定なら、再生ボタンを一時停止の絵にする
    if (++secondTick >= 20)
    {
        secondTick = 0;
        const double rate = sampleRate.getDeviceRate();
        statusBar.setSampleRates(rate, sampleRate.getMismatchedRates(rate));
    }
    appTrackCaptures.sync(trackManager, audioEngine);
    followAra();
    showLevels();
    if (transport.isPlaying()) followPlayback();
    else                       pianoRolls.showPlayhead(audioEngine.getCurrentPositionSeconds());
    if (transport.isRecording()) timelineView.repaintRecordingArea();   // 全体を描き直すとちらつく
}

void MainComponent::followEdits()
{
    pianoRolls.forEach([this](PianoRollEditor& editor, MidiClip&) { editor.setTiming(appSettings); });

    if (transport.isPlaying()) audioEngine.refreshGainEnvelopes();
    if (std::exchange(pianoRollEditedSincePlay, false)) audioEngine.invalidatePlayback();

    // プラグインのつまみを動かしたら「未保存の変更あり」にする
    bool turned = audioEngine.getMasterChain().consumeUserEdits();
    for (auto* t : trackManager.getTracks()) turned = t->getPluginChain().consumeUserEdits() || turned;
    if (turned) markProjectDirty();
}

// 再生中の数字の表示と、ループの折り返し
void MainComponent::followPlayback()
{
    const bool wrapped = transport.follow();
    showTime(transport.getPosition());
    if (recording.followLoop())
    {
        trackHeaderPanel.refreshRecArmedTracks();
        timelineView.refresh();
    }
    if (! wrapped) return;
    timelineView.repaint();
    recording.playheadJumped(transport.getPosition());
}

// 何も鳴らさず何も入れていない間は、メーターの計算を省く。
// すぐには省かず、針が落ち切る 3 秒の間は続けて、最後に 0 まで落とす (途中で省くと点いたままになる)
void MainComponent::showLevels()
{
    const auto tracks = trackManager.getTracks();
    const bool active = transport.isRunning()
                     || audioEngine.getLiveMidi().getTarget() >= 0 || ! audioEngine.getAppAudio().isEmpty()
                     || std::any_of(tracks.begin(), tracks.end(), [](const Track* t) { return t->isRecArmed() || t->isInputMonitor(); });
    idleMeterTicks = active ? 0 : idleMeterTicks + 1;
    constexpr int kFallTicks = 60;
    if (idleMeterTicks > kFallTicks) return;

    const bool out   = idleMeterTicks == kFallTicks;
    const auto shown = [out](float db) { return out ? -96.0f : db; };
    masterPanel.setLevels(shown(audioEngine.getMeters().getPeakL()), shown(audioEngine.getMeters().getPeakR()), shown(audioEngine.getMeters().getVUL()), shown(audioEngine.getMeters().getVUR()),
                          audioEngine.getMeters().getPeakHoldL(), audioEngine.getMeters().getPeakHoldR());
    trackHeaderPanel.updateInputLevels([this, shown](int ch) { return shown(audioEngine.getMeters().getInputPeak(ch)); },
                                       [this, shown](int ch) { return shown(audioEngine.getMeters().getInputVU(ch)); });
}

// 再生バーを動かすキー (; / テンキー + で進む、- / テンキー - で戻る)。動かさない時は 0
int MainComponent::scrubKeyDirection() const
{
    using Key = juce::KeyPress;
    // キーの状態はアプリの外の分まで見えるので、メイン画面で文字を入力していない時だけにする
    if (! juce::Process::isForegroundProcess()) return 0;
    if (dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr) return 0;
    if (auto* peer = getPeer(); peer == nullptr || ! peer->isFocused()) return 0;
    if (const auto mods = juce::ModifierKeys::getCurrentModifiersRealtime(); mods.isCommandDown() || mods.isAltDown() || mods.isCtrlDown()) return 0;

    const bool forward = Key::isKeyCurrentlyDown(';') || Key::isKeyCurrentlyDown(Key::numberPadAdd);
    const bool back    = Key::isKeyCurrentlyDown('-') || Key::isKeyCurrentlyDown(Key::numberPadSubtract);
    return (int) forward - (int) back;
}

// ── MIDI キーボードで弾いた音 ───────────────────────────────────────

// ステップ入力中のピアノロールのトラック → 録っているトラック → R の点いたトラック → 選んでいるトラック → 最初の MIDI トラック
Track* MainComponent::trackForKeyboard()
{
    MidiClip* clip = nullptr;
    if (pianoRolls.findStepInput(&clip) != nullptr)
        if (auto* t = trackManager.trackOf(clip)) return t;
    if (auto* t = recording.getMidiTarget()) return t;

    Track* first = nullptr;
    for (auto* t : trackManager.getTracks())
    {
        if (! t->isMidiTrack()) continue;
        if (t->isRecArmed()) return t;
        if (first == nullptr) first = t;
    }
    auto* selected = selectedTrack();
    return selected != nullptr && selected->isMidiTrack() ? selected : first;
}

void MainComponent::updateLiveMidiTarget()
{
    midiKeyboard.setStepInputWanted(pianoRolls.findStepInput() != nullptr);
    const int index = midiKeyboard.isConnected() ? trackManager.indexOf(trackForKeyboard()) : -1;
    audioEngine.getLiveMidi().setTarget(index);
    // 止まっている間に足したトラックは、まだ音源が用意されていない (用意済みなら何もしない)。
    // 書き出しなどの間は触らない (同じプラグインを、2 つのスレッドから使うことになる)
    if (index >= 0 && ! isModalTaskBusy()) audioEngine.ensureLiveMidiTargetPrepared(trackManager, index);
}

void MainComponent::playStepInput(const juce::MidiMessage& m)
{
    // 書き出しなどの間は、読んでいるクリップを書き換えない。離した知らせは通す (押したままと数えて、先へ進まなくなる)
    if (m.isNoteOn() && isModalTaskBusy()) return;
    if (auto* editor = pianoRolls.findStepInput()) editor->handleStepInputMidi(m.getNoteNumber(), m.getFloatVelocity(), m.isNoteOn());
}

// ── Melodyne など (ARA) ─────────────────────────────────────────────

// 書き出しの間は、書き出しのスレッドが ARA を使っているので触らない
void MainComponent::followAra()
{
    if (isModalTaskBusy()) return;
    syncAra();
    if (++araTick % 4 == 0) timelineView.setAraAnalysing(araHost.getAnalysingFiles());   // 「解析中 n%」
}

bool MainComponent::syncAra()
{
    if (! araHost.sync(appSettings, audioEngine.getSampleRate(), audioEngine.getBufferSize())) return false;
    // 止まっていてもすぐ作り直す (止まっている間も、プラグインへ位置を伝えるため)
    audioEngine.invalidatePlayback();
    if (! transport.isRunning()) audioEngine.preparePlayback(trackManager);
    return true;
}

// ARA で編集した音を、ファイルに書き出す (クリップのキー変更など。失敗したら空)
juce::File MainComponent::renderAraClip(Track* track, AudioClip* clip, juce::String& error)
{
    syncAra();
    const auto out = folders.audio().getNonexistentChildFile(clip->getFile().getFileNameWithoutExtension() + "_ara", ".wav", false);
    juce::MouseCursor::showWaitCursor();
    const bool ok = araHost.renderClipToFile(track, clip, out, audioEngine.getSampleRate(), audioEngine.getBufferSize(), error);
    juce::MouseCursor::hideWaitCursor();
    return ok ? out : juce::File();
}
