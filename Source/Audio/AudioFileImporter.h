// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "FileJob.h"

// 音声ファイルを、曲で使える形 (曲のレートの、正確な位置から読める WAV / AIFF) に変換する。元のファイルは変えない。
// ファイルの読み書きだけなので、どのスレッドからでも使える
class AudioFileImporter
{
public:
    AudioFileImporter(juce::AudioFormatManager& fmt) : formatManager(fmt) {}

    struct Result
    {
        bool         success { false };
        juce::File   file;                      // 使うファイル (変換した時は、キャッシュフォルダの中)
        double       durationSec { 0.0 };
        double       sampleRate { 0.0 };
        int          numChannels { 0 };
        bool         wasResampled { false };    // file は変換で作った一時ファイル (写した後に消す)
        bool         cancelled { false };       // onProgress が false を返して中断した
        juce::String errorMessage;              // 画面に出せる理由
    };

    // 変換が要らなければ、file は src のまま。outputBits: 32 = float / 24 = 整数 + ディザ (レートを変える時だけ使う)
    Result importFile(const juce::File& src, double projectSampleRate, int outputBits = 32,
                      std::function<bool(double)> onProgress = {});

    // 変換したファイルを置くフォルダ (曲を開いている時は、曲の Cache フォルダ)
    std::function<juce::File()> getCacheFolderCb;
    static juce::File getDefaultCacheFolder();
    juce::File getCacheFolder() const;

    // WAV を、曲名などの説明以外のタグを除いて写す (他のソフトのテンポやループの情報を持ち込まない)。WAV でなければ失敗する
    bool copyStrippingMetadata(const juce::File& src, const juce::File& dst, FileJob&);

    // 圧縮した音源 (MP3 / M4A / FLAC など) は、取り込む時に WAV に直す。OS のデコーダは途中の位置から読む時の
    // 位置が正確でなく、そのまま使うと再生を始める位置によって数十 ms ずれて聞こえる
    static bool needsDecoding(const juce::File& src);
    bool decodeToWav(const juce::File& src, const juce::File& dst, FileJob&);

private:
    bool convert(const juce::File& src, double projectRate, int outputBits, FileJob&, Result&);

    juce::AudioFormatManager& formatManager;
};
