// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — AudioFileImporter のユニットテスト (メタデータ除去 / 自動リサンプル)
//
// 他 DAW が埋め込んだテンポ・ループ・各種メタデータがプロジェクトに流入するのを防ぐ中核保証。
//   copyStrippingMetadata:
//     ・bext (bwav*) を除去 / iXML・ASWG (tempo/timeSig/inKey/IXML_VERSION 等) を除去 /
//       smpl ループ (Loop*) を除去 / 無害な LIST-INFO (IART/ICMT 等) は残す
//     ・サンプルはビット完全保持 / ビット深度・ch・SR・float-int を保持
//     ・非 WAV / 欠損ファイルはエラー
//   importFile:
//     ・SR 一致は元ファイルへ短絡 (コピーなし) / 44.1k→48k は wasResampled=true・尺/SR/ch を保つ
//     ・欠損ファイルは success=false
//   圧縮フォーマットのデコード変換 (needsDecodeTranscode / decodeToWav):
//     ・MP3/FLAC 等は SR 一致でも 32bit float WAV へ変換して返す (wasResampled=true)。
//       OS デコーダのシークが sample-accurate でなく再生ズレになるため (「オケが滑る」報告)
//     ・FLAC はロスレスなのでサンプル一致 / MP3 は周波数・振幅・尺で検証 (lossy)
//     ・デコード中のキャンセル / デコード→リサンプル連結の進捗単調性
//
// 注意: iXML/ASWG のメタデータキーは JUCE では "aswg" プレフィックスではなく実タグ名
// ("tempo" 等) で入る (juce_WavAudioFormat.cpp の IXMLChunk)。本テストはその実キーが
// 確実に除去されることを契約として固定する。
// AudioFormatManager は runTest ローカル。expect は ASCII。

#include <JuceHeader.h>
#include <cmath>
#include <cstring>
#include "../Source/Audio/AudioFileImporter.h"
#include "../Source/Audio/RawWav.h"
#include "../Source/Audio/SoundFileWriter.h"
#include "../Source/Audio/AudioImport.h"
#include "../Source/Audio/LufsMeter.h"
#include "../Source/Export/Mp3EncoderWriter.h"

namespace
{
// 常に read 失敗を返す AudioFormatReader (破損 / 途中でエラーを返す OS デコーダの模擬)。
// createReaderFor は成功し lengthInSamples>0 を報告するが read が false = 1 サンプルも
// デコードできない状況を決定論的に作る (decodeToWav の pos<=0 ガードの回帰テスト。
// 実ファイルの破損はコーデック依存で挙動が不安定なため、専用フォーマットで再現する)。
struct FailingAudioReader : public juce::AudioFormatReader
{
    FailingAudioReader (juce::InputStream* in) : juce::AudioFormatReader (in, "Failing")
    {
        sampleRate            = 48000.0;
        bitsPerSample         = 16;
        lengthInSamples       = 48000;   // 1 秒あると偽って報告する (>0 でガードを通す)
        numChannels           = 1;
        usesFloatingPointData = false;
    }
    bool readSamples (int* const*, int, int, juce::int64, int) override { return false; }
};

struct FailingAudioFormat : public juce::AudioFormat
{
    FailingAudioFormat() : juce::AudioFormat ("Failing", ".fail") {}
    juce::Array<int> getPossibleSampleRates() override { return {}; }
    juce::Array<int> getPossibleBitDepths()  override { return {}; }
    bool canDoStereo() override { return false; }
    bool canDoMono()   override { return true; }
    juce::AudioFormatReader* createReaderFor (juce::InputStream* sourceStream,
                                              bool /*deleteStreamIfOpeningFails*/) override
    {
        return new FailingAudioReader (sourceStream);   // reader が stream を所有
    }
    std::unique_ptr<juce::AudioFormatWriter> createWriterFor (
        std::unique_ptr<juce::OutputStream>&, const juce::AudioFormatWriterOptions&) override
    { return {}; }
};

class AudioFileImporterTests : public juce::UnitTest
{
public:
    AudioFileImporterTests() : juce::UnitTest("AudioFileImporter") {}

    juce::File dir;

    // 既知サンプル + メタデータの整数 PCM WAV を書く (bits=16/24)。
    juce::File writeWavInt(const juce::String& name, double sr, int ch, int bits,
                           double secs, const juce::StringPairArray& meta)
    {
        auto f = dir.getChildFile(name);
        f.deleteFile();
        std::unique_ptr<juce::OutputStream> os(f.createOutputStream());
        if (os == nullptr) return {};
        juce::WavAudioFormat wav;
        auto opts = juce::AudioFormatWriterOptions{}.withSampleRate(sr).withNumChannels(ch).withBitsPerSample(bits);
        for (const auto& key : meta.getAllKeys())
            opts = opts.withMetadata(key, meta[key]);
        auto w = wav.createWriterFor(os, opts);
        if (w == nullptr) return {};
        const int n = (int) (sr * secs);
        juce::AudioBuffer<float> buf(ch, n);
        for (int c = 0; c < ch; ++c)
            for (int i = 0; i < n; ++i)
                buf.setSample(c, i,
                    (float) (0.3 * std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * i / sr)));
        w->writeFromAudioSampleBuffer(buf, 0, n);
        return f;
    }

