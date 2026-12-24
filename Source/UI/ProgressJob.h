// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <atomic>
#include "ModalTaskGuard.h"
#include "../Localisation.h"

// 時間のかかる処理を別のスレッドで行い、進み具合の窓 (キャンセル付き) を出して終わるまで待つ。
// 待っている間は ModalTaskGuard が、曲の切り替えや再生などの操作を止める。
// work は別のスレッドで動くので、画面の部品に触らないこと。
//
// キャンセルされた後も、処理が本当に止まるまで画面を動かしながら待つ。VST3 の準備と片付けは画面のスレッドが
// 空くのを待つので、画面を止めて待つと (juce::ThreadWithProgressWindow の作り) お互いに待ち続けてアプリが固まる
class ProgressJob : private juce::Thread
{
public:
    enum class Result { done, failed, cancelled };
    using Work = std::function<bool(ProgressJob&)>;   // 失敗したら false

    static Result run(const juce::String& title, Work work)
    {
        ProgressJob job(title, std::move(work));
        const ModalTaskGuard busy;
        return job.runAndWait();
    }

    // ── work の中で使うもの ──
    // 進み具合 (0〜1) を伝える。続けてよければ true (キャンセルされたら false)
    bool progress(double p)
    {
        done.store(juce::jlimit(0.0, 1.0, p));
        return ! cancelled();
    }
    bool cancelled() const                       { return threadShouldExit(); }
    void status(const juce::String& text)        { const juce::ScopedLock l(textLock); text_ = text; }
    std::function<bool(double)> progressFn()     { return [this](double p) { return progress(p); }; }

private:
    ProgressJob(const juce::String& title, Work w) : juce::Thread("Utawave: " + title), work(std::move(w))
    {
        window = juce::LookAndFeel::getDefaultLookAndFeel().createAlertWindowForOptions(
            juce::MessageBoxOptions{}.withIconType(juce::MessageBoxIconType::NoIcon).withTitle(title).withButton(TRANS("Cancel"), 0));
        window->setEscapeKeyCancels(false);
        window->addProgressBarComponent(shown);
        // 押しても窓は閉じない。閉じるのは、処理が止まってから
        if (auto* cancel = window->getButton(0))
            cancel->onClick = [this, cancel]
            {
                byUser = true;
                signalThreadShouldExit();
                cancel->setEnabled(false);
            };
    }

    Result runAndWait()
    {
        window->enterModalState();
        startThread();
        while (isThreadRunning())
        {
            shown = done.load();
            window->setMessage(byUser ? tr(u8"中止しています...") : statusText());
            // アプリの終了が始まっていると、画面はもう動かせない。止まるまで待つしかない
            if (! juce::MessageManager::getInstance()->runDispatchLoopUntil(20)) { byUser = true; signalThreadShouldExit(); sleep(5); }
        }
        window->exitModalState(0);
        window->setVisible(false);
        return byUser ? Result::cancelled : succeeded ? Result::done : Result::failed;
    }

    void run() override                  { succeeded = work(*this); }
    juce::String statusText() const      { const juce::ScopedLock l(textLock); return text_; }

    Work work;
    std::unique_ptr<juce::AlertWindow> window;
    std::atomic<double> done { 0.0 };
    double shown { 0.0 };               // 窓の棒が見る値 (画面のスレッドだけ)
    juce::CriticalSection textLock;
    juce::String text_;
    bool byUser { false }, succeeded { false };
};
