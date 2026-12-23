// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../Localisation.h"

// 時間のかかるファイル処理に渡す、進み具合の知らせ先と、終わらなかった理由の置き場所
struct FileJob
{
    // report: 0〜1。false を返すと中断する (無くてもよい)
    explicit FileJob(std::function<bool(double)> report = {}) : progress(std::move(report)) {}

    juce::String error;                  // 失敗した理由 (そのまま画面に出す)
    bool         cancelled { false };

    // 次の処理の 0〜1 を、全体の from〜to として知らせる
    void setPart(double from, double to) { partFrom = from; partTo = to; }

    // 進み具合を知らせる。中断するなら false
    bool step(double p)
    {
        if (! progress || progress(partFrom + (partTo - partFrom) * juce::jlimit(0.0, 1.0, p))) return true;
        cancelled = true;
        return false;
    }

    // どれも false を返すので、そのまま return できる
    bool fail(const juce::String& why) { error = why; return false; }
    bool failMissing()    { return fail(tr(u8"ファイルが見つかりません")); }
    bool failUnreadable() { return fail(tr(u8"対応していない形式か、壊れているファイルです。")); }
    bool failEmpty()      { return fail(tr(u8"音声が入っていないファイルです。")); }
    bool failWriting()    { return fail(tr(u8"音声ファイルを書き出せませんでした。ディスクの空き容量を確認してください。")); }

private:
    std::function<bool(double)> progress;
    double partFrom { 0.0 }, partTo { 1.0 };
};
