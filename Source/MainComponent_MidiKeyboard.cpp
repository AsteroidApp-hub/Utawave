// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// MIDI キーボード: つなぐ / 弾いた音をトラックの音源で鳴らす / ピアノロールのステップ入力へ渡す
// (録音は MainComponent_Recording.cpp)

#include "MainComponent.h"
#include "UI/Notice.h"

// ── つなぐ ──────────────────────────────────────────────────────────

// 起動した時・設定を変えた時・機器を抜き差しした時。機器は名前で探す (つなぎ直すと識別子が変わることがある)
void MainComponent::applyMidiInputFromPrefs(bool showErrors)
{
    if (midiKeyboardInput != nullptr)
    {
        midiKeyboardInput.reset();
        for (int ch = 1; ch <= 16; ++ch) audioEngine.pushLiveMidi(juce::MidiMessage::allNotesOff(ch));   // 離した知らせはもう来ない
    }
    if (appPrefs.midiInputEnabled && appPrefs.midiInputDevice.isNotEmpty())
    {
        for (const auto& d : juce::MidiInput::getAvailableDevices())
            if (d.name == appPrefs.midiInputDevice)
            {
                midiKeyboardInput = juce::MidiInput::openDevice(d.identifier, &midiKeyboardCallback);
                break;
            }
        if (midiKeyboardInput != nullptr) midiKeyboardInput->start();
        else if (showErrors)              Notice::warn(tr(u8"MIDI入力"), tr(u8"MIDIキーボードを開けませんでした。デバイスの接続を確認してください。"));
    }
    // R ボタンとステップ入力は、つながっている間だけ出す
    const bool connected = midiKeyboardInput != nullptr;
    trackHeaderPanel.setMidiInputAvailable(connected);
    forEachPianoRoll([connected](PianoRollEditor& editor, MidiClip&) { editor.setMidiInputAvailable(connected); });
    updateLiveMidiTarget();
}

// 使っているキーボードがつながったままなら、開き直さない (その間に離した鍵の知らせが届かず、鳴ったままになる)
void MainComponent::midiDevicesChanged()
{
    if (!appPrefs.midiInputEnabled) return;
    if (midiKeyboardInput != nullptr)
        for (const auto& d : juce::MidiInput::getAvailableDevices())
            if (d.identifier == midiKeyboardInput->getIdentifier()) return;
    applyMidiInputFromPrefs(/*showErrors*/ false);
}

// ── 鳴らすトラック ──────────────────────────────────────────────────

// ステップ入力中のピアノロールのトラック → 録音中 / R の点いたトラック → 選んでいるトラック → 最初の MIDI トラック
Track* MainComponent::trackForKeyboard(PianoRollEditor*& stepInput)
{
    stepInput = nullptr;
    Track* found = nullptr;
    forEachPianoRoll([&](PianoRollEditor& editor, MidiClip& clip)
    {
        if (stepInput != nullptr || !editor.isStepInputActive()) return;
        stepInput = &editor;
        found     = trackManager.trackOf(&clip);
    });
    if (found != nullptr) return found;

    // 録音中は、録り始めた時に決めたトラック (途中で R を変えても、録る先は変わらない)
    if (midiCaptureActive.load())
        for (auto* t : midiCaptureTracks)
            if (trackStillExists(t)) return t;

    Track* first = nullptr;
    for (auto* t : trackManager.getTracks())
    {
        if (!t->isMidiTrack()) continue;
        if (t->isRecArmed()) return t;
        if (first == nullptr) first = t;
    }
    auto* selected = selectedTrack();
    return selected != nullptr && selected->isMidiTrack() ? selected : first;
}

// 20Hz の定期処理から呼ぶ
void MainComponent::updateLiveMidiTarget()
{
    PianoRollEditor* stepInput = nullptr;
    auto* track = trackForKeyboard(stepInput);
    stepInputWanted.store(stepInput != nullptr);
    const int index = midiKeyboardInput != nullptr && track != nullptr ? trackManager.indexOf(track) : -1;
    audioEngine.setLiveMidiTargetTrack(index);
    // 止まっている間に足したトラックは、まだ音源が用意されていない (用意済みなら何もしない)。
    // 書き出しなどの間は触らない (同じプラグインを、2 つのスレッドから使うことになる)
    if (index >= 0 && !isModalTaskBusy()) audioEngine.ensureLiveMidiTargetPrepared(trackManager, index);
}

// ── 弾いた音 (MIDI のスレッド) ──────────────────────────────────────

void MainComponent::MidiKeyboardCallback::handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage& m)
{
    if (owner == nullptr || m.isActiveSense() || m.isMidiClock() || m.isMidiStart() || m.isMidiStop() || m.isMidiContinue()) return;
    owner->audioEngine.pushLiveMidi(m);
    owner->captureMidi(m);
    if (!m.isNoteOnOrOff() || !owner->stepInputWanted.load()) return;
    juce::MessageManager::callAsync([safe = ownerSafe, m] { if (safe != nullptr) safe->dispatchStepInputNote(m); });
}

// 録音中なら、弾いた時に聞こえていた位置を付けて控える (エンジンは、聞こえている所より先を作っている)
void MainComponent::captureMidi(const juce::MidiMessage& m)
{
    if (!midiCaptureActive.load()) return;
    const double heard = audioEngine.getCurrentPositionSeconds() - audioEngine.getOutputLatencySecs() - audioEngine.getPlaybackLatencySecs();
    const juce::ScopedLock sl(midiCaptureLock);
    constexpr size_t kMost = 200000;
    if (capturedMidi.size() < kMost) capturedMidi.push_back(m.withTimeStamp(heard));
}

// ── ステップ入力 ────────────────────────────────────────────────────

void MainComponent::dispatchStepInputNote(const juce::MidiMessage& m)
{
    // 書き出しなどの間は、読んでいるクリップを書き換えない。離した知らせは通す (押したままと数えて、先へ進まなくなる)
    if (m.isNoteOn() && isModalTaskBusy()) return;
    PianoRollEditor* editor = nullptr;
    trackForKeyboard(editor);
    if (editor != nullptr) editor->handleStepInputMidi(m.getNoteNumber(), m.getFloatVelocity(), m.isNoteOn());
}
