#pragma once

// プロジェクトの Audio フォルダで、どのクリップからも使われていない音声ファイルを探す (判定は純関数)。
// キー変更 / タイムストレッチ / ARA のレンダー / 録り直し等で作られて、使われなくなったファイルが
// 溜まっていくのを整理するため (ファイル > 使われていない音声ファイルを整理)。

#include <JuceHeader.h>
#include <functional>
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

    // ファイル名の比較キー。Mac / Windows はファイル名の大文字・小文字を区別しない (同じファイルとして開ける) ので
    // 小文字に揃える (juce::File の == と同じ規則)
    inline juce::String pathKey(const juce::File& f)
    {
        return juce::File::areFileNamesCaseSensitive() ? f.getFullPathName() : f.getFullPathName().toLowerCase();
    }

    // candidates (フォルダ内のファイル) のうち、referenced (クリップが使うファイル・タイムストレッチの元ファイル) に
    // 含まれないものを返す。キー変更したファイルが使われていれば、その元ファイル (同じ元の名前・拡張子は問わない) も残す
    // (キーを戻す/変え直すときに元ファイルから作り直すため)。
    // 名前の書き方 (大文字・小文字 / 濁点などの文字の組み立て方) が違っても同じファイルを指していれば使用中とみなす
    // (プロジェクトに書かれた名前とフォルダ内の名前が食い違っても開けるため、名前だけで比べると使用中のファイルを消す)
    inline juce::Array<juce::File> find(const juce::Array<juce::File>& candidates,
                                        const juce::Array<juce::File>& referenced)
    {
        std::set<juce::String> keepPaths, keepStems;
        std::set<juce::uint64> keepIds;
        for (const auto& r : referenced)
        {
            keepPaths.insert(pathKey(r));
            if (r.existsAsFile())
                if (const auto id = r.getFileIdentifier(); id != 0) keepIds.insert(id);
            if (const auto base = pitchBaseStem(r.getFileNameWithoutExtension()); base.isNotEmpty())
                keepStems.insert(pathKey(r.getParentDirectory().getChildFile(base)));
        }
        juce::Array<juce::File> out;
        for (const auto& f : candidates)
        {
            if (! isAudioFile(f)) continue;
            if (keepPaths.count(pathKey(f)) != 0) continue;
            if (keepStems.count(pathKey(f.getParentDirectory().getChildFile(f.getFileNameWithoutExtension()))) != 0)
                continue;
            if (! keepIds.empty() && f.existsAsFile())
                if (const auto id = f.getFileIdentifier(); id != 0 && keepIds.count(id) != 0) continue;
            out.add(f);
        }
        return out;
    }

    // ゴミ箱へ移す処理。通しテストでは差し替える (テストのファイルを利用者のゴミ箱に入れないため)
    inline std::function<bool(const juce::File&)>& trashMover()
    {
        static std::function<bool(const juce::File&)> move = [](const juce::File& f) { return f.moveToTrash(); };
        return move;
    }
}
