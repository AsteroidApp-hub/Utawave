// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "MidiKeyboard.h"
#include "../Audio/AudioEngine.h"

bool MidiKeyboard::open(const juce::String& deviceName)
{
    if (input != nullptr)
    {
        input.reset();
        for (int ch = 1; ch <= 16; ++ch) engine.getLiveMidi().push(juce::MidiMessage::allNotesOff(ch));   // 離した知らせはもう来ない
    }
    if (deviceName.isNotEmpty())
        for (const auto& d : juce::MidiInput::getAvailableDevices())
            if (d.name == deviceName)
            {
                input = juce::MidiInput::openDevice(d.identifier, this);
                break;
            }
    if (input != nullptr) input->start();
    return input != nullptr;
}

bool MidiKeyboard::isStillPluggedIn() const
{
    if (input == nullptr) return false;
    const auto devices = juce::MidiInput::getAvailableDevices();
    return std::any_of(devices.begin(), devices.end(), [this](const auto& d) { return d.identifier == input->getIdentifier(); });
}

void MidiKeyboard::watchDevices(std::function<void()> onChanged)
{
    deviceList = juce::MidiDeviceListConnection::make(std::move(onChanged));
}

void MidiKeyboard::shutDown()
{
    deviceList = juce::MidiDeviceListConnection();
    input.reset();
}

// ── 弾いた音 (MIDI のスレッド) ──────────────────────────────────────

void MidiKeyboard::handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage& m)
{
    if (m.isActiveSense() || m.isMidiClock() || m.isMidiStart() || m.isMidiStop() || m.isMidiContinue()) return;
    engine.getLiveMidi().push(m);
    capture(m);
    if (! m.isNoteOnOrOff() || ! stepInput.load()) return;
    juce::MessageManager::callAsync([weak = std::weak_ptr<MidiKeyboard*>(self), m]
    {
        const auto alive = weak.lock();   // 消すのも画面のスレッドなので、呼んでいる間に消えることは無い
        if (alive != nullptr && (*alive)->onStepInput) (*alive)->onStepInput(m);
    });
}

// 弾いた時に聞こえていた位置を付けて控える (エンジンは、聞こえている所より先を作っている)
void MidiKeyboard::capture(const juce::MidiMessage& m)
{
    if (! recording.load()) return;
    const double heard = engine.getCurrentPositionSeconds() - engine.getLatency().getOutputSecs() - engine.getLatency().getPlaybackSecs();
    const juce::ScopedLock sl(lock);
    constexpr size_t kMost = 200000;
    if (recorded.size() < kMost) recorded.push_back(m.withTimeStamp(heard));
}

void MidiKeyboard::startRecording()
{
    {
        const juce::ScopedLock sl(lock);
        recorded.clear();
    }
    recording.store(true);
}

std::vector<juce::MidiMessage> MidiKeyboard::stopRecording()
{
    recording.store(false);
    const juce::ScopedLock sl(lock);
    return std::exchange(recorded, {});
}
