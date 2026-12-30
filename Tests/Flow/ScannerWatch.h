// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <cstring>
#include "../../Source/RacePoint.h"

// プラグイン検索の子プロセスとの接続が、画面のスレッドで「切れた」の知らせを受けている間や、
// これから受けるかもしれない間に、別のスレッドで消されていないかを見張る (作ってから消すまでの間)
class ScannerWatch
{
public:
    // holdMs: 「切れた」の知らせの途中で、画面のスレッドを最大この時間止めて、消す側に追いつかせる
    explicit ScannerWatch(int holdMs = 0)
        : fn([this, holdMs](const char* name)
          {
              const bool screen = juce::MessageManager::existsAndIsCurrentThread();
              if (std::strcmp(name, "scanner.lost") == 0 && screen)
              {
                  inside = true;
                  if (holdMs > 0) releasing.wait(holdMs);
                  inside = false; told = true;
              }
              else if (std::strcmp(name, "scanner.release") == 0)
              {
                  if (! screen && (inside || ! told)) ++unsafe;
                  told = false; ++released; releasing.signal();
              }
          })
    { RacePoint::hook.store(&fn); }
    ~ScannerWatch() { RacePoint::hook.store(nullptr); }

    std::atomic<int> unsafe { 0 }, released { 0 };

private:
    std::atomic<bool> inside { false }, told { false };
    juce::WaitableEvent releasing;
    std::function<void(const char*)> fn;
};
