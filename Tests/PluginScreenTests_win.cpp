// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// プラグインの画面 (OS の別の窓) を押した後の、「今使っている窓」の判定とキーの受け取り (Windows)。
// プラグインの代わりに、OS の部品を窓に埋め込む。本物のキーを送る所は、ほかのアプリへ届かないように CI でだけ動かす

#include <JuceHeader.h>
#include "../Source/Mac/GlobalKeyMonitor.h"
#include "../Source/UI/ToolWindowOrder.h"
#ifndef NOMINMAX
 #define NOMINMAX 1
#endif
#include <windows.h>

class PluginScreenTests : public juce::UnitTest
{
public:
    PluginScreenTests() : juce::UnitTest("Plug-in screens on Windows", "Utawave") {}

    void runTest() override
    {
        beginTest("the window in use, also after a click straight into the plug-in's own screen");
        Window mainScreen("main"), plugin("plugin");
        ToolWindowOrder order(plugin, mainScreen);
        order.update();
        const auto view = embed(plugin, "STATIC", 10), input = embed(plugin, "EDIT", 120);
        expect(view != nullptr && input != nullptr);
        use(mainScreen);
        expect(ToolWindowOrder::isActive(mainScreen) && ! ToolWindowOrder::isActive(plugin), "the main screen");
        clickInto(view, plugin);
        expect(ToolWindowOrder::isActive(plugin) && ! ToolWindowOrder::isActive(mainScreen), "the plug-in");
        use(mainScreen);
        expect(! ToolWindowOrder::isActive(plugin), "back to the main screen");

        beginTest("a window opened by the plug-in counts as the plug-in");
        const auto dialog = CreateWindowA("STATIC", "", WS_POPUP, 0, 0, 50, 50, handle(plugin), nullptr, nullptr, nullptr);
        SetActiveWindow(dialog);
        expect(ToolWindowOrder::isActive(plugin) && ! ToolWindowOrder::isActive(mainScreen));
        DestroyWindow(dialog);

        if (juce::SystemStats::getEnvironmentVariable("CI", {}).isEmpty()) return;
        beginTest("keys pressed in the plug-in's own screen reach the app, but not while typing there");
        juce::String got;
        const GlobalKeyMonitor monitor([&](int key, int mods) { got << juce::String::charToString((juce::juce_wchar) key) << mods << " "; return true; });
        const juce::String ctrl((int) juce::ModifierKeys::commandModifier);
        SetForegroundWindow(handle(plugin)); settle();
        const auto inFront = [&] { return GetForegroundWindow() == handle(plugin); };
        if (! inFront()) { logMessage("SKIPPED: the test window could not come to the front"); return; }
        const auto press = [&](HWND focus, std::initializer_list<int> keys)
        {
            got.clear();
            SetFocus(focus);
            settle();
            expect(inFront() && send(keys), "the keys arrived");
            return got.trim();
        };
        expectEquals(press(view, { VK_SPACE }), juce::String("0"), "space");
        expectEquals(press(view, { VK_CONTROL, 'S' }), "S" + ctrl, "ctrl+S");
        expectEquals(press(view, { VK_SHIFT, VK_SPACE }), juce::String(), "space with another key is left to Windows");
        expectEquals(press(view, { VK_F9 }), juce::String(), "other keys are left to the plug-in");
        expectEquals(press(input, { VK_SPACE }), juce::String(), "typing in the plug-in");
        expectEquals(press(handle(plugin), { VK_SPACE }), juce::String(), "the app's own window handles its keys itself");
    }

private:
    struct Window : juce::DocumentWindow
    {
        explicit Window(const juce::String& name) : DocumentWindow(name, juce::Colours::black, closeButton)
        {
            setUsingNativeTitleBar(true);
            setBounds(40, 40, 320, 260);
            setVisible(true);
        }
    };

    static void settle()               { juce::MessageManager::getInstance()->runDispatchLoopUntil(60); }
    static HWND handle(juce::Component& c) { return (HWND) c.getPeer()->getNativeHandle(); }
    static HWND embed(juce::Component& parent, const char* kind, int y)
    {
        return CreateWindowA(kind, "", WS_CHILD | WS_VISIBLE, 10, y, 200, 100, handle(parent), nullptr, nullptr, nullptr);
    }
    static void use(Window& w) { SetActiveWindow(handle(w)); w.grabKeyboardFocus(); settle(); }

    // Windows がクリックの時にすることを、同じ順番で行う。最初の知らせが無いと、JUCE の答えが変わらない問題は起きない
    static void clickInto(HWND child, Window& w)
    {
        SendMessageA(child, WM_MOUSEACTIVATE, (WPARAM) handle(w), MAKELPARAM(HTCLIENT, WM_LBUTTONDOWN));
        SetActiveWindow(handle(w));
        SetFocus(child);
        settle();
    }

    // 送って、最後に離すキーまで届くのを待つ (押されるたびに変わる印を見る)
    static bool send(std::initializer_list<int> keys)
    {
        const int last = *keys.begin();
        const auto before = GetKeyState(last) & 1;
        std::vector<INPUT> events;
        const auto add = [&](int key, bool up)
        {
            INPUT e {};
            e.type = INPUT_KEYBOARD;
            e.ki.wVk = (WORD) key;
            e.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
            events.push_back(e);
        };
        for (int k : keys) add(k, false);
        for (auto k = std::rbegin(keys); k != std::rend(keys); ++k) add(*k, true);
        SendInput((UINT) events.size(), events.data(), sizeof(INPUT));

        const auto arrived = [&] { const auto now = GetKeyState(last); return now >= 0 && (now & 1) != before; };
        for (int i = 0; i < 40 && ! arrived(); ++i) settle();
        return arrived();
    }
};

static PluginScreenTests pluginScreenTests;
