// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../Localisation.h"

// 音声ファイル (WAV / AIFF) を書く。finish() が済むまでは隣の一時ファイルに書き、途中でやめたら消す
// (書きかけのファイルを完成したものとして使わない・上書きしようとした前のファイルも、失敗したら元のまま残る)
class SoundFileWriter
{
public:
    struct Format
    {
        double sampleRate { 0.0 };
        int    channels { 0 };
        int    bits { 32 };
        bool   isFloat { true };
        std::unordered_map<juce::String, juce::String> tags;
        bool   aiff { false };
    };

    SoundFileWriter(const juce::File& f, const Format& format)
        : temp(f, f.getSiblingFile(f.getFileName() + ".tmp").getNonexistentSibling(false))
    {
        if (! accepts(format.channels, format.sampleRate)) return;
        auto out = std::make_unique<juce::FileOutputStream>(temp.getFile());
        if (! out->openedOk()) return;
        stream = out.get();
        using SF = juce::AudioFormatWriterOptions::SampleFormat;
        std::unique_ptr<juce::OutputStream> base = std::move(out);
        const auto options = juce::AudioFormatWriterOptions{}
            .withSampleRate(format.sampleRate).withNumChannels(format.channels).withBitsPerSample(format.bits)
            .withSampleFormat(format.isFloat ? SF::floatingPoint : SF::integral).withMetadataValues(format.tags);
        writer = format.aiff ? juce::AiffAudioFormat().createWriterFor(base, options)
                             : juce::WavAudioFormat().createWriterFor(base, options);
    }

    // 書ける形か。壊れたファイルの値をそのまま渡すと、チャンネルの配置や後の計算が壊れる。実在する音源はこの範囲に収まる
    static bool accepts(int channels, double sampleRate)
    {
        return channels >= 1 && channels <= 64 && sampleRate >= 1000.0 && sampleRate <= 768000.0;
    }

    bool isOpen() const { return writer != nullptr; }
    bool write(const juce::AudioBuffer<float>& audio, int start, int num)
    {
        return isOpen() && writer->writeFromAudioSampleBuffer(audio, start, num);
    }
    bool write(const juce::AudioBuffer<float>& audio) { return write(audio, 0, audio.getNumSamples()); }

    // 書き終えて、正式な名前にする (同じ名前のファイルは置き換える)
    bool finish()
    {
        if (! isOpen()) return false;
        writer->flush();
        stream->flush();
        wasWritten = stream->getStatus().wasOk();   // 最後に溜まっていた分は、ここで初めて書ける
        writer.reset();
        return wasWritten && temp.overwriteTargetFileWithTemporary();
    }
    // write / finish が失敗した理由 (そのまま画面に出す)
    juce::String getError() const
    {
        return wasWritten ? tr(u8"書き出し先のファイルを置き換えられませんでした。ほかのアプリで開いている場合は閉じてから、もう一度書き出してください。")
                          : tr(u8"出力ファイルへの書き込みに失敗しました (ディスク容量を確認してください)");
    }

private:
    juce::TemporaryFile                      temp;                 // 残っていれば、最後に消える (writer より後)
    juce::FileOutputStream*                  stream { nullptr };   // writer の持ち物
    bool                                     wasWritten { false };
    std::unique_ptr<juce::AudioFormatWriter> writer;

    JUCE_DECLARE_NON_COPYABLE(SoundFileWriter)
};
