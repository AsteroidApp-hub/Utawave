// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "FloatingWindows.h"

class AppPreferences;

/** 歌詞パッドの窓。歌詞は曲ごと、窓の位置・文字の大きさ・ロックはアプリ全体の設定。 */
class LyricsPad
{
public:
    LyricsPad(AppPreferences& p, juce::Component& main) : prefs(p), mainScreen(main) {}

    std::function<juce::String()>            getText;         // 今の曲の歌詞
    std::function<void(const juce::String&)> onTextChanged;

    void open();
    void close();                    // 位置と大きさを覚えて閉じる
    void toggle() { if (window != nullptr) close(); else open(); }
    void showSong();                 // 別の曲を開いた時、中身を替える

private:
    AppPreferences&  prefs;
    juce::Component& mainScreen;
    std::unique_ptr<LyricsWindow> window;
};
