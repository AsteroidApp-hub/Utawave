// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <set>

// 書き出すファイルの名前を決める。1 回の書き出しで作るファイルは、まだディスクに無いうちにまとめて
// 名前を決めるので、「存在するか」だけでなく「この回で既に割り当てたか」も見る
// (同じ名前のトラック 2 本を 2 回書き出すと、両方が "A (3).wav" になって片方が消えていた)
class ExportFileNames
{
public:
    explicit ExportFileNames(bool avoidExistingFiles) : avoidExisting(avoidExistingFiles) {}

    // 上書きしてはいけないファイル (プロジェクトのクリップが使っている音声)
    void protect(const juce::File& f) { taken.insert(key(f)); }

    juce::File pick(const juce::File& folder, const juce::String& name, const juce::String& ext)
    {
        auto f = folder.getChildFile(name + ext);
        if (isTaken(f))
        {
            auto stem = name;
            int  n    = 2;
            // "A (2)" が使えなければ "A (2) (2)" でなく "A (3)"
            if (const int open = name.lastIndexOf(" ("); open > 0 && name.endsWithChar(')'))
                if (const auto num = name.substring(open + 2, name.length() - 1);
                    num.isNotEmpty() && num.length() < 7 && num.containsOnly("0123456789"))
                {
                    stem = name.substring(0, open);
                    n    = num.getIntValue() + 1;
                }
            do f = folder.getChildFile(stem + " (" + juce::String(n++) + ")" + ext);
            while (isTaken(f));
        }
        taken.insert(key(f));
        return f;
    }

private:
    // 大文字小文字だけの違いも同じとみなす (macOS / Windows の既定は区別しない)
    static juce::String key(const juce::File& f) { return f.getFullPathName().toLowerCase(); }
    bool isTaken(const juce::File& f) const { return taken.count(key(f)) > 0 || (avoidExisting && f.exists()); }

    const bool avoidExisting;
    std::set<juce::String> taken;
};
