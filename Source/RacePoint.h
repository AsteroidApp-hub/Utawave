// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once

// 複数のスレッドが同じものに触る場所の印。配布するアプリでは何も残らない (テストの版だけ UTAWAVE_RACE_POINTS=1)。
//
// 使い方は 2 つ:
//   環境変数 UTAWAVE_RACE=確率 (千分率) … 印を通るたびに、その確率で 0〜2ms 止まる。めったに起きない順番が
//     起きやすくなるので、今あるテストをそのまま、ぶつかりやすい状態で動かせる
//   RacePoint::hook … テストが、決まった印でスレッドを止めて、狙った順番を作る
#if UTAWAVE_RACE_POINTS

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <thread>

namespace RacePoint
{
    inline std::atomic<const std::function<void(const char*)>*> hook { nullptr };

    inline int chancePerMille()
    {
        static const int chance = [] { const char* v = std::getenv("UTAWAVE_RACE"); return v != nullptr ? std::atoi(v) : 0; }();
        return chance;
    }

    inline void pass(const char* name)
    {
        if (auto* h = hook.load(std::memory_order_acquire)) (*h)(name);
        const int chance = chancePerMille();
        if (chance <= 0) return;
        static std::atomic<unsigned> seeds { 1 };
        thread_local unsigned state = seeds.fetch_add(1) * 2654435761u;
        state = state * 1664525u + 1013904223u;
        if ((int) ((state >> 16) % 1000u) >= chance) return;
        const unsigned kind = (state >> 8) & 3u;
        if (kind == 0) std::this_thread::yield();
        else           std::this_thread::sleep_for(std::chrono::microseconds(50 + (state >> 12) % 1950u));
    }
}

#define UTAWAVE_RACE_POINT(name) ::RacePoint::pass(name)
#else
#define UTAWAVE_RACE_POINT(name) ((void) 0)
#endif
