// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "AudioFileImporter.h"
#include "RawWav.h"
#include "WavFileWriter.h"
#include "CDSPResampler.h"  // r8brain (header-only)

namespace
{
// ファイルの大きさから見てあり得る、最大の長さ (サンプル)。
// 壊れたファイルは数百バイトでも「何時間」と名乗れ、リーダーは実際の終わりを過ぎても無音を返すため、
// そのまま変換すると終わらずディスクを埋める。1 バイトあたりのサンプル数 (全チャンネル合計) は、
// 圧縮した音声でも 64 ほど・非圧縮は 1 以下なので、正しいファイルはこの上限に掛からない
juce::int64 longestPossible(const juce::File& file, int channels)
{
    return (juce::int64) ((double) juce::jmax((juce::int64) 1, file.getSize()) * 512.0 / channels);
}

// 残すタグ: RIFF の LIST-INFO (曲名・作者など) だけ。名前は必ず 4 文字の英大文字か数字。
// テンポ・ループ・制作情報 (bext / iXML / smpl など) の名前はどれもこの形にならないので、新しい種類が増えても残らない
bool isInfoTag(const juce::String& key)
{
    return key.length() == 4 && key.containsOnly("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789");
}

// 三角分布のディザ (24bit の 1 目盛り分)
void addDither(juce::AudioBuffer<float>& audio, juce::Random& random)
{
    constexpr float step = 1.0f / (float) (1 << 23);
    for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        for (int i = 0; i < audio.getNumSamples(); ++i)
            audio.addSample(ch, i, (random.nextFloat() - random.nextFloat()) * step);
}

// レートを変えて書く
bool resample(juce::AudioFormatReader& reader, const juce::File& dst, double rate, int bits, FileJob& job)
{
    constexpr int block = 4096;
    const int channels = (int) reader.numChannels;
    WavFileWriter out(dst, { rate, channels, bits, bits == 32, {} });

    std::vector<std::unique_ptr<r8b::CDSPResampler24>> resamplers;
    for (int ch = 0; ch < channels; ++ch)
        resamplers.push_back(std::make_unique<r8b::CDSPResampler24>(reader.sampleRate, rate, block));

    juce::AudioBuffer<float> in(channels, block), converted;
    std::vector<double>      samples((size_t) block);
    juce::Random             random;
    const auto total = (juce::int64) ((double) reader.lengthInSamples * rate / reader.sampleRate);
    for (juce::int64 position = 0, written = 0; written < total; position += block)
    {
        if (! job.step((double) written / (double) total)) return false;

        // ファイルの終わりの後は 0 を送って、変換器の中に残っている分を取り出す
        const int available = (int) juce::jlimit((juce::int64) 0, (juce::int64) block, reader.lengthInSamples - position);
        const int feed      = available > 0 ? available : block;
        in.clear();
        if (available > 0) reader.read(&in, 0, available, position, true, true);

        int made = 0;
        for (int ch = 0; ch < channels; ++ch)
        {
            std::copy_n(in.getReadPointer(ch), feed, samples.begin());
            double* result = nullptr;
            const int count = resamplers[(size_t) ch]->process(samples.data(), feed, result);
            if (ch == 0)   // 出てくる数はどのチャンネルも同じ
            {
                made = (int) juce::jmin((juce::int64) count, total - written);
                converted.setSize(channels, juce::jmax(0, made), false, false, true);
            }
            for (int i = 0; i < made; ++i) converted.setSample(ch, i, (float) result[i]);
        }
        if (made <= 0 && available <= 0) break;   // もう出てこない
        if (made <= 0) continue;
        if (bits == 24) addDither(converted, random);
        if (! out.write(converted)) return job.failWriting();
        written += made;
    }
    return out.finish() || job.failWriting();
}
}

juce::File AudioFileImporter::getDefaultCacheFolder()
{
    auto f = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                .getChildFile("Utawave").getChildFile("Cache");
    f.createDirectory();
    return f;
}

juce::File AudioFileImporter::getCacheFolder() const
{
    if (! getCacheFolderCb) return getDefaultCacheFolder();
    auto f = getCacheFolderCb();
    f.createDirectory();
    return f;
}

AudioFileImporter::Result AudioFileImporter::importFile(const juce::File& src, double projectRate, int outputBits,
                                                        std::function<bool(double)> onProgress)
{
    jassert(outputBits == 24 || outputBits == 32);
    Result r;
    FileJob job { std::move(onProgress) };
    r.success      = convert(src, projectRate, outputBits == 24 ? 24 : 32, job, r);
    r.cancelled    = job.cancelled;
    r.errorMessage = job.error;
    return r;
}

