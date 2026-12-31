// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <functional>
#include <memory>

/**
    キー入力を、窓へ届く前に受け取る。プラグインの画面 (OS の部品) にフォーカスがある時でも、
    Space などで再生 / 停止できるようにするための仕組み。
    Mac (GlobalKeyMonitor.mm) はアプリ全体、Windows (GlobalKeyMonitor_win.cpp) はプラグインの画面にいる時だけ。

    @returns コールバックが true を返したキーはアプリ内で消費される（プラグインへは渡らない）。
              false の場合はそのまま通常処理へ流れる。
*/
class GlobalKeyMonitor
{
public:
    using Callback = std::function<bool(int unicodeChar, int modifiersAsJuceFlags)>;

    explicit GlobalKeyMonitor(Callback callback);
    ~GlobalKeyMonitor();

private:
    class Pimpl;
    std::unique_ptr<Pimpl> pimpl;
};
