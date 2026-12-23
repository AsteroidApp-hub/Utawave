// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../Localisation.h"
#include <deque>
#include <vector>

// 案内 (OK だけ) と確認 (いくつかのボタン) の画面。どれも出したらすぐ戻る。
// 前の画面が開いている間に出したものは、閉じてから順番に出る (重なって、後のものが先に見えないように)。
// メッセージスレッド専用
namespace Notice
{
    using Icon = juce::MessageBoxIconType;

    struct Choice
    {
        juce::String          text;
        std::function<void()> action;   // 空なら何もしない
    };

    namespace detail
    {
        struct Waiting { juce::MessageBoxOptions options; std::function<void(int)> closed; };
        inline std::deque<Waiting>& waiting() { static std::deque<Waiting> q; return q; }
        inline bool& open()                   { static bool b = false; return b; }

        inline void showNext()
        {
            if (open() || waiting().empty()) return;
            auto next = std::move(waiting().front());
            waiting().pop_front();
            open() = true;
            juce::AlertWindow::showAsync(next.options, [closed = std::move(next.closed)](int result)
            {
                open() = false;
                if (closed) closed(result);
                showNext();
            });
        }

        inline juce::MessageBoxOptions okOnly(Icon icon, const juce::String& title, const juce::String& text)
        {
            return juce::MessageBoxOptions().withIconType(icon).withTitle(title).withMessage(text)
                       .withButton(juce::MessageBoxButtonOptions("OK", 0).withRole(juce::MessageBoxButtonRole::cancel));   // Esc でも閉じる
        }
    }

    inline void show(Icon icon, const juce::String& title, const juce::String& text)
    {
        detail::waiting().push_back({ detail::okOnly(icon, title, text), {} });
        detail::showNext();
    }
    inline void warn(const juce::String& title, const juce::String& text) { show(Icon::WarningIcon, title, text); }
    inline void info(const juce::String& title, const juce::String& text) { show(Icon::InfoIcon,    title, text); }

    // 名前の一覧 (1 行に 1 つ)。多い時は most 個までにして、残りは数だけ
    inline juce::String list(const juce::StringArray& names, int most = 10)
    {
        juce::StringArray lines;
        for (int i = 0; i < juce::jmin(most, names.size()); ++i)
            lines.add(juce::String::fromUTF8(u8"  • ") + names[i]);
        if (names.size() > most)
            lines.add("  " + tr(u8"ほか {N} 件").replace("{N}", juce::String(names.size() - most)));
        return lines.joinIntoString("\n");
    }

    // 読み終わるまで戻らない。この後アプリが終わるかもしれない所だけで使う (待つ間もタイマーなどは動き続ける)
    inline void warnAndWait(const juce::String& title, const juce::String& text)
    {
        const juce::ScopedValueSetter<bool> guard(detail::open(), true);
        juce::AlertWindow::showAsync(detail::okOnly(Icon::WarningIcon, title, text), nullptr);
    }

    // ボタンを選んでもらう。Esc は escape 番目のボタンと同じ (-1 = Esc では閉じない)
    inline void choose(Icon icon, const juce::String& title, const juce::String& text,
                       std::vector<Choice> choices, int escape)
    {
        auto options = juce::MessageBoxOptions().withIconType(icon).withTitle(title).withMessage(text);
        for (int i = 0; i < (int) choices.size(); ++i)
        {
            juce::MessageBoxButtonOptions button(choices[(size_t) i].text, i == escape ? 0 : i + 1);
            if (i == escape) button.setRole(juce::MessageBoxButtonRole::cancel);
            options = options.withButton(button);
        }
        detail::waiting().push_back({ options, [choices = std::move(choices), escape](int result)
        {
            const int i = result == 0 ? escape : result - 1;
            if (i >= 0 && i < (int) choices.size() && choices[(size_t) i].action) choices[(size_t) i].action();
        } });
        detail::showNext();
    }

    // 「する」か「やめる」か
    inline void ask(const juce::String& title, const juce::String& text, const juce::String& doIt,
                    std::function<void()> action, Icon icon = Icon::QuestionIcon)
    {
        choose(icon, title, text, { { doIt, std::move(action) }, { tr(u8"キャンセル"), {} } }, 1);
    }
}
