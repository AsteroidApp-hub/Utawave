// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "ModalTaskGuard.h"

// 時間のかかる処理を別のスレッドで行い、進み具合の窓 (キャンセル付き) を出して終わるまで待つ。
// 待っている間は ModalTaskGuard が、曲の切り替えや再生などの操作を止める。
// work は別のスレッドで動くので、画面の部品に触らないこと
class ProgressJob : private juce::ThreadWithProgressWindow
{
public:
    enum class Result { done, failed, cancelled };
    using Work = std::function<bool(ProgressJob&)>;   // 失敗したら false

    static Result run(const juce::String& title, Work work)
    {
        ProgressJob job(title, std::move(work));
        const ModalTaskGuard busy;
        const bool finished = job.runThread();
        return ! finished ? Result::cancelled : job.succeeded ? Result::done : Result::failed;
    }

    // ── work の中で使うもの ──
    // 進み具合 (0〜1) を伝える。続けてよければ true (キャンセルされたら false)
    bool progress(double p)
    {
        setProgress(juce::jlimit(0.0, 1.0, p));
        return ! cancelled();
    }
    bool cancelled() const                       { return threadShouldExit(); }
    void status(const juce::String& text)        { setStatusMessage(text); }
    std::function<bool(double)> progressFn()     { return [this](double p) { return progress(p); }; }

private:
    // 最後の -1: キャンセルしても処理が止まるまで待つ。既定の 10 秒だとスレッドが強制終了され、
    // ロックや書きかけのファイルが残って壊れる
    ProgressJob(const juce::String& title, Work w)
        : juce::ThreadWithProgressWindow(title, true, true, -1), work(std::move(w)) {}
    void run() override { succeeded = work(*this); }

    Work work;
    bool succeeded { false };
};
