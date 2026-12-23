// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <map>

// 音声ファイルを 1 つのフォルダへ集める (別名で保存など)。同じファイルのコピーと中身の比較は 1 回だけ行う
class CopyIntoFolder
{
public:
    explicit CopyIntoFolder(const juce::File& destination) : folder(destination) { folder.createDirectory(); }

    // フォルダの中でのファイルを返す。もう中にある / 見つからない / コピーできない時は src のまま
    // (無いファイルを指して無音になるのを防ぐ)。
    // 「曲のフォルダの中か」では見ない: 1 つ上のフォルダへ別名で保存した時に元の曲のフォルダの中を指し続け、
    // 元のフォルダを消すと音声が無くなる
    juce::File bring(const juce::File& src)
    {
        if (src == juce::File() || ! src.existsAsFile() || src.isAChildOf(folder)) return src;
        const auto [it, first] = brought.try_emplace(src.getFullPathName(), src);
        if (first) it->second = copy(src);
        return it->second;
    }

    const juce::StringArray& getFailed() const { return failed; }   // コピーできなかったファイルの名前

private:
    juce::File copy(const juce::File& src)
    {
        // 同じ名前で中身の違うファイルがあれば連番をふる。中身も同じならそれを使う
        auto dest = folder.getChildFile(src.getFileName());
        for (int i = 1; dest.existsAsFile(); ++i)
        {
            if (dest.getSize() == src.getSize() && dest.hasIdenticalContentTo(src)) return dest;
            dest = folder.getChildFile(src.getFileNameWithoutExtension() + "_" + juce::String(i) + src.getFileExtension());
        }
        if (src.copyFileTo(dest) && dest.getSize() == src.getSize()) return dest;
        dest.deleteFile();   // 途中まで書いたファイルを残さない
        failed.add(src.getFileName());
        return src;
    }

    const juce::File                   folder;
    std::map<juce::String, juce::File> brought;   // 元の場所 → 使うファイル
    juce::StringArray                  failed;
};