bool AudioFileImporter::convert(const juce::File& src, double projectRate, int outputBits, FileJob& job, Result& r)
{
    if (! src.existsAsFile()) return job.failMissing();
    const auto differs = [projectRate](double rate) { return std::abs(rate - projectRate) >= 0.01; };

    // そのままでは正しく読めないファイルは、先に普通の WAV に直す
    juce::File working = src;
    const juce::ScopeGuard removeWorking { [&] { if (working != src && working != r.file) working.deleteFile(); } };
    const auto header = RawWav::readHeader(src);
    if (const bool decode = needsDecoding(src); decode || header.needsRewrite())
    {
        double rate = header.sampleRate;
        if (decode)
        {
            const std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(src));
            if (reader == nullptr) return job.failUnreadable();
            rate = reader->sampleRate;
        }
        // クリップの名前になるので、元の名前を残す
        working = getCacheFolder().getChildFile(juce::File::createLegalFileName(src.getFileNameWithoutExtension() + ".wav"))
                                  .getNonexistentSibling();
        const double half = differs(rate) ? 0.5 : 1.0;   // 後でレートの変換が続くなら、進み具合の半分を残す
        job.setPart(0.0, half);
        if (! (decode ? decodeToWav(src, working, job) : RawWav::rewrite(src, working, job))) return false;
        job.setPart(half, 1.0);
    }

    const std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(working));
    if (reader == nullptr) return job.failUnreadable();
    if (reader->lengthInSamples <= 0) return job.failEmpty();   // 0 秒のクリップは描画や再生の計算を壊す
    const int channels = (int) reader->numChannels;
    if (! WavFileWriter::accepts(channels, reader->sampleRate) || reader->lengthInSamples > longestPossible(working, channels))
        return job.failUnreadable();

    r.sampleRate  = reader->sampleRate;
    r.numChannels = channels;
    r.durationSec = (double) reader->lengthInSamples / reader->sampleRate;
    if (differs(reader->sampleRate))
    {
        const auto name = src.getFileNameWithoutExtension()
                        + "_" + juce::String((int) projectRate) + "Hz_" + juce::String(juce::Time::currentTimeMillis()) + ".wav";
        const auto dst = getCacheFolder().getChildFile(juce::File::createLegalFileName(name));
        if (! resample(*reader, dst, projectRate, outputBits, job)) return false;
        r.file       = dst;
        r.sampleRate = projectRate;
    }
    else
        r.file = working;
    r.wasResampled = r.file != src;
    return true;
}

bool AudioFileImporter::needsDecoding(const juce::File& src)
{
    // 「WAV / AIFF 以外」で決める (OS が読める形式が増えても漏れない)
    return ! src.hasFileExtension("wav;aif;aiff");
}

bool AudioFileImporter::decodeToWav(const juce::File& src, const juce::File& dst, FileJob& job)
{
    const std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(src));
    if (reader == nullptr) return job.failUnreadable();
    if (reader->lengthInSamples <= 0) return job.failEmpty();
    const int channels = (int) reader->numChannels;
    if (! WavFileWriter::accepts(channels, reader->sampleRate)) return job.failUnreadable();

    constexpr int block = 4096;
    WavFileWriter out(dst, { reader->sampleRate, channels, 32, true, {} });
    juce::AudioBuffer<float> audio(channels, block);
    const auto total = juce::jmin(reader->lengthInSamples, juce::jmax((juce::int64) block, longestPossible(src, channels)));
    juce::int64 position = 0;
    while (position < total)   // 前から順に読む (圧縮した音源は、位置を戻すと正確に読めない)
    {
        if (! job.step((double) position / (double) total)) return false;
        const int n = (int) juce::jmin((juce::int64) block, total - position);
        audio.clear();
        if (! reader->read(&audio, 0, n, position, true, true)) break;   // 名乗った長さより短い: 読めた所まで
        if (! out.write(audio, 0, n)) return job.failWriting();
        position += n;
    }
    if (position == 0) return job.failUnreadable();   // 1 つも読めないファイルを、無音のクリップにしない
    return out.finish() || job.failWriting();
}

bool AudioFileImporter::copyStrippingMetadata(const juce::File& src, const juce::File& dst, FileJob& job)
{
    if (! src.existsAsFile()) return job.failMissing();
    auto in = src.createInputStream();
    if (in == nullptr || ! src.hasFileExtension("wav")) return job.failUnreadable();
    const std::unique_ptr<juce::AudioFormatReader> reader(juce::WavAudioFormat().createReaderFor(in.release(), true));
    if (reader == nullptr) return job.failUnreadable();

    WavFileWriter::Format format { reader->sampleRate, (int) reader->numChannels, (int) reader->bitsPerSample, reader->usesFloatingPointData, {} };
    for (auto& key : reader->metadataValues.getAllKeys())
        if (isInfoTag(key)) format.tags[key] = reader->metadataValues[key];
    WavFileWriter out(dst, format);

    constexpr int block = 65536;
    juce::AudioBuffer<float> audio(format.channels, block);
    const auto total = reader->lengthInSamples;
    for (juce::int64 position = 0; position < total; position += block)
    {
        const int n = (int) juce::jmin((juce::int64) block, total - position);
        reader->read(&audio, 0, n, position, true, true);
        if (! out.write(audio, 0, n)) return job.failWriting();
        if (! job.step((double) (position + n) / (double) total)) return false;
    }
    return out.finish() || job.failWriting();
}
