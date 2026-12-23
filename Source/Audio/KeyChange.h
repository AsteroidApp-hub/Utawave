// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

// キー変更で作るファイルの名前: <元の名前>_pitch±N.wav (元の音と同じフォルダ)。
// 名前だけで元の音とキーが分かるので、同じキーは作り直さずに使い回し、別のキーは必ず元の音から作る
namespace KeyChange
{
    inline juce::String signedText(int semitones) { return (semitones > 0 ? "+" : "") + juce::String(semitones); }

    inline juce::File fileFor(const juce::File& original, int semitones)
    {
        return original.getSiblingFile(original.getFileNameWithoutExtension() + "_pitch" + signedText(semitones) + ".wav");
    }

    struct Origin { juce::File file; int semitones { 0 }; };

    // 名前から元の音とキーを求める。キー変更したファイルでない / 元の音がもう無い時は、f 自身を元の音とみなす
    inline Origin originOf(const juce::File& f)
    {
        const auto stem = f.getFileNameWithoutExtension();
        const int  at   = stem.lastIndexOf("_pitch");
        if (at < 0) return { f };

        // アプリが付ける名前は必ず符号つき。利用者が付けた "song_pitch2.wav" などは対象にしない
        const auto number = stem.substring(at + 6), digits = number.substring(1);
        if (! (number.startsWithChar('+') || number.startsWithChar('-'))
            || digits.isEmpty() || ! digits.containsOnly("0123456789")) return { f };

        for (auto* extension : { ".wav", ".aif", ".aiff", ".mp3", ".m4a", ".flac", ".ogg", ".opus" })
            if (const auto original = f.getSiblingFile(stem.substring(0, at) + extension); original.existsAsFile())
                return { original, number.getIntValue() };
        return { f };
    }
}
