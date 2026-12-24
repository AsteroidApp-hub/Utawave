// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "AudioEngine.h"

// トラックの設定のうち、エンジンが 1 つだけ持つもの (声の返しとメトロノーム) を、今のトラックに合わせる。
// トラックの追加・変更・削除や、曲を開いた後に呼ぶ
namespace TrackSettingsSync
{
    // 声の返し: 入力モニター中の先頭のトラックの INS・左右・音量で返す
    void inputMonitor(AudioEngine&, const TrackManager&, bool throughInserts);
    // メトロノーム: CLICK トラックの設定で鳴らす。無ければ触らず false (ツールバーの CLICK ボタンだけで鳴らせる)
    bool click(AudioEngine&, const TrackManager&);
}
