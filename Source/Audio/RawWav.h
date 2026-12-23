// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "FileJob.h"

// JUCE の WAV 読み込みでは正しく読めない WAV を、自前で読んで普通の WAV に書き直す
//   ・64bit (Float64 / 64bit PCM): JUCE は 32bit まで
//   ・ヘッダの長さが実際と違う: 録音ソフトが落ちて長さが 0 や 0xFFFFFFFF のまま / 途中で切れている。
//     JUCE は長さ 0 の空のファイルとして扱うので、無音のクリップになってしまう
namespace RawWav
{
    struct Header
    {
        bool        ok { false };
        int         formatTag { 0 };       // 1 = PCM / 3 = IEEE float / 0xFFFE = EXTENSIBLE
        int         channels { 0 };
        double      sampleRate { 0.0 };
        int         bits { 0 };
        bool        isFloat { false };
        juce::int64 dataOffset { 0 };      // 音声が始まる位置
        juce::int64 declaredBytes { 0 };   // ヘッダに書かれた音声の長さ
        juce::int64 bytesToEnd { 0 };      // 音声の始まりからファイルの終わりまで

        int         bytesPerFrame() const { return channels * ((bits + 7) / 8); }
        bool        isLengthWrong() const { return declaredBytes > bytesToEnd || (declaredBytes == 0 && bytesToEnd >= bytesPerFrame()); }
        juce::int64 frames() const        { return ok ? (isLengthWrong() ? bytesToEnd : declaredBytes) / bytesPerFrame() : 0; }
        bool        needsRewrite() const  { return ok && (bits > 32 || (bits >= 8 && isLengthWrong())); }
    };

    // WAV でない・読み解けない・RF64 (4GB 超) は ok = false
    Header readHeader(const juce::File&);

    // 実際に入っている分を dst へ書く。32bit 未満の整数はそのままの深さ、それ以外は 32bit float (値は変えない)
    bool rewrite(const juce::File& src, const juce::File& dst, FileJob&);
}
