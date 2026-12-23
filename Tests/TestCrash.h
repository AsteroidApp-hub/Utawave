// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <cstdlib>
#include <iostream>

// テストが落ちた時に、落ちた場所を書き出してすぐ終わる。
// Mac では、落ちたプロセスが OS の後始末 (異常終了の報告) を待ったまま終わらずに残ることがあり、
// 開いていた窓ごと再起動まで消せなくなる。OS に任せる前に自分で終わればそうならない。
// メモリ / スレッドの検査版では検査側の報告の方が詳しいので、何もしない
inline void exitQuicklyWhenCrashed()
{
   #if defined(__has_feature)
    #if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
     #define UTAWAVE_TEST_SANITIZED 1
    #endif
   #endif
   #if defined(__SANITIZE_ADDRESS__)
    #define UTAWAVE_TEST_SANITIZED 1
   #endif
   #ifndef UTAWAVE_TEST_SANITIZED
    juce::SystemStats::setApplicationCrashHandler([](void*)
    {
        std::cout << "\n!!! CRASHED\n" << juce::SystemStats::getStackBacktrace() << std::endl;
        std::_Exit(3);
    });
   #endif
}
