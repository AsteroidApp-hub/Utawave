// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "Transport.h"
#include "AudioEngine.h"
#include "../AppSettings.h"

// ── 再生 ────────────────────────────────────────────────────────────

void Transport::start()
{
    startedAt = engine.getCurrentPositionSeconds();
    engine.preparePlayback(tracks);
    roll();
    onStarted(startedAt);
}

void Transport::startFrom(double playFrom, double returnTo)
{
    startedAt = returnTo;
    engine.setPosition(playFrom);
    engine.preparePlayback(tracks);
}

void Transport::roll()
{
    playing = true;
    engine.play();
    onStateChanged();
}

void Transport::stop()
{
    onStopping();
    halt();
    if (settings.returnToStartOnStop)
    {
        engine.setPosition(startedAt);
        position = startedAt;
        onMoved(startedAt);
    }
}

void Transport::halt()
{
    playing = false;
    engine.stop();
    onStateChanged();
}

void Transport::rewind()
{
    stop();
    engine.rewind();
    position = startedAt = 0.0;   // 次に止めた時、前の位置へ戻さない
    onMoved(0.0);
}

void Transport::seek(double seconds)
{
    if (recording) return;
    position = startedAt = juce::jmax(0.0, seconds);
    engine.setPosition(position);
    onJumped(position);
    onMoved(position);
}

void Transport::loaded()
{
    engine.setPosition(position);
    startedAt = position;
    engine.setLoopRange(loop.start, loop.end, loop.active);
}

void Transport::fillIn(ProjectManager::State& state)
{
    state.playheadSecs  = &position;
    state.loopStartSecs = &loop.start;
    state.loopEndSecs   = &loop.end;
    state.loopActive    = &loop.active;
}

// ── ループ ──────────────────────────────────────────────────────────

void Transport::setLoop(double start, double end, bool active)
{
    const bool changed = ! recording && (start != loop.start || end != loop.end || active != loop.active);
    if (! recording)
    {
        loop = { start, end, active };
        engine.setLoopRange(start, end, active);
    }
    onLoopSet();
    if (changed) onLoopEdited();
}

void Transport::resetLoopCount()
{
    engine.resetLoopWrapCount();
    seenWraps = 0;
}

// ── 定期処理 ────────────────────────────────────────────────────────

bool Transport::follow()
{
    position = engine.getCurrentPositionSeconds();
    const int wraps = engine.getLoopWrapCount();
    return std::exchange(seenWraps, wraps) != wraps;
}

// 機器の遅れとプラグインの先読みの分だけ、鳴らしてから聞こえるまでに時間がかかる
double Transport::heardLater() const
{
    if (auto* device = engine.getDeviceManager().getCurrentAudioDevice())
        if (const double rate = device->getCurrentSampleRate(); rate > 0.0)
            return (device->getOutputLatencyInSamples() + device->getCurrentBufferSizeSamples()) / rate + engine.getLatency().getPlaybackSecs();
    return 0.0;
}

void Transport::frame(double timestamp, const std::function<int()>& scrub)
{
    if (! playing)
    {
        scrubWhileHeld(timestamp, scrub());
        smoother.reset();
        return;
    }
    scrubbing = 0;
    onHeard(smoother.advance(timestamp, engine.getCurrentPositionSeconds(), heardLater(), { loop.active, loop.start, loop.end }));
}

// 止まっている間、キーを押し続けると一定の速さで動かす。OS のキーの繰り返しに頼らないので滑らか
void Transport::scrubWhileHeld(double timestamp, int direction)
{
    constexpr double secondsPerSecond = 3.0;
    if (direction != 0 && direction == scrubbing)   // 押し始めた時と向きを変えた時は、時刻を控えるだけ
        seek(engine.getCurrentPositionSeconds() + direction * secondsPerSecond * juce::jlimit(0.0, 0.05, timestamp - lastScrubAt));
    scrubbing   = direction;
    lastScrubAt = timestamp;
}
