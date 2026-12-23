// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "AudioFileImporter.h"
#include <optional>

// 音声ファイルを曲に取り込める形にする: 曲のレートへ変換 → 余分なタグを除いて Audio フォルダへ写す → 音量を測る。
// ファイルの読み書きだけを行い、画面やトラックには触らない (進み具合の窓を出している間、別のスレッドで動かす)
class AudioImport
{
public:
    struct Settings
    {
        double               sampleRate { 48000.0 };
        int                  outputBits { 32 };
        bool                 stripMetadata { true };
        std::optional<float> loudnessTarget;   // あれば、この LUFS に合わせる音量を測る
        juce::File           folder;           // 置き場所 (曲の Audio フォルダ)
    };

    struct Item
    {
        juce::String         name;             // 元のファイル名 (拡張子なし)
        juce::File           file;             // Audio フォルダの中のファイル
        double               duration { 0.0 };
        bool                 stereo { false };
        std::optional<float> volumeDb;         // 測れた時だけ
    };

    struct Result
    {
        std::vector<Item> items;
        juce::StringArray failures;            // "名前: 理由"
    };

    // 進み具合 (0〜1) と、今扱っているファイル。false を返すと中断する (それまでに終わったファイルは結果に残る)
    using Report = std::function<bool(double, const juce::String&)>;

    AudioImport(AudioFileImporter& i, juce::AudioFormatManager& f, Settings s)
        : importer(i), formats(f), settings(std::move(s)) {}

    Result run(const juce::Array<juce::File>& sources, const Report& report);

private:
    using Progress = std::function<bool(double)>;
    enum class Outcome { done, failed, cancelled };

    Outcome importOne(const juce::File& src, const Progress&, Item&, juce::String& error);
    Outcome placeInFolder(const juce::File& converted, bool temporary, const Progress&, juce::File& placed, juce::String& error);

    AudioFileImporter&        importer;
    juce::AudioFormatManager& formats;
    const Settings            settings;
};
