// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../Localisation.h"

// 文字コードの分からないテキスト (歌詞の .txt / MIDI ファイルの曲名など) を文字列にする。
// UTF-8 / UTF-16 (BOM あり) はそのまま読み、違えば各国の古い文字コードとして読む。
// 日本語の Windows のメモ帳などで保存した Shift_JIS のファイルが文字化けするのを防ぐ。
namespace TextDecode
{
    // 古い文字コードの番号 (Windows のコードページ)。アプリの言語から決める: 日 / 英 = 932 (Shift_JIS)
    int legacyCodePage(Localisation::Language);

    // codePage の文字コードとして読む。その文字コードでは読めないバイト列なら空を返す
    juce::String fromCodePage(const void* data, size_t size, int codePage);

    // 上の順に試す。どれでも読めない時も、不正な文字を含まない文字列を返す
    juce::String decode(const void* data, size_t size, int codePage = 932);
}
