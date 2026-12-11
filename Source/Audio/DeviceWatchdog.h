// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <juce_core/juce_core.h>

/**
    再生・録音中にオーディオ機器が外れた / 止まった / 別の機器へ切り替わったことの検出。
    20Hz のタイマーから tick() を呼ぶ (機器に依存しない判定だけ・テスト可能)。
*/
class DeviceWatchdog
{
public:
    enum class Event { none, lost, changed };

    struct Input
    {
        bool active { false };         // 再生中または録音中
        bool recording { false };
        bool settingsOpen { false };   // 設定画面で機器を選び直している最中 (録音中以外は見ない)
        bool hasDevice { false };
        juce::String deviceId;         // 種類 + 名前 + サンプリングレート
        juce::uint32 callbackCount { 0 };
    };

    static constexpr int kStallTicks = 40;   // 2 秒 (機器の再起動による一瞬の停止は拾わない)

    Event tick(const Input& in)
    {
        if (! in.active || (in.settingsOpen && ! in.recording))
        {
            started = false;
            return Event::none;
        }

        // 監視の開始時と録音の開始時に、その時点の機器を基準にする
        if (! started || (in.recording && ! wasRecording))
        {
            started = true;
            stalled = 0;
            baseId = in.hasDevice ? in.deviceId : juce::String();
            lastCount = in.callbackCount;
            wasRecording = in.recording;
            return Event::none;
        }
        wasRecording = in.recording;

        if (in.hasDevice && in.deviceId != baseId)
        {
            if (in.recording && baseId.isNotEmpty())
            {
                started = false;
                return Event::changed;   // 別の機器の音が同じテイクに混ざるのを防ぐ
            }
            baseId = in.deviceId;
        }

        stalled = (! in.hasDevice || in.callbackCount == lastCount) ? stalled + 1 : 0;
        lastCount = in.callbackCount;
        if (stalled < kStallTicks) return Event::none;
        started = false;
        return Event::lost;
    }

private:
    bool started { false }, wasRecording { false };
    int stalled { 0 };
    juce::uint32 lastCount { 0 };
    juce::String baseId;
};
