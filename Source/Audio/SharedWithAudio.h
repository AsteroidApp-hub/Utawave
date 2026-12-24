// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../RacePoint.h"
#include <algorithm>
#include <memory>
#include <vector>

/** 画面のスレッドで用意し、音のスレッドへまるごと差し替えて渡すもの (再生する一覧・録音先・曲の設定など)。
    音のスレッドは 1 ブロックの先頭で get() し、そのブロックの間は同じものを使う。
    差し替えて不要になったものは控えに置き、音のスレッドが手放してから解放する (音のスレッドでは解放しない)。
    get() 以外は、画面と書き出しのスレッドから呼ぶ。 */
template <typename T>
class SharedWithAudio
{
public:
    explicit SharedWithAudio(std::shared_ptr<T> first = {}) : current(std::move(first)) {}

    std::shared_ptr<T> get() const
    {
        const juce::SpinLock::ScopedLockType l(lock);
        return current;
    }

    // 差し替える。前のものがまだ使われていてもよい
    void publish(std::shared_ptr<T> next)
    {
        replace(std::move(next));
        sweep();
    }

    // 差し替えて、前のものを音のスレッドが全部手放すまで待つ。戻った後は、そこから指していたもの (トラック・
    // プラグイン・録音ファイル) を消してよい。直前の 1 つだけを待つのでは足りない: 差し替えが 1 ブロックの間に
    // 2 回続くと、音の処理はまだ 2 つ前のものを使っている
    void publishAndWait(std::shared_ptr<T> next)
    {
        replace(std::move(next));
        waitUntilUnused();
    }

    void replace(std::shared_ptr<T> next)
    {
        std::shared_ptr<T> old;
        {
            const juce::SpinLock::ScopedLockType l(lock);
            old = std::exchange(current, std::move(next));
        }
        UTAWAVE_RACE_POINT("engine.published");
        const juce::ScopedLock r(retiredLock);
        if (old != nullptr) retired.push_back(std::move(old));
    }

    // 手放されたものを解放する。残っていなければ true
    bool sweep()
    {
        const juce::ScopedLock r(retiredLock);
        retired.erase(std::remove_if(retired.begin(), retired.end(), [](const auto& c) { return c.use_count() == 1; }), retired.end());
        return retired.empty();
    }

    // 普通は 1 ブロックで済む。機器やプラグインが固まっている時に画面まで固まらないよう、2 秒で打ち切る
    void waitUntilUnused()
    {
        const auto deadline = juce::Time::getMillisecondCounter() + 2000;
        for (int i = 0; ! sweep(); ++i)
        {
            if ((juce::int32) (juce::Time::getMillisecondCounter() - deadline) > 0)
            {
                DBG("SharedWithAudio: the audio thread did not let go (stalled?)");
                jassertfalse;
                return;
            }
            if (i < 50) juce::Thread::yield(); else juce::Thread::sleep(1);
        }
    }

    // 音のスレッドがもう来ない時に、控えごと手放す
    void reset(std::shared_ptr<T> last)
    {
        replace(std::move(last));
        const juce::ScopedLock r(retiredLock);
        retired.clear();
    }

private:
    mutable juce::SpinLock          lock;
    std::shared_ptr<T>              current;
    juce::CriticalSection           retiredLock;
    std::vector<std::shared_ptr<T>> retired;
};
