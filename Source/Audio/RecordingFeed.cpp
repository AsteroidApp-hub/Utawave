// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "RecordingFeed.h"
#include "LevelMeter.h"

// ── 画面から ─────────────────────────────────────────────────────────

void RecordingFeed::setTargets(std::vector<Target> targets)
{
    auto next = std::make_shared<Config>(*config.get());   // 遡及録音はそのまま
    next->targets = std::move(targets);
    if (! next->targets.empty()) firstWrite.store(-1.0);
    config.publishAndWait(std::move(next));
}

void RecordingFeed::setRetrospective(const Target& t)
{
    auto next = std::make_shared<Config>(*config.get());
    next->retro = t;
    if (t.writer != nullptr) retroFirstWrite.store(-1.0);
    config.publishAndWait(std::move(next));
}

void RecordingFeed::setRetrospectiveLiveBuffer(LiveRecordingBuffer* live)
{
    auto next = std::make_shared<Config>(*config.get());
    next->retro.liveBuffer = live;
    config.publish(std::move(next));   // ファイルは閉じないので、待たなくてよい
}

void RecordingFeed::setActive(bool on, double startSecs, double writeFromSecs)
{
    if (! on) active.store(false);
    startAt.store(startSecs);
    writeFrom.store(writeFromSecs >= 0.0 ? writeFromSecs : startSecs);
    if (! on) return;
    samples.store(0);
    peak.store(0.0f);
    active.store(true);   // 最後に立てる。先に立てると、前の録音の位置で 1 ブロック動く
}

// ── 音のスレッドから ─────────────────────────────────────────────────

// 録る入力を選ぶ。ステレオで録る時は必ず 2 ch 分を渡す。入力が 1 ch しか無ければ左を複製する
// (1 ch 分しか渡さないと、書き込み側が範囲外を読んで落ちる)
std::array<const float*, 2> RecordingFeed::channelsFor(const Target& t, const float* const* in, int numIn)
{
    int l = juce::jlimit(0, numIn - 1, t.inputCh);
    if (in[l] == nullptr) l = 0;
    int r = l;
    if (t.stereo && numIn >= 2)
    {
        r = juce::jlimit(0, numIn - 1, t.inputCh + 1);
        if (in[r] == nullptr) r = l;
    }
    return { in[l], in[r] };
}

void RecordingFeed::write(const Config& to, const float* const* in, int numIn, int numSamples, double posSecs, int loopWraps)
{
    if (numIn <= 0) return;

    if (! to.targets.empty() && posSecs >= writeFrom.load() - 1e-6)
    {
        if (firstWrite.load(std::memory_order_relaxed) < 0.0)
        {
            wrapsAtFirstWrite.store(loopWraps);
            firstWrite.store(posSecs);
        }
        for (auto& t : to.targets)
        {
            if (t.writer == nullptr) continue;
            const auto channels = channelsFor(t, in, numIn);
            if (! t.writer->write(channels.data(), numSamples)) dropped.fetch_add(1);
            if (t.liveBuffer != nullptr) t.liveBuffer->pushSamples(channels[0], numSamples);

            // 音が来ているかだけを見る。来たと分かれば以降は測らない
            if (const float known = peak.load(std::memory_order_relaxed); known < 1.0e-3f)
                if (const float now = LevelMeter::peakOf(channels[0], numSamples); now > known)
                    peak.store(now, std::memory_order_relaxed);
        }
        samples.fetch_add(numSamples);
    }

    if (to.retro.writer == nullptr) return;
    if (retroFirstWrite.load(std::memory_order_relaxed) < 0.0) retroFirstWrite.store(posSecs);
    const auto channels = channelsFor(to.retro, in, numIn);
    if (! to.retro.writer->write(channels.data(), numSamples)) retroDropped.fetch_add(1);
    if (to.retro.liveBuffer != nullptr) to.retro.liveBuffer->pushSamples(channels[0], numSamples);
}

void RecordingFeed::loopWrapped(const Config& to, double loopStart)
{
    for (auto& t : to.targets)
        if (t.liveBuffer != nullptr) t.liveBuffer->reset();   // 録音中の波形は周回ごとに描き直す

    // ループの途中から録音を始めた時も、2 周目からは先頭から録る。書き込みの開始位置を戻さないと、
    // 毎周「先頭〜録音を始めた位置」が欠けて、テイクの切り出しがずれていく
    if (! active.load()) return;
    if (startAt.load()   > loopStart) startAt.store(loopStart);
    if (writeFrom.load() > loopStart) writeFrom.store(loopStart);
}