    // 64bit WAV (Float64 / 64bit PCM) を手書きで書く。JUCE の WavAudioFormat は 64bit を
    // 書けないため (writer も 8/16/24/32 のみ)、RIFF を直接組む。サンプルは LE で並べる
    // (juce::OutputStream の writeInt/Short/Int64 は LE)。
    juce::File writeWav64(const juce::String& name, double sr, int ch, double secs, bool asInt64)
    {
        auto f = dir.getChildFile(name);
        f.deleteFile();
        juce::FileOutputStream os(f);
        if (!os.openedOk()) return {};

        const int bits        = 64;
        const int blockAlign  = ch * bits / 8;
        const int byteRate    = (int) (sr * blockAlign);
        const int n           = (int) (sr * secs);
        const int dataBytes   = n * blockAlign;

        auto w4 = [&os](const char* s) { os.write(s, 4); };
        w4("RIFF"); os.writeInt(36 + dataBytes); w4("WAVE");
        w4("fmt "); os.writeInt(16);
        os.writeShort((short) (asInt64 ? 1 : 3));   // 1=PCM / 3=IEEE float
        os.writeShort((short) ch);
        os.writeInt((int) sr);
        os.writeInt(byteRate);
        os.writeShort((short) blockAlign);
        os.writeShort((short) bits);
        w4("data"); os.writeInt(dataBytes);

        for (int i = 0; i < n; ++i)
            for (int c = 0; c < ch; ++c)
            {
                const double s = 0.3 * std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * i / sr)
                                     * (c == 0 ? 1.0 : 0.5);   // R は半分にして ch 独立性も確認
                if (asInt64)
                    os.writeInt64((juce::int64) std::llround(s * 9223372036854775807.0));
                else
                {
                    juce::uint64 bitsv;
                    std::memcpy(&bitsv, &s, sizeof(bitsv));   // double のビットパターンを LE で書く
                    os.writeInt64((juce::int64) bitsv);
                }
            }
        os.flush();
        return f;
    }

    // 440Hz 正弦波の MP3 を内蔵 LAME で書く (モノ・振幅 0.5)。OS 非依存でテストソースを作れる。
    juce::File writeMp3(const juce::String& name, double sr, double secs)
    {
        auto f = dir.getChildFile(name);
        f.deleteFile();
        const int n = (int) (sr * secs);
        juce::AudioBuffer<float> buf(1, n);
        for (int i = 0; i < n; ++i)
            buf.setSample(0, i,
                (float) (0.5 * std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * i / sr)));
        juce::String err;
        if (! Mp3EncoderWriter::encodeBuffer(buf, sr, 192, f, &err)) return {};
        return f;
    }

    // 440Hz 正弦波の FLAC を書く (JUCE 内蔵 writer・24bit・ロスレスなのでサンプル検証に使う)。
    juce::File writeFlac(const juce::String& name, double sr, int ch, double secs)
    {
        auto f = dir.getChildFile(name);
        f.deleteFile();
        std::unique_ptr<juce::OutputStream> os(f.createOutputStream());
        if (os == nullptr) return {};
        juce::FlacAudioFormat flac;
        auto w = flac.createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(sr).withNumChannels(ch).withBitsPerSample(24));
        if (w == nullptr) return {};
        const int n = (int) (sr * secs);
        juce::AudioBuffer<float> buf(ch, n);
        for (int c = 0; c < ch; ++c)
            for (int i = 0; i < n; ++i)
                buf.setSample(c, i,
                    (float) (0.3 * std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * i / sr)));
        w->writeFromAudioSampleBuffer(buf, 0, n);
        return f;
    }

    // 440Hz 正弦波の Opus を書く (JUCE 内蔵 writer・Opus は常に 48k で格納される lossy)。
    juce::File writeOpus(const juce::String& name, double sr, double secs)
    {
        auto f = dir.getChildFile(name);
        f.deleteFile();
        std::unique_ptr<juce::OutputStream> os = f.createOutputStream();
        if (os == nullptr) return {};
        juce::OpusAudioFormat opus;
        auto w = opus.createWriterFor(os, juce::AudioFormatWriterOptions{}
                                              .withSampleRate(sr)
                                              .withNumChannels(1)
                                              .withBitsPerSample(32));
        if (w == nullptr) return {};
        const int n = (int) (sr * secs);
        juce::AudioBuffer<float> buf(1, n);
        for (int i = 0; i < n; ++i)
            buf.setSample(0, i,
                (float) (0.5 * std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * i / sr)));
        w->writeFromAudioSampleBuffer(buf, 0, n);
        return f;
    }

    // 正方向ゼロ交差から支配的周波数を推定 (窓の開始位相に依らない)
    static double estimateFreq(const juce::AudioBuffer<float>& s, int start, int count, double sr)
    {
        int crossings = 0;
        for (int i = start + 1; i < start + count; ++i)
            if (s.getSample(0, i - 1) <= 0.0f && s.getSample(0, i) > 0.0f) ++crossings;
        return (double) crossings / ((double) count / sr);
    }

    struct Loaded
    {
        bool ok { false };
        juce::StringPairArray meta;
        int bits { 0 }, channels { 0 };
        double sampleRate { 0.0 };
        bool isFloat { false };
        juce::int64 length { 0 };
        juce::AudioBuffer<float> samples;
    };

    Loaded readBack(juce::AudioFormatManager& fmt, const juce::File& f)
    {
        Loaded L;
        std::unique_ptr<juce::AudioFormatReader> r(fmt.createReaderFor(f));
        if (!r) return L;
        L.ok = true;
        L.meta = r->metadataValues;
        L.bits = (int) r->bitsPerSample;
        L.channels = (int) r->numChannels;
        L.sampleRate = r->sampleRate;
        L.isFloat = r->usesFloatingPointData;
        L.length = r->lengthInSamples;
        L.samples.setSize((int) r->numChannels, (int) r->lengthInSamples);
        r->read(&L.samples, 0, (int) r->lengthInSamples, 0, true, true);
        return L;
    }

    void runTest() override
    {
        dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("UtawaveImporterTests");
        dir.deleteRecursively(); dir.createDirectory();
        juce::AudioFormatManager fmt; fmt.registerBasicFormats();

        testStripRemovesRiskyKeepsHarmless(fmt);
        testStripPreservesSamplesAndFormat(fmt);
        testStripGuards(fmt);
        testImportSampleRateMatchShortCircuits(fmt);
        testImportResamples(fmt);
        testImportProgressAndCancel(fmt);
        testImportMissingFile(fmt);
        testAudioImport(fmt);
        testImport64BitWav(fmt);
        testDecodeTranscodeMp3(fmt);
        testDecodeTranscodeFlacAndResampleChain(fmt);
        testDecodeTranscodeOpus(fmt);
        testDecodeTranscodeErrorPaths(fmt);
        testImplausibleHeaderLength(fmt);
        testWavDeclaredLengthRepair(fmt);
        testRawWavFormats(fmt);
        testSoundFileWriter(fmt);
        testStripCopyProgressAndCancel(fmt);
        testRepairThenResample(fmt);

        dir.deleteRecursively();
    }

    // ── bext + iXML/ASWG + smpl ループを除去し、無害な LIST-INFO は残す ──
    void testStripRemovesRiskyKeepsHarmless(juce::AudioFormatManager& fmt)
    {
        beginTest("copyStrippingMetadata removes bext/iXML/smpl metadata, keeps LIST-INFO");
        juce::StringPairArray meta;
        meta.set("bwav description", "Recorded in another DAW");   // bext
        meta.set("bwav originator",  "OtherDAW");                  // bext
        meta.set("tempo",   "128");                                // iXML / ASWG (テンポ流入の本命)
        meta.set("timeSig", "4/4");                                // iXML / ASWG
        meta.set("inKey",   "Am");                                 // iXML / ASWG
        meta.set("NumSampleLoops", "1");                           // smpl
        meta.set("Loop0Start", "1000");                            // smpl ループ点
        meta.set("Loop0End",   "2000");                            // smpl ループ点
        meta.set("IART", "TestArtist");                            // LIST-INFO (無害・残す)
        meta.set("ICMT", "a friendly comment");                    // LIST-INFO (無害・残す)

        auto src = writeWavInt("meta_src.wav", 48000.0, 1, 24, 1.0, meta);
        expect(src.existsAsFile(), "source written");

        // セットアップ健全性: ソースが実際に risky キーを保持していること (でないと偽の合格になる)
        auto before = readBack(fmt, src);
        expect(before.ok, "source readable");
        expect(before.meta.containsKey("bwav description"), "source carries bext");
        expect(before.meta.containsKey("tempo"), "source carries iXML/ASWG tempo");
        expect(before.meta.containsKey("IART"), "source carries LIST-INFO artist");

        AudioFileImporter importer(fmt);
        FileJob job;
        auto dst = dir.getChildFile("meta_dst.wav");
        const bool okStrip = importer.copyStrippingMetadata(src, dst, job);
        expect(okStrip, ("copyStrippingMetadata succeeds: " + job.error).toRawUTF8());

        auto after = readBack(fmt, dst);
        expect(after.ok, "stripped file readable");

        // risky メタデータは全て消えていること
        bool anyBext = false, anyLoop = false;
        for (const auto& k : after.meta.getAllKeys())
        {
            if (k.startsWithIgnoreCase("bwav")) anyBext = true;
            if (k.startsWithIgnoreCase("loop")) anyLoop = true;
        }
        expect(!anyBext, "no bext (bwav*) keys remain");
        expect(!anyLoop, "no smpl loop (Loop*) keys remain");
        expect(!after.meta.containsKey("tempo"),        "iXML/ASWG tempo removed");
        expect(!after.meta.containsKey("timeSig"),      "iXML/ASWG timeSig removed");
        expect(!after.meta.containsKey("inKey"),        "iXML/ASWG inKey removed");
        expect(!after.meta.containsKey("IXML_VERSION"), "iXML version sentinel removed");

        // 無害な LIST-INFO は残す
        expect(after.meta.getValue("IART", "") == "TestArtist", "LIST-INFO artist preserved");
        expect(after.meta.getValue("ICMT", "") == "a friendly comment", "LIST-INFO comment preserved");
    }

    // ── サンプルはビット完全保持・フォーマット (bits/ch/SR/float-int) を保持 ──
    void testStripPreservesSamplesAndFormat(juce::AudioFormatManager& fmt)
    {
        beginTest("copyStrippingMetadata preserves samples bit-for-bit and the format");
        juce::StringPairArray meta;
        meta.set("bwav description", "strip me");
        // 24bit モノ
        auto src = writeWavInt("fmt24_src.wav", 44100.0, 1, 24, 0.5, meta);
        AudioFileImporter importer(fmt);
        FileJob job;
        auto dst = dir.getChildFile("fmt24_dst.wav");
        expect(importer.copyStrippingMetadata(src, dst, job), "strip ok (24bit mono)");

        auto a = readBack(fmt, src);
        auto b = readBack(fmt, dst);
        expect(a.ok && b.ok, "both readable");
        expect(b.bits == 24, "bit depth preserved (24)");
        expect(b.channels == 1, "channel count preserved (mono)");
        expect(std::abs(b.sampleRate - 44100.0) < 0.01, "sample rate preserved (44100)");
        expect(b.isFloat == a.isFloat, "float/int flag preserved");
        expect(b.length == a.length, "sample count preserved");

        // サンプル一致 (同一 24bit エンコードなので完全一致)
        bool identical = (a.length == b.length && a.channels == b.channels);
        if (identical)
            for (int c = 0; c < a.channels && identical; ++c)
                for (int i = 0; i < (int) a.length; ++i)
                    if (a.samples.getSample(c, i) != b.samples.getSample(c, i)) { identical = false; break; }
        expect(identical, "samples are bit-identical after stripping");

        // ステレオ 16bit でも format 保持
        juce::StringPairArray meta2;
        meta2.set("tempo", "90");
        auto srcS = writeWavInt("fmt16_src.wav", 48000.0, 2, 16, 0.3, meta2);
        auto dstS = dir.getChildFile("fmt16_dst.wav");
        expect(importer.copyStrippingMetadata(srcS, dstS, job), "strip ok (16bit stereo)");
        auto bs = readBack(fmt, dstS);
        expect(bs.ok && bs.bits == 16 && bs.channels == 2,
               "16bit stereo format preserved");
    }

    // ── 非 WAV / 欠損はエラーで false ──
    void testStripGuards(juce::AudioFormatManager& fmt)
    {
        beginTest("copyStrippingMetadata: non-WAV and missing source return false");
        AudioFileImporter importer(fmt);
        FileJob job;

        auto notWav = dir.getChildFile("x.aiff");
        notWav.replaceWithText("not really aiff");   // existsAsFile, but extension != wav
        expect(!importer.copyStrippingMetadata(notWav, dir.getChildFile("o1.wav"), job),
               "non-WAV source returns false");
        expect(job.error.isNotEmpty(), "error message set for non-WAV");

        expect(!importer.copyStrippingMetadata(dir.getChildFile("nope.wav"),
                                               dir.getChildFile("o2.wav"), job),
               "missing source returns false");
    }

    // ── importFile: SR 一致なら元ファイルへ短絡 (コピーしない) ──
    void testImportSampleRateMatchShortCircuits(juce::AudioFormatManager& fmt)
    {
        beginTest("importFile: matching sample rate short-circuits to the source file");
        juce::StringPairArray meta;
        auto src = writeWavInt("sr48.wav", 48000.0, 1, 24, 0.5, meta);
        AudioFileImporter importer(fmt);
        auto r = importer.importFile(src, 48000.0);
        expect(r.success, "import succeeds");
        expect(!r.wasResampled, "no resample when SR matches");
        expect(r.file == src, "returns the source file unchanged");
        expect(std::abs(r.sampleRate - 48000.0) < 0.01, "reports source sample rate");
        expect(r.numChannels == 1, "reports channel count");
    }

    // ── importFile: 44.1k→48k リサンプルでキャッシュ生成・尺/SR/ch 保持 ──
    void testImportResamples(juce::AudioFormatManager& fmt)
    {
        beginTest("importFile: 44.1k -> 48k resamples into cache, preserves duration/SR/channels");
        auto cache = dir.getChildFile("cache");
        cache.deleteRecursively(); cache.createDirectory();

        juce::StringPairArray meta;
        auto src = writeWavInt("sr44.wav", 44100.0, 1, 24, 1.0, meta);
        AudioFileImporter importer(fmt);
        importer.getCacheFolderCb = [cache] { return cache; };

        auto r = importer.importFile(src, 48000.0);
        expect(r.success, "resample import succeeds");
        expect(r.wasResampled, "wasResampled is true");
        expect(r.file != src, "returns a new cache file, not the source");
        expect(r.file.getParentDirectory() == cache, "cache file lives in the cache folder");
        expect(std::abs(r.sampleRate - 48000.0) < 0.01, "reports project sample rate (48000)");
        expect(r.numChannels == 1, "channel count preserved");
        expect(std::abs(r.durationSec - 1.0) < 0.02, "duration in seconds preserved (~1.0s)");

        // 生成ファイルが実際に 48k で約 1 秒であること
        auto out = readBack(fmt, r.file);
        expect(out.ok, "cache file readable");
        expect(std::abs(out.sampleRate - 48000.0) < 0.01, "cache file is 48000 Hz");
        expect(std::abs((double) out.length - 48000.0) < 600.0,
               "cache file is ~48000 samples (~1.0s, allowing resampler latency)");
    }

    // ── importFile: onProgress がリサンプル中に報告される / false で中断 ──
    void testImportProgressAndCancel(juce::AudioFormatManager& fmt)
    {
        beginTest("importFile: onProgress is reported during resample and returning false cancels");
        auto cache = dir.getChildFile("cache_prog");
        cache.deleteRecursively(); cache.createDirectory();
        juce::StringPairArray meta;
        auto src = writeWavInt("prog44.wav", 44100.0, 1, 24, 1.0, meta);
        AudioFileImporter importer(fmt);
        importer.getCacheFolderCb = [cache] { return cache; };

        // 進捗が報告され、[0,1] 内で非減少
        std::vector<double> seen;
        auto r = importer.importFile(src, 48000.0, 32,
                                     [&seen](double p) { seen.push_back(p); return true; });
        expect(r.success && r.wasResampled, "resample succeeds with a progress callback");
        expect(!seen.empty(), "onProgress was called at least once during resample");
        bool inRange = true, monotonic = true;
        for (size_t i = 0; i < seen.size(); ++i)
        {
            if (seen[i] < 0.0 || seen[i] > 1.0) inRange = false;
            if (i > 0 && seen[i] < seen[i - 1] - 1.0e-9) monotonic = false;
        }
        expect(inRange, "progress values stay within [0,1]");
        expect(monotonic, "progress is non-decreasing");

        // false を返すと中断 (success=false / cancelled=true / 出力ファイル無し)
        auto before = cache.getNumberOfChildFiles(juce::File::findFiles);
        auto r2 = importer.importFile(src, 48000.0, 32, [](double) { return false; });
        expect(!r2.success && r2.cancelled, "returning false cancels (success=false, cancelled=true)");
        expect(cache.getNumberOfChildFiles(juce::File::findFiles) == before,
               "cancelled import leaves no new cache file");
    }

    // ── 64bit WAV (Float64 / 64bit PCM) を 32bit float へ変換して取り込む ──
    // JUCE の WavAudioFormat は 64bit を読めない (createReaderFor が bitsPerSample>32 で nullptr)。
    // peek / transcode の純関数と、importFile の統合 (SR一致変換 + リサンプル) を検証する。
    void testImport64BitWav(juce::AudioFormatManager& fmt)
    {
        beginTest("64-bit WAV: peek + transcode to 32f, and importFile integration");

        auto src64 = writeWav64("f64.wav", 48000.0, 2, 0.5, /*asInt64*/ false);
        expect(src64.existsAsFile(), "64-bit float source written");

        // peekWavFormat: ヘッダを正しく読む
        auto info = RawWav::readHeader(src64);
        expect(info.ok, "peek parses 64-bit WAV header");
        expect(info.bits == 64, "peek reports 64 bits");
        expect(info.isFloat, "peek reports float");
        expect(info.channels == 2, "peek reports stereo");
        expect(std::abs(info.sampleRate - 48000.0) < 0.01, "peek reports 48000 Hz");

        // needsHighBitTranscode: 64bit は true / 通常の 24bit は false
        expect(info.needsRewrite(), "64-bit needs transcode");
        auto src24 = writeWavInt("not64.wav", 48000.0, 1, 24, 0.2, {});
        expect(!RawWav::readHeader(src24).needsRewrite(), "24-bit does not need transcode");

        // transcodeHighBitWavToFloat: 32f になり、サンプルが一致する
        auto conv = dir.getChildFile("f64_to_f32.wav");
        FileJob job;
        expect(RawWav::rewrite(src64, conv, job),
               ("transcode succeeds: " + job.error).toRawUTF8());
        auto out = readBack(fmt, conv);
        expect(out.ok, "transcoded file readable");
        expect(out.bits == 32 && out.isFloat, "transcoded file is 32-bit float");
        expect(out.channels == 2, "channels preserved");
        expect(std::abs(out.sampleRate - 48000.0) < 0.01, "sample rate preserved");
        const int expN = (int) (48000.0 * 0.5);
        expect(std::abs((double) out.length - expN) < 2.0, "sample count preserved");

        bool samplesMatch = (out.length >= expN);
        for (int i = 0; i < expN && samplesMatch; ++i)
        {
            const double ref = 0.3 * std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * i / 48000.0);
            if (std::abs(out.samples.getSample(0, i) - (float) ref) > 1.0e-4) samplesMatch = false;
            if (std::abs(out.samples.getSample(1, i) - (float) (ref * 0.5)) > 1.0e-4) samplesMatch = false;
        }
        expect(samplesMatch, "transcoded samples match the 64-bit source (both channels)");

        // 64bit 符号付き PCM も変換できる
        auto srcI64 = writeWav64("i64.wav", 48000.0, 1, 0.2, /*asInt64*/ true);
        auto convI  = dir.getChildFile("i64_to_f32.wav");
        expect(RawWav::rewrite(srcI64, convI, job),
               ("64-bit PCM transcode succeeds: " + job.error).toRawUTF8());
        auto outI = readBack(fmt, convI);
        expect(outI.ok && outI.bits == 32 && outI.isFloat, "64-bit PCM -> 32f readable");
        expect(outI.length > 0 && outI.samples.getMagnitude(0, 0, (int) outI.length) > 0.05,
               "64-bit PCM transcode is non-silent");

        // importFile 統合 (SR 一致): 変換物を返し wasResampled=true (Audio/ へ移して消す扱い)
        auto cache = dir.getChildFile("cache64");
        cache.deleteRecursively(); cache.createDirectory();
        AudioFileImporter importer(fmt);
        importer.getCacheFolderCb = [cache] { return cache; };

        auto r = importer.importFile(src64, 48000.0);
        expect(r.success, "importFile succeeds for 64-bit at matching SR");
        expect(r.wasResampled, "64-bit transcode is treated like a cache file (wasResampled=true)");
        expect(r.file != src64, "returns the converted file, not the 64-bit source");
        expect(r.numChannels == 2, "importFile reports channel count");
        auto ir = readBack(fmt, r.file);
        expect(ir.ok && ir.bits == 32 && ir.isFloat, "imported 64-bit file is now 32f and readable");

        // importFile 統合 (リサンプル): 48k 64bit -> 44.1k で変換 + リサンプルが連結して動く
        auto r2 = importer.importFile(src64, 44100.0);
        expect(r2.success && r2.wasResampled, "64-bit + resample succeeds");
        auto ir2 = readBack(fmt, r2.file);
        expect(ir2.ok && std::abs(ir2.sampleRate - 44100.0) < 0.01,
               "64-bit resampled output is 44100 Hz");
    }

    // ── 圧縮フォーマット (MP3): SR 一致でも 32f WAV へデコード変換して取り込む ──
    // 圧縮ファイルを元のまま置くと OS デコーダのシークが sample-accurate でなく再生ズレになる
    // (「オケが再生のたびに滑る」報告の回帰テスト)。MP3 は lossy なので内容は周波数/振幅/尺で検証。
    void testDecodeTranscodeMp3(juce::AudioFormatManager& fmt)
    {
        beginTest("compressed import: MP3 at matching SR is decoded to a 32f WAV cache file");

        // needsDecodeTranscode の判定 (拡張子ベースの除外方式)
        expect(AudioFileImporter::needsDecoding(juce::File("/tmp/a.mp3")),  "mp3 needs decode");
        expect(AudioFileImporter::needsDecoding(juce::File("/tmp/a.m4a")),  "m4a needs decode");
        expect(AudioFileImporter::needsDecoding(juce::File("/tmp/a.flac")), "flac needs decode");
        expect(!AudioFileImporter::needsDecoding(juce::File("/tmp/a.wav")),  "wav does not");
        expect(!AudioFileImporter::needsDecoding(juce::File("/tmp/a.aiff")), "aiff does not");
        expect(!AudioFileImporter::needsDecoding(juce::File("/tmp/a.aif")),  "aif does not");

        auto mp3 = writeMp3("sine44.mp3", 44100.0, 1.0);
        expect(mp3.existsAsFile(), "mp3 source written (built-in encoder)");

        auto cache = dir.getChildFile("cache_mp3");
        cache.deleteRecursively(); cache.createDirectory();
        AudioFileImporter importer(fmt);
        importer.getCacheFolderCb = [cache] { return cache; };

        // SR 一致でも元ファイルへ短絡せず、デコード変換した WAV を wasResampled=true で返す
        auto r = importer.importFile(mp3, 44100.0);
        expect(r.success, "mp3 import succeeds at matching SR");
        expect(r.wasResampled, "decoded mp3 is treated like a cache file (wasResampled=true)");
        expect(r.file != mp3, "returns the decoded file, not the mp3 source");
        expect(r.file.hasFileExtension("wav"), "decoded file is a .wav");
        expect(r.file.getParentDirectory() == cache, "decoded file lives in the cache folder");

        auto out = readBack(fmt, r.file);
        expect(out.ok, "decoded file readable");
        expect(out.bits == 32 && out.isFloat, "decoded file is 32-bit float");
        expect(out.channels == 1, "channel count preserved");
        expect(std::abs(out.sampleRate - 44100.0) < 0.01, "sample rate preserved (44100)");
        // MP3 はエンコーダ遅延/パディングで数百〜千サンプル前後する。尺はゆるく検証
        expect(std::abs((double) out.length - 44100.0) < 3000.0,
               "decoded length is ~1.0s (allowing codec delay/padding)");

        // 内容: 中央 0.5 秒の支配的周波数が ~440Hz・振幅が ~0.5 (lossy 許容)
        if (out.ok && out.length > 30000)
        {
            const int start = (int) (out.length / 4);
            const int count = juce::jmin((int) out.length / 2, 22050);
            const double freq = estimateFreq(out.samples, start, count, out.sampleRate);
            expect(std::abs(freq - 440.0) < 6.0, "decoded content is a ~440Hz tone");
            const float mag = out.samples.getMagnitude(0, start, count);
            expect(mag > 0.35f && mag < 0.65f, "decoded amplitude is ~0.5 (lossy tolerance)");
        }

        // デコード中のキャンセル: success=false / cancelled=true / 新規キャッシュファイル無し
        const auto before = cache.getNumberOfChildFiles(juce::File::findFiles);
        auto r2 = importer.importFile(mp3, 44100.0, 32, [](double) { return false; });
        expect(!r2.success && r2.cancelled, "cancelling during decode reports cancelled=true");
        expect(cache.getNumberOfChildFiles(juce::File::findFiles) == before,
               "cancelled decode leaves no new cache file");
    }

    // ── Opus (.opus): 常に 48k でデコードされ、48k プロジェクトは変換のみ / 44.1k はリサンプルへ連結 ──
    void testDecodeTranscodeOpus(juce::AudioFormatManager& fmt)
    {
        beginTest("compressed import: Opus decodes to 32f WAV and chains into resample");

        expect(AudioFileImporter::needsDecoding(juce::File("/tmp/a.opus")), "opus needs decode");

        auto src = writeOpus("sine48.opus", 48000.0, 1.0);
        expect(src.existsAsFile(), "opus source written (built-in encoder)");

        auto cache = dir.getChildFile("cache_opus");
        cache.deleteRecursively(); cache.createDirectory();
        AudioFileImporter importer(fmt);
        importer.getCacheFolderCb = [cache] { return cache; };

        for (double projSr : { 48000.0, 44100.0 })
        {
            auto r = importer.importFile(src, projSr);
            expect(r.success, "opus import succeeds");
            expect(r.wasResampled && r.file != src && r.file.hasFileExtension("wav"),
                   "opus is decoded to a cache .wav");

            auto out = readBack(fmt, r.file);
            expect(out.ok && out.bits == 32 && out.isFloat, "decoded opus is 32-bit float");
            expect(std::abs(out.sampleRate - projSr) < 0.01, "decoded opus is at the project SR");
            // Opus はプリスキップ/パディングで前後する。尺はゆるく検証
            expect(std::abs((double) out.length - projSr) < 0.1 * projSr, "decoded length is ~1.0s");

            if (out.ok && out.length > (juce::int64) (projSr * 0.6))
            {
                const int start = (int) (out.length / 4);
                const int count = (int) (out.length / 2);
                const double freq = estimateFreq(out.samples, start, count, out.sampleRate);
                expect(std::abs(freq - 440.0) < 6.0, "decoded opus content is a ~440Hz tone");
                const float mag = out.samples.getMagnitude(0, start, count);
                expect(mag > 0.35f && mag < 0.65f, "decoded opus amplitude is ~0.5");
            }
        }
    }

    // ── 圧縮フォーマット (FLAC = ロスレス) のサンプル一致 + MP3 のデコード→リサンプル連結 ──
    void testDecodeTranscodeFlacAndResampleChain(juce::AudioFormatManager& fmt)
    {
        beginTest("compressed import: FLAC decodes sample-accurately; decode chains into resample");

        auto cache = dir.getChildFile("cache_flac");
        cache.deleteRecursively(); cache.createDirectory();
        AudioFileImporter importer(fmt);
        importer.getCacheFolderCb = [cache] { return cache; };

        // FLAC はロスレスなので、デコード変換後のサンプルが元の正弦波と一致することを厳密に検証
        auto flac = writeFlac("sine44.flac", 44100.0, 1, 0.5);
        expect(flac.existsAsFile(), "flac source written");
        auto r = importer.importFile(flac, 44100.0);
        expect(r.success && r.wasResampled, "flac import decodes at matching SR");
        expect(r.file.hasFileExtension("wav"), "flac decoded to .wav");

        auto out = readBack(fmt, r.file);
        expect(out.ok && out.bits == 32 && out.isFloat, "flac decoded file is 32f");
        const int expN = (int) (44100.0 * 0.5);
        expect((int) out.length == expN, "flac decoded length is exact (lossless)");
        bool samplesMatch = ((int) out.length == expN);
        for (int i = 0; i < expN && samplesMatch; ++i)
        {
            const double ref = 0.3 * std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * i / 44100.0);
            if (std::abs(out.samples.getSample(0, i) - (float) ref) > 1.0e-4) samplesMatch = false;
        }
        expect(samplesMatch, "flac decoded samples match the source sine (24-bit tolerance)");

        // MP3 44.1k -> 48k プロジェクト: デコード変換とリサンプルが連結して動き、進捗も単調
        auto mp3 = writeMp3("sine44b.mp3", 44100.0, 1.0);
        std::vector<double> seen;
        auto r2 = importer.importFile(mp3, 48000.0, 32,
                                      [&seen](double p) { seen.push_back(p); return true; });
        expect(r2.success && r2.wasResampled, "mp3 decode + resample succeeds");
        auto out2 = readBack(fmt, r2.file);
        expect(out2.ok && std::abs(out2.sampleRate - 48000.0) < 0.01,
               "mp3 resampled output is 48000 Hz");
        expect(std::abs((double) out2.length - 48000.0) < 3300.0,
               "mp3 resampled output is ~1.0s");
        if (out2.ok && out2.length > 30000)
        {
            const double freq = estimateFreq(out2.samples, (int) (out2.length / 4),
                                             juce::jmin((int) out2.length / 2, 24000), out2.sampleRate);
            expect(std::abs(freq - 440.0) < 6.0, "mp3 resampled content is still a ~440Hz tone");
        }
        expect(!seen.empty(), "progress reported across decode + resample");
        bool inRange = true, monotonic = true;
        for (size_t i = 0; i < seen.size(); ++i)
        {
            if (seen[i] < 0.0 || seen[i] > 1.0) inRange = false;
            if (i > 0 && seen[i] < seen[i - 1] - 1.0e-9) monotonic = false;
        }
        expect(inRange && monotonic, "combined progress stays in [0,1] and is non-decreasing");
    }

    // ── 圧縮音源の異常系: 読めない / 空 / デコード 0 サンプルは失敗して後始末する ──
    // 破損音源が無音の空クリップとして無警告で取り込まれないことの回帰テスト
    // (今回の pos<=0 ガードを含む)。エラー時は dst / Cache にゴミを残さない。
    void testDecodeTranscodeErrorPaths(juce::AudioFormatManager& fmt)
    {
        beginTest("compressed import: unreadable / empty / undecodable sources fail cleanly with no leftover files");

        auto cache = dir.getChildFile("cache_err");
        cache.deleteRecursively(); cache.createDirectory();
        AudioFileImporter importer(fmt);
        importer.getCacheFolderCb = [cache] { return cache; };

        // (1) importFile: 中身が不正な .mp3 (デコーダが開けない) → success=false / cancelled=false /
        //     エラー文言あり / Cache にゴミを残さない (compressed 分岐の probe reader が null の経路)
        auto bogus = dir.getChildFile("bogus.mp3");
        bogus.replaceWithText("this is definitely not a valid mp3 stream");
        const auto before = cache.getNumberOfChildFiles(juce::File::findFiles);
        auto r = importer.importFile(bogus, 48000.0);
        expect(!r.success,               "unreadable mp3 import fails");
        expect(!r.cancelled,             "unreadable mp3 is a failure, not a cancel");
        expect(r.errorMessage.isNotEmpty(), "error message set for unreadable mp3");
        expect(cache.getNumberOfChildFiles(juce::File::findFiles) == before,
               "unreadable mp3 leaves no cache file");

        // (2) decodeToWav 直呼び: 読めないソース → false / cancelled は false へ上書き / dst 未生成
        auto dst1 = dir.getChildFile("err_unreadable.wav");
        FileJob job1;
        expect(!importer.decodeToWav(bogus, dst1, job1),
               "decodeToWav fails on an unreadable source");
        expect(!job1.cancelled,             "unreadable source is not a cancel (cancelledOut=false)");
        expect(job1.error.isNotEmpty(),    "error set for unreadable source");
        expect(!dst1.existsAsFile(), "no dst written for unreadable source");

        // (3) decodeToWav 直呼び: 0 サンプルのソース → false ("Empty audio file" ガード) / dst 未生成
        auto empty = writeWavInt("empty0.wav", 48000.0, 1, 24, 0.0, {});
        expect(empty.existsAsFile(), "zero-length source written");
        auto dst2 = dir.getChildFile("err_empty.wav");
        FileJob job2;
        expect(!importer.decodeToWav(empty, dst2, job2),
               "decodeToWav fails on a zero-length source");
        expect(job2.error.isNotEmpty(),    "error set for zero-length source");
        expect(!dst2.existsAsFile(),  "no dst written for zero-length source");

        // (4) pos<=0 ガード (今回の修正の回帰テスト): reader は開けて length>0 を報告するが read が
        //     常に失敗する (破損 / 途中エラーの OS デコーダ模擬) → 空 WAV を成功として返さず false /
        //     dst 未生成。決定論的に叩くため専用の failing フォーマットを登録した manager を使う。
        juce::AudioFormatManager failFmt;
        failFmt.registerBasicFormats();
        failFmt.registerFormat(new FailingAudioFormat(), false);
        AudioFileImporter failImporter(failFmt);
        auto failSrc = dir.getChildFile("undecodable.fail");
        failSrc.replaceWithText("header-ok-but-frames-unreadable");
        // 前提: reader が開けて length>0 を報告する (でないと別ガードで弾かれ pos<=0 を通らない)
        {
            std::unique_ptr<juce::AudioFormatReader> chk(failFmt.createReaderFor(failSrc));
            expect(chk != nullptr && chk->lengthInSamples > 0,
                   "failing reader opens and reports a positive length (precondition)");
        }
        auto dst3 = dir.getChildFile("err_undecodable.wav");
        FileJob job3;
        expect(!failImporter.decodeToWav(failSrc, dst3, job3),
               "decodeToWav fails when the decoder yields zero samples");
        expect(!job3.cancelled,             "zero-sample decode is a failure, not a cancel");
        expect(job3.error.isNotEmpty(),    "error set when zero samples decoded");
        expect(!dst3.existsAsFile(),  "no empty WAV left when zero samples decoded (pos<=0 guard)");
    }

    // 16bit モノ PCM の AIFF を手書きする。COMM の numSampleFrames と SSND のサイズ欄には
    // claimedFrames 分を書き、実データは actualFrames 分だけ置く (壊れた / 末尾が欠けたファイルを模す)。
    // JUCE 自身の AIFF リーダーはサイズ欄がファイルより大きいと読まない (null) が、macOS では
    // CoreAudio のリーダーが代わりに開いて名乗った尺をそのまま報告する = 取り込みが固まる経路。
    // Windows には該当デコーダが無く「読めない形式」で断られる (どちらでも固まらないことを検証する)
    static void writeAiffClaiming(const juce::File& f, juce::uint32 claimedFrames, int actualFrames)
    {
        juce::MemoryOutputStream m;
        const auto claimedSsnd = (int) juce::jmin((juce::int64) 0x7f000000, 8 + (juce::int64) claimedFrames * 2);   // FORM サイズ欄も int に収める
        m.write("FORM", 4); m.writeIntBigEndian(4 + (8 + 18) + (8 + claimedSsnd)); m.write("AIFF", 4);
        m.write("COMM", 4); m.writeIntBigEndian(18);
        m.writeShortBigEndian(1);                                   // channels
        m.writeIntBigEndian((int) claimedFrames);                   // numSampleFrames
        m.writeShortBigEndian(16);                                  // bits
        const juce::uint8 sr44100[10] = { 0x40, 0x0e, 0xac, 0x44, 0, 0, 0, 0, 0, 0 };   // 80-bit extended
        m.write(sr44100, 10);
        m.write("SSND", 4); m.writeIntBigEndian(claimedSsnd);
        m.writeIntBigEndian(0); m.writeIntBigEndian(0);             // offset / blockSize
        for (int i = 0; i < actualFrames; ++i)
            m.writeShortBigEndian((short) ((i % 64) * 256));
        f.replaceWithData(m.getData(), m.getDataSize());
    }

    // ── 壊れたヘッダが名乗る巨大な尺: リサンプルで何時間も固まらず、すぐ失敗で返る ──
    //    (ファジングで検出: 303 バイトの AIFF が 10 億サンプルを名乗り取り込みが終わらなかった)
    void testImplausibleHeaderLength(juce::AudioFormatManager& fmt)
    {
        beginTest("importFile: header claiming an impossible length fails fast; a slightly truncated file still imports");

        auto cache = dir.getChildFile("cache_len");
        cache.deleteRecursively(); cache.createDirectory();
        AudioFileImporter importer(fmt);
        importer.getCacheFolderCb = [cache] { return cache; };

        auto bogus = dir.getChildFile("claims_forever.aiff");
        writeAiffClaiming(bogus, 0x40000000u, 50);   // ~10 億サンプルを名乗るが実データは 100 バイト
        bool readerTrustsHeader = false;
        {
            std::unique_ptr<juce::AudioFormatReader> rd(fmt.createReaderFor(bogus));
            readerTrustsHeader = rd != nullptr && rd->lengthInSamples > 100000000;
        }
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        auto r = importer.importFile(bogus, 48000.0);   // 44.1k -> 48k = リサンプル経路
        const auto ms = juce::Time::getMillisecondCounterHiRes() - t0;
        expect(! r.success, "implausible length -> import fails");
        expect(! r.cancelled, "not reported as a cancel");
        if (readerTrustsHeader)   // 名乗った尺を信じるリーダーがある環境 (macOS) では新しい検証で断る
            expectEquals(r.errorMessage, tr(u8"対応していない形式か、壊れているファイルです。"));
        else
            expect(r.errorMessage.isNotEmpty(), "rejected as unreadable");
        expect(ms < 2000.0, "fails fast instead of resampling the claimed length");
        expectEquals(cache.getNumberOfChildFiles(juce::File::findFiles), 0, "no leftover cache files");

        // 名乗る尺が実データの 2 倍程度 (録音中断などで末尾が欠けた実ファイル) は従来どおり取り込める
        auto truncated = dir.getChildFile("truncated.aiff");
        writeAiffClaiming(truncated, 44100u * 2u, 44100);   // 2 秒を名乗り実データは 1 秒
        auto r2 = importer.importFile(truncated, 48000.0);
        expect(r2.success, "slightly truncated file still imports");
        if (r2.success && r2.wasResampled) r2.file.deleteFile();
    }

    // 16bit PCM の WAV を手書きする。data チャンクのサイズ欄に declaredDataBytes を書き、
    // 実データは realFrames 分だけ置く (書きかけ / 途中で切れた WAV の再現)
    juce::File writeWav16Declared(const juce::String& name, double sr, int ch, int realFrames,
                                  juce::uint32 declaredDataBytes)
    {
        auto f = dir.getChildFile(name);
        f.deleteFile();
        juce::FileOutputStream os(f);
        if (!os.openedOk()) return {};
        const int blockAlign = ch * 2;
        auto w4 = [&os](const char* t) { os.write(t, 4); };
        w4("RIFF"); os.writeInt((int) (36u + declaredDataBytes)); w4("WAVE");
        w4("fmt "); os.writeInt(16);
        os.writeShort(1); os.writeShort((short) ch); os.writeInt((int) sr);
        os.writeInt((int) sr * blockAlign); os.writeShort((short) blockAlign); os.writeShort(16);
        w4("data"); os.writeInt((int) declaredDataBytes);
        for (int i = 0; i < realFrames; ++i)
            for (int c = 0; c < ch; ++c)
                os.writeShort((short) ((i % 2000) * 10 - 10000 + c));
        os.flush();
        return f;
    }

    // ── ヘッダの長さが実データと食い違う WAV (書きかけ / 録音中に落ちた / 途中で切れた) ──
    // JUCE はこれらを長さ 0 の空ファイルとして読む (無音の空クリップになる)。取り込みは data
    // チャンクを自前で読み、実データの長さの WAV に書き直して扱う
    void testWavDeclaredLengthRepair(juce::AudioFormatManager& fmt)
    {
        beginTest("importFile: WAV whose header length disagrees with the data is repaired");
        auto cache = dir.getChildFile("cache_wavlen");
        cache.deleteRecursively(); cache.createDirectory();
        AudioFileImporter importer(fmt);
        importer.getCacheFolderCb = [cache] { return cache; };

        const int real = 48000;   // 実データ 1 秒 (ステレオ 16bit = 192000 バイト)
        struct Case { const char* name; juce::uint32 declared; };
        const Case cases[] = {
            { "unfinalized_ffff.wav", 0xFFFFFFFFu },     // 書きかけのまま (長さ未確定)
            { "unfinalized_zero.wav", 0u },              // 録音中に落ちてサイズ 0 のまま
            { "overstated.wav",       real * 4u * 100u } // 実データの 100 倍を名乗る
        };
        for (const auto& c : cases)
        {
            auto src = writeWav16Declared(c.name, 48000.0, 2, real, c.declared);
            expectEquals((int) RawWav::readHeader(src).frames(), real, "frames on disk");
            expect(RawWav::readHeader(src).needsRewrite(), "needs repair");

            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            auto r = importer.importFile(src, 48000.0);
            const auto ms = juce::Time::getMillisecondCounterHiRes() - t0;
            expect(r.success, juce::String("repaired import succeeds: ") + c.name);
            expect(ms < 3000.0, "finishes quickly");
            expect(r.wasResampled && r.file != src, "rewritten into a new file (original untouched)");
            expect(std::abs(r.durationSec - 1.0) < 0.001, "duration = real data (1 s)");
            if (!r.success) continue;

            std::unique_ptr<juce::AudioFormatReader> rd(fmt.createReaderFor(r.file));
            expect(rd != nullptr && rd->lengthInSamples == real, "rewritten header has the real length");
            if (rd != nullptr)
            {
                juce::AudioBuffer<float> b(2, 4);
                rd->read(&b, 0, 4, 1000, true, true);
                expectWithinAbsoluteError(b.getSample(0, 0), (float) ((1000 % 2000) * 10 - 10000) / 32768.0f, 1.0e-6f,
                                          "samples preserved");
            }
            rd.reset();
            r.file.deleteFile();
        }

        // 正常な WAV は修復しない (元ファイルをそのまま返す)
        juce::StringPairArray meta;
        auto normal = writeWavInt("normal_len.wav", 48000.0, 2, 16, 0.5, meta);
        expect(! RawWav::readHeader(normal).needsRewrite(), "normal WAV needs no repair");

        // 中身が本当に空 (data 0 バイト) の WAV は取り込まずにエラーで知らせる
        auto empty = writeWav16Declared("truly_empty.wav", 48000.0, 2, 0, 0u);
        expect(! RawWav::readHeader(empty).needsRewrite(), "nothing to repair");
        auto re = importer.importFile(empty, 48000.0);
        expect(! re.success && ! re.cancelled && re.errorMessage.isNotEmpty(), "empty WAV is rejected with an error");
        auto rn = importer.importFile(normal, 48000.0);
        expect(rn.success && !rn.wasResampled && rn.file == normal, "normal WAV is not rewritten");
        expectEquals(cache.getNumberOfChildFiles(juce::File::findFiles), 0, "no leftover cache files");
    }

    // ── 自前で読む WAV: すべての深さ・後ろに別のチャンクがある・長さが足りない ──
    void testRawWavFormats(juce::AudioFormatManager& fmt)
    {
        beginTest("raw WAV: every sample format is read with the right scale");
        const double values[] = { 0.0, 0.5, -0.5, 0.25, -1.0, 0.75 };
        const auto make = [&](int bits, bool isFloat, int tail, juce::uint32 declared)
        {
            juce::MemoryOutputStream data;
            for (double v : values)
            {
                if (isFloat && bits == 32)      data.writeFloat((float) v);
                else if (isFloat)               data.writeDouble(v);
                else if (bits == 8)             data.writeByte((char) (juce::uint8) (128 + (int) (v * 128)));
                else if (bits == 16)            data.writeShort((short) (v * 32768));
                else if (bits == 24)            { const int x = (int) (v * 8388608); data.writeByte((char) x); data.writeByte((char) (x >> 8)); data.writeByte((char) (x >> 16)); }
                else if (bits == 32)            data.writeInt((int) (v * 2147483648.0));
                else                            data.writeInt64((juce::int64) (v * 9223372036854775808.0));
            }
            const auto f = dir.getChildFile("raw.wav");
            f.deleteFile();
            juce::FileOutputStream out(f);
            out.write("RIFF", 4); out.writeInt(0); out.write("WAVE", 4);
            out.write("junk", 4); out.writeInt(3); out.write("abc", 3); out.writeByte(0);   // 奇数の長さは 1 バイト詰める
            out.write("fmt ", 4); out.writeInt(16); out.writeShort(isFloat ? 3 : 1); out.writeShort(1);
            out.writeInt(48000); out.writeInt(48000 * bits / 8); out.writeShort((short) (bits / 8)); out.writeShort((short) bits);
            out.write("data", 4); out.writeInt((int) (declared == 1 ? (juce::uint32) data.getDataSize() : declared));
            out.write(data.getData(), data.getDataSize());
            for (int i = 0; i < tail; ++i) out.writeByte(0x55);
            out.flush();
            return f;
        };
        struct Kind { int bits; bool isFloat; int outBits; };
        for (const auto k : { Kind { 8, false, 8 }, Kind { 16, false, 16 }, Kind { 24, false, 24 }, Kind { 32, false, 32 },
                              Kind { 32, true, 32 }, Kind { 64, false, 32 }, Kind { 64, true, 32 } })
        {
            const auto what = juce::String(k.bits) + (k.isFloat ? " float" : " int");
            const auto dst  = dir.getChildFile("raw_out.wav");
            FileJob job;
            const auto src = make(k.bits, k.isFloat, 0, 0xffffffffu);
            expect(RawWav::readHeader(src).needsRewrite() && RawWav::rewrite(src, dst, job), what + " " + job.error);
            const auto b = readBack(fmt, dst);
            expect(b.ok && b.length == 6 && b.bits == k.outBits, what + ": length and depth");
            for (int i = 0; b.ok && i < 6; ++i) expectWithinAbsoluteError((double) b.samples.getSample(0, i), values[i], 0.008, what);
        }

        beginTest("raw WAV: a correct length stops before the chunks that follow");
        FileJob job;
        const auto dst = dir.getChildFile("raw_out.wav");
        expect(RawWav::rewrite(make(64, true, 40, 1), dst, job));
        expectEquals((int) readBack(fmt, dst).length, 6);
        expect(! RawWav::readHeader(make(16, false, 40, 1)).needsRewrite(), "JUCE reads this one by itself");

        beginTest("raw WAV: a depth we cannot read is refused, not guessed");
        expect(! RawWav::rewrite(make(48, false, 0, 1), dir.getChildFile("raw_no.wav"), job) && job.error.isNotEmpty());
        expect(! dir.getChildFile("raw_no.wav").exists());
    }

    // ── 書き終えていない WAV は、正式な名前では残らない ──
    void testSoundFileWriter(juce::AudioFormatManager& fmt)
    {
        beginTest("WAV writer: nothing appears under the real name until it is finished");
        const auto file = dir.getChildFile("writer.wav");
        file.replaceWithText("the old one");
        juce::AudioBuffer<float> audio(1, 100);
        juce::FloatVectorOperations::fill(audio.getWritePointer(0), 0.25f, 100);
        const auto files = [&] { return dir.findChildFiles(juce::File::findFiles, false, "writer.wav*").size(); };
        {
            SoundFileWriter out(file, { 48000.0, 1, 32, true, {} });
            expect(out.isOpen() && out.write(audio));
        }
        expectEquals(file.loadFileAsString(), juce::String("the old one"), "given up: the old file stays");
        expectEquals(files(), 1, "no half-written file is left");
        {
            SoundFileWriter out(file, { 48000.0, 1, 24, false, {} });
            expect(out.write(audio) && out.write(audio, 0, 50) && out.finish());
            expect(! out.write(audio), "closed");
        }
        const auto b = readBack(fmt, file);
        expect(b.ok && b.length == 150 && b.bits == 24 && ! b.isFloat);
        expectEquals(files(), 1);

        for (const auto bad : { SoundFileWriter::Format { 48000.0, 0 }, SoundFileWriter::Format { 48000.0, 65 }, SoundFileWriter::Format { 0.0, 2 },
                                SoundFileWriter::Format { std::numeric_limits<double>::quiet_NaN(), 2 } })
        {
            SoundFileWriter out(file, bad);
            expect(! out.isOpen() && ! out.write(audio) && ! out.finish());
        }
        SoundFileWriter nowhere(dir.getChildFile("no such folder/a.wav"), { 48000.0, 1 });
        expect(! nowhere.isOpen() && ! nowhere.finish());
        expectEquals(readBack(fmt, file).length, (juce::int64) 150, "the finished file is untouched");
    }

    // ── タグ除去コピーの進捗と中断 (取り込みの 70〜90% の区間) ──
    void testStripCopyProgressAndCancel(juce::AudioFormatManager& fmt)
    {
        beginTest("copyStrippingMetadata: progress rises to 1, cancel removes the partial file");
        juce::StringPairArray meta;
        auto src = writeWavInt("strip_progress.wav", 48000.0, 2, 24, 4.0, meta);   // 4 ブロック分
        AudioFileImporter importer(fmt);
        auto dst = dir.getChildFile("strip_progress_out.wav");

        double last = -1.0; bool monotonic = true; int calls = 0;
        FileJob job { [&](double p) { monotonic = monotonic && p >= last; last = p; ++calls; return true; } };
        expect(importer.copyStrippingMetadata(src, dst, job), "copy succeeds");
        expect(calls >= 2 && monotonic && std::abs(last - 1.0) < 1.0e-9, "progress increases to 1");
        expect(dst.existsAsFile(), "output written");

        dst.deleteFile();
        int n = 0;
        FileJob stopped { [&](double) { return ++n < 2; } };
        expect(! importer.copyStrippingMetadata(src, dst, stopped), "cancel returns false");
        expect(stopped.cancelled && stopped.error.isEmpty(), "reported as cancelled");
        expect(! dst.existsAsFile(), "partial file removed");
    }

    // ── 壊れた長さの WAV + レート変換: 書き直し → 変換が続いても進捗が後戻りしない ──
    void testRepairThenResample(juce::AudioFormatManager& fmt)
    {
        beginTest("importFile: repaired WAV that also needs resampling keeps progress monotonic");
        auto cache = dir.getChildFile("cache_repair_rs");
        cache.deleteRecursively(); cache.createDirectory();
        AudioFileImporter importer(fmt);
        importer.getCacheFolderCb = [cache] { return cache; };

        auto src = writeWav16Declared("repair_44k.wav", 44100.0, 1, 44100, 0xFFFFFFFFu);   // 1 秒・書きかけ
        double last = -1.0; bool monotonic = true;
        auto r = importer.importFile(src, 48000.0, 32, [&](double p)
                 { monotonic = monotonic && p >= last - 1.0e-9; last = p; return true; });
        expect(r.success && r.wasResampled, "repaired and resampled");
        expect(monotonic, "progress never goes backwards");
        expect(std::abs(r.durationSec - 1.0) < 0.001, "duration is the real 1 s");
        if (r.success)
        {
            std::unique_ptr<juce::AudioFormatReader> rd(fmt.createReaderFor(r.file));
            expect(rd != nullptr && std::abs(rd->sampleRate - 48000.0) < 0.5, "output is 48 kHz");
            expect(rd != nullptr && std::abs((double) rd->lengthInSamples - 48000.0) < 50.0, "about 48000 samples");
            rd.reset();
            r.file.deleteFile();
        }
        expectEquals(cache.getNumberOfChildFiles(juce::File::findFiles), 0, "intermediate repaired file removed");
    }

    // ── importFile: 欠損ファイルは success=false ──
    void testImportMissingFile(juce::AudioFormatManager& fmt)
    {
        beginTest("importFile: missing file returns success=false with an error");
        AudioFileImporter importer(fmt);
        auto r = importer.importFile(dir.getChildFile("ghost.wav"), 48000.0);
        expect(!r.success, "missing file -> success false");
        expect(r.errorMessage.isNotEmpty(), "error message set");
    }

    // ── 曲への取り込み (変換 → Audio フォルダへ写す → 音量を測る) ──
    void testAudioImport(juce::AudioFormatManager& fmt)
    {
        const auto audio = dir.getChildFile("song_audio"), cache = dir.getChildFile("song_cache");
        const auto reset = [&] { for (auto& d : { audio, cache }) { d.deleteRecursively(); d.createDirectory(); } };
        const auto filesIn = [](const juce::File& d) { return d.getNumberOfChildFiles(juce::File::findFiles); };
        AudioFileImporter importer(fmt);
        importer.getCacheFolderCb = [cache] { return cache; };
        AudioImport::Settings settings;
        settings.folder = audio;
        settings.loudnessTarget = -14.0f;

        juce::StringPairArray tags;
        tags.set("tempo", "123");
        const auto same  = writeWavInt("same.wav", 48000.0, 1, 24, 2.0, tags);
        const auto other = writeWavInt("other.wav", 44100.0, 2, 16, 1.5, {});
        const auto bad   = dir.getChildFile("bad.wav");
        bad.replaceWithText("not sound");

        beginTest("import: several files, one of them broken");
        reset();
        double last = 0.0; bool rising = true;
        juce::StringArray labels;
        auto r = AudioImport(importer, fmt, settings).run({ same, bad, other }, [&](double p, const juce::String& file)
        {
            rising = rising && p >= last - 1.0e-9; last = p;
            labels.addIfNotAlreadyThere(file);
            return true;
        });
        expect(rising && std::abs(last - 1.0) < 1.0e-9, "progress goes up to 1");
        expectEquals(labels.joinIntoString("|"), juce::String("same.wav (1/3)|bad.wav (2/3)|other.wav (3/3)"));
        expectEquals(r.failures.size(), 1); expect(r.failures[0].startsWith("bad.wav: "));
        expectEquals((int) r.items.size(), 2);
        expectEquals(filesIn(audio), 2); expectEquals(filesIn(cache), 0, "no temporary files left");
        for (auto& item : r.items)
        {
            const std::unique_ptr<juce::AudioFormatReader> reader(fmt.createReaderFor(item.file));
            expect(item.file.getParentDirectory() == audio && reader != nullptr && reader->sampleRate == 48000.0);
            expect(reader != nullptr && ! reader->metadataValues.containsKey("tempo"), "tags removed");
            expect(item.volumeDb.has_value());
            if (item.volumeDb)
                expectWithinAbsoluteError((double) *item.volumeDb,
                    -14.0 - LufsMeter::measureFileSegment(item.file, fmt, 0.0, item.duration), 0.01);
        }
        expect(r.items[0].name == "same" && ! r.items[0].stereo && std::abs(r.items[0].duration - 2.0) < 0.001);
        expect(r.items[1].name == "other" && r.items[1].stereo && std::abs(r.items[1].duration - 1.5) < 0.001);

        beginTest("import: the same name twice, and a file that is already in the folder");
        r = AudioImport(importer, fmt, settings).run({ same, r.items[0].file }, {});
        expectEquals((int) r.items.size(), 2);
        expect(r.items[0].file != r.items[1].file && r.items[1].file == audio.getChildFile("same.wav"));
        expectEquals(filesIn(audio), 3);

        beginTest("import: options off");
        reset();
        settings.stripMetadata = false; settings.loudnessTarget.reset();
        r = AudioImport(importer, fmt, settings).run({ same }, {});
        expect(r.items.size() == 1 && ! r.items[0].volumeDb && r.items[0].file.hasIdenticalContentTo(same), "plain copy");

        beginTest("import: cancelling anywhere keeps the finished files and leaves nothing else");
        settings.stripMetadata = true; settings.loudnessTarget = -14.0f;
        int reports = 0;
        reset();
        AudioImport(importer, fmt, settings).run({ same, other }, [&](double, const juce::String&) { ++reports; return true; });
        expect(reports > 6);
        for (int stop = 0; stop < reports; ++stop)
        {
            reset();
            int n = 0;
            const auto c = AudioImport(importer, fmt, settings).run({ same, other }, [&](double, const juce::String&) { return n++ < stop; });
            expect(c.failures.isEmpty(), "not reported as an error, stop " + juce::String(stop));
            expectEquals(filesIn(audio), (int) c.items.size(), "stop " + juce::String(stop));
            expectEquals(filesIn(cache), 0, "stop " + juce::String(stop));
        }
        expect(same.existsAsFile() && other.existsAsFile(), "the originals are untouched");
        reset();
    }
};

static AudioFileImporterTests audioFileImporterTests;
}
