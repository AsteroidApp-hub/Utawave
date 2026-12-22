// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <map>
#include <set>
#include <string>
#include <vector>

/**
    ARA の編集データファイル (.araarchive) の読み書き。プラグインに触れない純粋な変換なのでテストできる。

    形式 2: [見出し] pluginId / archiveId / 音声ソースの (persistentID, 中身の指紋) / 修正の persistentID /
            プラグインの保存データ。
    その後ろに「預かり分」を続けられる: 今プラグインに載っていない編集 (使っていないテイクのクリップ・
    音声ファイルが見つからないクリップ) を含む、以前の保存データをそのまま残す。預かり分の無い
    ファイルは以前と同じ形になる。形式 1 (照合用の情報なし) は読み込みのみ。
*/
namespace AraArchiveFile
{
constexpr const char* kMagicV1   = "UTAWAVE-ARA-1";
constexpr const char* kMagic     = "UTAWAVE-ARA-2";
constexpr const char* kKeptMagic = "UTAWAVE-ARA-KEPT";

struct Entry
{
    std::string archiveId;
    juce::MemoryBlock data;                          // プラグインの保存データ
    std::map<std::string, juce::int64> sourceSigs;   // 音声ソースの persistentID → 中身の指紋
    std::set<std::string> modIds;                    // 保存した修正の persistentID
    bool hasMeta { false };                          // false = 形式 1 (上の 2 つが無い)
    juce::MemoryBlock core;                          // この分だけのバイト列 (預かり分として書き戻す用)
};

struct Contents
{
    juce::String pluginId;
    std::vector<Entry> entries;   // [0] = 本体、以降 = 預かり分 (新しい順)
    juce::MemoryBlock raw;        // ファイルそのもの (まだプラグインへ渡していない時にそのまま書き戻す用)
};

inline juce::MemoryBlock writeCore(const juce::String& pluginId, const juce::String& archiveId,
                                   const std::map<std::string, juce::int64>& sourceSigs,
                                   const std::set<std::string>& modIds, const juce::MemoryBlock& data)
{
    juce::MemoryOutputStream out;
    out.writeString(kMagic);
    out.writeString(pluginId);
    out.writeString(archiveId);
    out.writeInt((int) sourceSigs.size());
    for (auto& [id, sig] : sourceSigs) { out.writeString(juce::String::fromUTF8(id.c_str())); out.writeInt64(sig); }
    out.writeInt((int) modIds.size());
    for (auto& id : modIds) out.writeString(juce::String::fromUTF8(id.c_str()));
    out.writeInt64((juce::int64) data.getSize());
    out.write(data.getData(), data.getSize());
    return out.getMemoryBlock();
}

// cores[0] を本体、残りを預かり分として 1 つのファイルにまとめる
inline juce::MemoryBlock combine(const std::vector<juce::MemoryBlock>& cores)
{
    juce::MemoryOutputStream out;
    if (cores.empty()) return {};
    out.write(cores[0].getData(), cores[0].getSize());
    if (cores.size() > 1)
    {
        out.writeString(kKeptMagic);
        out.writeInt((int) cores.size() - 1);
        for (size_t i = 1; i < cores.size(); ++i)
        {
            out.writeInt64((juce::int64) cores[i].getSize());
            out.write(cores[i].getData(), cores[i].getSize());
        }
    }
    return out.getMemoryBlock();
}

inline bool readCore(juce::MemoryInputStream& in, const juce::MemoryBlock& mb, juce::String& pidOut, Entry& out)
{
    const auto begin = in.getPosition();
    const auto magic = in.readString();
    const bool v2 = magic == kMagic;
    if (! v2 && magic != kMagicV1) return false;
    pidOut = in.readString();
    out.archiveId = in.readString().toStdString();
    if (v2)
    {
        const int ns = in.readInt();
        if (ns < 0 || ns > 100000) return false;
        for (int i = 0; i < ns && ! in.isExhausted(); ++i)
        {
            const auto id = in.readString().toStdString();
            out.sourceSigs[id] = in.readInt64();
        }
        const int nm = in.readInt();
        if (nm < 0 || nm > 100000) return false;
        for (int i = 0; i < nm && ! in.isExhausted(); ++i) out.modIds.insert(in.readString().toStdString());
        out.hasMeta = true;
    }
    const auto len = in.readInt64();
    if (pidOut.isEmpty() || len <= 0 || len > in.getNumBytesRemaining()) return false;
    out.data.setSize((size_t) len);
    if (in.read(out.data.getData(), (int) len) != (int) len) return false;
    out.core = juce::MemoryBlock(juce::addBytesToPointer(mb.getData(), begin), (size_t) (in.getPosition() - begin));
    return true;
}

inline bool parse(const juce::MemoryBlock& mb, Contents& out)
{
    juce::MemoryInputStream in(mb, false);
    Entry main;
    if (! readCore(in, mb, out.pluginId, main)) return false;
    out.entries.clear();
    out.entries.push_back(std::move(main));
    out.raw = mb;
    // 預かり分。壊れていても本体は使う
    if (in.getNumBytesRemaining() > 0 && in.readString() == kKeptMagic)
    {
        const int n = in.readInt();
        for (int i = 0; i < n && ! in.isExhausted(); ++i)
        {
            const auto size = in.readInt64();
            if (size <= 0 || size > in.getNumBytesRemaining()) break;
            const auto next = in.getPosition() + size;
            juce::String pid;
            Entry e;
            if (readCore(in, mb, pid, e) && pid == out.pluginId) out.entries.push_back(std::move(e));
            in.setPosition(next);
        }
    }
    return true;
}

// 今プラグインに載っていない修正 (missing) を含む預かり分を、新しい順に必要な数だけ選ぶ
inline std::vector<juce::MemoryBlock> coresToKeep(const std::vector<Entry>& entries, std::set<std::string> missing)
{
    std::vector<juce::MemoryBlock> out;
    for (auto& e : entries)
    {
        bool used = false;
        for (auto& id : e.modIds) used = missing.erase(id) > 0 || used;
        if (used) out.push_back(e.core);
    }
    return out;
}
} // namespace AraArchiveFile
