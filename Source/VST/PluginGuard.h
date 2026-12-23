// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <atomic>

// プラグインの処理を呼ぶ時の守り。C++ 例外を投げるプラグインがあり、受け止めないとアプリごと終了して
// 保存していない作業が消える。どのスレッドから使ってもよい (例外が無ければ余分な処理は無い)
namespace PluginGuard
{
    // f を実行する。例外を投げたら false
    template <typename Fn>
    bool call(Fn&& f) noexcept
    {
        try { f(); return true; }
        catch (...) { return false; }
    }

    // 止まったプラグイン・直ったプラグインが出るたびに増える。画面側はこれが変わった時だけ調べる
    inline std::atomic<int> changes { 0 };
}
