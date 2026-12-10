#pragma once

// プロジェクトの Audio フォルダで、どのクリップからも使われていない音声ファイルを探す (判定は純関数)。
// キー変更 / タイムストレッチ / ARA のレンダー / 録り直し等で作られて、使われなくなったファイルが
// 溜まっていくのを整理するため (ファイル > 使われていない音声ファイルを整理)。

#include <JuceHeader.h>
#include <set>

namespace UnusedAudioFiles
{
    // 整理の対象にする音声ファイル (取り込み/録音/変換で Audio フォルダに置かれる形式)
    inline bool isAudioFile(const juce::File& f)
    {
        return f.hasFileExtension("wav;aif;aiff;mp3;m4a;aac;flac;ogg;opus;caf;wma");
    }

    // キー変更で作ったファイル名 (<元の名前>_pitch±N) なら元の名前を返す (TimelineView::findPitchOriginal と同じ規則)。
    // 違えば空
    inline juce::String pitchBaseStem(const juce::String& stem)
    {
        const int at = stem.lastIndexOf("_pitch");
        if (at < 0) return {};
        const auto suffix = stem.substring(at + 6);
        if (suffix.isEmpty() || ! suffix.trimCharactersAtStart("+-").containsOnly("0123456789")) return {};
        return stem.substring(0, at);
    }

    // candidates (フォルダ内のファイル) のうち、referenced (クリップが使うファイル・タイムストレッチの元ファイル) に
    // 含まれないものを返す。キー変更したファイルが使われていれば、その元ファイル (同じ元の名前・拡張子は問わない) も残す
    // (キーを戻す/変え直すときに元ファイルから作り直すため)
    inline juce::Array<juce::File> find(const juce::Array<juce::File>& candidates,
                                        const juce::Array<juce::File>& referenced)
    {
        std::set<juce::String> keepPaths, keepStems;
        for (const auto& r : referenced)
        {
            keepPaths.insert(r.getFullPathName());
            if (const auto base = pitchBaseStem(r.getFileNameWithoutExtension()); base.isNotEmpty())
                keepStems.insert(r.getParentDirectory().getChildFile(base).getFullPathName());
        }
        juce::Array<juce::File> out;
        for (const auto& f : candidates)
        {
            if (! isAudioFile(f)) continue;
            if (keepPaths.count(f.getFullPathName()) != 0) continue;
            if (keepStems.count(f.getParentDirectory().getChildFile(f.getFileNameWithoutExtension()).getFullPathName()) != 0)
                continue;
            out.add(f);
        }
        return out;
    }
}
