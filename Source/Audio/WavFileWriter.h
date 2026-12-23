// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

// WAV ファイルを書く。finish() が済むまでは「<名前>.tmp」に書き、途中でやめたら消す
// (書きかけのファイルが、完成したものとして使われないように)
class WavFileWriter
{
public:
    struct Format
    {
        double sampleRate { 0.0 };
        int    channels { 0 };
        int    bits { 32 };
        bool   isFloat { true };
        std::unordered_map<juce::String, juce::String> tags;
    };

    WavFileWriter(const juce::File& f, const Format& format)
        : file(f), temp(f.getSiblingFile(f.getFileName() + ".tmp"))
    {
        if (! accepts(format.channels, format.sampleRate)) return;
        temp.deleteFile();
        auto out = std::make_unique<juce::FileOutputStream>(temp);
        if (! out->openedOk()) return;
        stream = out.get();
        using SF = juce::AudioFormatWriterOptions::SampleFormat;
        std::unique_ptr<juce::OutputStream> base = std::move(out);
        writer = juce::WavAudioFormat().createWriterFor(base, juce::AudioFormatWriterOptions{}
                     .withSampleRate(format.sampleRate).withNumChannels(format.channels).withBitsPerSample(format.bits)
                     .withSampleFormat(format.isFloat ? SF::floatingPoint : SF::integral).withMetadataValues(format.tags));
    }
    ~WavFileWriter()
    {
        writer.reset();
        temp.deleteFile();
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
        if (! isOpen() || ! writer->flush()) return false;
        stream->flush();
        const bool ok = stream->getStatus().wasOk();
        writer.reset();
        return ok && temp.moveFileTo(file);
    }

private:
    const juce::File                         file, temp;
    juce::FileOutputStream*                  stream { nullptr };   // writer の持ち物
    std::unique_ptr<juce::AudioFormatWriter> writer;

    JUCE_DECLARE_NON_COPYABLE(WavFileWriter)
};
