// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Windows 版。プラグインの画面は OS の別の窓なので、そこを押した後のキーは JUCE に届かない。
// 画面のスレッドのキーを、窓へ配られる前に受け取る。Utawave 自身の画面のキーは keyPressed が受け取るので、ここでは触らない
#include "GlobalKeyMonitor.h"
#include <JuceHeader.h>
#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX 1
 #endif
 #include <windows.h>

class GlobalKeyMonitor::Pimpl
{
public:
    explicit Pimpl(Callback cb) : callback(std::move(cb))
    {
        current = this;
        hook = SetWindowsHookExW(WH_KEYBOARD, keyArrived, nullptr, GetCurrentThreadId());
    }

    ~Pimpl()
    {
        if (hook != nullptr) UnhookWindowsHookEx(hook);
        if (current == this) current = nullptr;
    }

private:
    static LRESULT CALLBACK keyArrived(int code, WPARAM key, LPARAM info)
    {
        const bool released = (info & 0x80000000) != 0;
        if (code == HC_ACTION && ! released && current != nullptr && current->take((int) key)) return 1;   // 1 = 窓へ渡さない
        return CallNextHookEx(nullptr, code, key, info);
    }

    bool take(int key) const
    {
        if (key != VK_SPACE && (key < 'A' || key > 'Z')) return false;
        if (! isInPluginScreen()) return false;

        const auto down = [](int k) { return (GetKeyState(k) & 0x8000) != 0; };
        int mods = 0;
        if (down(VK_CONTROL)) mods |= juce::ModifierKeys::commandModifier;
        if (down(VK_SHIFT))   mods |= juce::ModifierKeys::shiftModifier;
        if (down(VK_MENU))    mods |= juce::ModifierKeys::altModifier;
        if (key == VK_SPACE && mods != 0) return false;   // Alt + Space などは、Windows と文字入力の切り替えが使う
        return callback && callback(key, mods);
    }

    // Utawave の窓に埋め込まれたプラグインの画面にいて、文字の入力中でないか。
    // プラグインが自分で開いた窓 (名前の入力や確認) は、別の窓なので当てはまらない
    static bool isInPluginScreen()
    {
        GUITHREADINFO state {};
        state.cbSize = sizeof(state);
        if (! GetGUIThreadInfo(GetCurrentThreadId(), &state)) return false;
        if (state.hwndFocus == nullptr || state.hwndCaret != nullptr) return false;   // 入力欄は、文字の位置の縦棒 (caret) を出す
        const auto window = GetAncestor(state.hwndFocus, GA_ROOT);
        return window != state.hwndFocus && isOurs(window);
    }

    static bool isOurs(HWND window)
    {
        for (int i = 0; i < juce::ComponentPeer::getNumPeers(); ++i)
            if (juce::ComponentPeer::getPeer(i)->getNativeHandle() == window) return true;
        return false;
    }

    static inline Pimpl* current = nullptr;   // OS からの呼び出しには、目印を付けられない
    Callback callback;
    HHOOK    hook { nullptr };
};
#else
class GlobalKeyMonitor::Pimpl { public: explicit Pimpl(Callback) {} };
#endif

GlobalKeyMonitor::GlobalKeyMonitor(Callback cb) : pimpl(std::make_unique<Pimpl>(std::move(cb))) {}
GlobalKeyMonitor::~GlobalKeyMonitor() = default;
