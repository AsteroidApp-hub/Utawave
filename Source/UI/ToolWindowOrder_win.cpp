// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ToolWindowOrder.h"
#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX 1
 #endif
 #include <windows.h>
#endif

ToolWindowOrder::ToolWindowOrder(juce::TopLevelWindow& w, juce::Component& m) : window(w), mainScreen(&m) {}
ToolWindowOrder::~ToolWindowOrder() = default;

// 持ち物の窓は、持ち主より手前・ほかのアプリとは普通の前後関係になる (Windows が保つ)。
// JUCE の setAssociatedComponent はタスクバーから消えて、最小化した窓を戻しにくくなるので使わない
void ToolWindowOrder::update()
{
   #if JUCE_WINDOWS
    auto* peer  = window.getPeer();
    auto* owner = mainScreen != nullptr ? mainScreen->getPeer() : nullptr;
    if (peer == nullptr || owner == nullptr || owner == peer) return;
    const auto hwnd = (HWND) peer->getNativeHandle(), main = GetAncestor((HWND) owner->getNativeHandle(), GA_ROOT);
    if (GetWindow(hwnd, GW_OWNER) != main) SetWindowLongPtr(hwnd, GWLP_HWNDPARENT, (LONG_PTR) main);
   #endif
}

// Windows に聞く。プラグインの画面を直接押すと JUCE のフォーカスは移らず、getActiveTopLevelWindow は前に使った窓を答える。
// プラグインが開いた窓 (持ち主がこの窓) を使っている間も true
bool ToolWindowOrder::isActive(juce::TopLevelWindow& w)
{
   #if JUCE_WINDOWS
    // 埋め込まれた画面のほうを答えることがあるので外側の窓から始め、最初に着いた Utawave の窓を見る
    for (auto h = GetAncestor(GetActiveWindow(), GA_ROOT); h != nullptr; h = GetWindow(h, GW_OWNER))
        for (int i = 0; i < juce::ComponentPeer::getNumPeers(); ++i)
            if (auto* peer = juce::ComponentPeer::getPeer(i); (HWND) peer->getNativeHandle() == h) return peer == w.getPeer();
    return false;
   #else
    return juce::TopLevelWindow::getActiveTopLevelWindow() == &w;
   #endif
}
