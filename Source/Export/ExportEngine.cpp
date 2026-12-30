// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ExportEngine.h"
#include "../Localisation.h"
#include "../Audio/AudioEngine.h"
#include "../Audio/RateConversion.h"
#include "../Audio/SoundFileWriter.h"
#include "Mp3EncoderWriter.h"

namespace {

using Cancelled = std::function<bool()>;
using Report    = std::function<bool(double)>;   // 1 つの段階の進み具合 (0〜1) を伝える。続けてよければ true

// HP-TPDF ディザ + 心理音響ノイズシェイピング (9-tap, 改良 E-weighted)
//
// 2 段階で量子化ノイズを高域へ追い出す:
//   1. HP-TPDF: 連続する TPDF サンプルの差分を取りディザ自体を高域寄りに
//      (Lipshitz/Vanderkooy/Wannamaker, "Quantization and Dither: A Theoretical Survey")
//   2. ノイズシェイピング: 9-tap IIR フィードバックで残った量子化誤差を 20kHz 付近へ
//      (Wannamaker 1992, "Psychoacoustically Optimal Noise Shaping")
bool applyDither(juce::AudioBuffer<float>& buf, int bits, const Report& report)
{
    if (bits >= 32) return true;
    const float lsb = 1.0f / (float)(1 << (bits - 1));
    juce::Random rng;

    static constexpr int   kNTaps = 9;
    static constexpr float shaperCoefs[kNTaps] = {
        2.412f, -3.370f,  3.937f, -4.174f,  3.353f,
       -2.205f,  1.281f, -0.569f,  0.0847f
    };

    for (int ch = 0; ch < buf.getNumChannels(); ++ch)
    {
        auto* p = buf.getWritePointer(ch);
        float err[kNTaps] = { 0 };   // 過去 9 サンプルの量子化誤差 (LSB 単位)
        float prevTpdf    = 0.0f;    // HP-TPDF 用、前サンプルの TPDF 値

        for (int i = 0; i < buf.getNumSamples(); ++i)
        {
            if (i % 65536 == 0 && ! report((ch + (double) i / buf.getNumSamples()) / buf.getNumChannels())) return false;

            // 1. ノイズフィードバック (過去エラーを高域へシフト)
            float feedback = 0.0f;
            for (int k = 0; k < kNTaps; ++k) feedback += shaperCoefs[k] * err[k];

            // 2. HP-TPDF ディザ: 連続 TPDF の差分 → 1 次ハイパスでディザ自体も高域へ
            //    振幅補正のため √2 で割って TPDF 同等の RMS に揃える
            const float n1 = rng.nextFloat() - 0.5f;
            const float n2 = rng.nextFloat() - 0.5f;
            const float currTpdf = n1 + n2;
            const float dither = (currTpdf - prevTpdf) * 0.7071067f * lsb;  // 1/√2
            prevTpdf = currTpdf;

            // 3. 量子化 (LSB グリッドへスナップ)
            const float in       = p[i] - feedback * lsb;
            const float withDth  = in + dither;
            const float quant    = std::round(withDth / lsb) * lsb;

            // 4. 量子化誤差を LSB 単位で記録し、履歴をシフト
            const float newErr   = (quant - withDth) / lsb;
            for (int k = kNTaps - 1; k > 0; --k) err[k] = err[k - 1];
            err[0] = newErr;

            p[i] = quant;
        }
    }
    return true;
}

bool changeRate(juce::AudioBuffer<float>& audio, double from, double to, const Report& report)
{
    if (std::abs(from - to) < 0.01 || audio.getNumSamples() <= 0) return true;
    const int channels = audio.getNumChannels();
    const RateConversion conversion(from, to, channels);
    juce::AudioBuffer<float> converted(channels, (int) conversion.convertedLength(audio.getNumSamples()));
    converted.clear();
    int written = 0;
    const bool done = conversion.run(audio.getNumSamples(),
        [&](juce::AudioBuffer<float>& into, juce::int64 position, int num)
        {
            for (int ch = 0; ch < channels; ++ch) into.copyFrom(ch, 0, audio, ch, (int) position, num);
        },
        [&](const juce::AudioBuffer<float>& made)
        {
            for (int ch = 0; ch < channels; ++ch) converted.copyFrom(ch, written, made, ch, 0, made.getNumSamples());
            written += made.getNumSamples();
            return report((double) written / converted.getNumSamples());
        });
    audio = std::move(converted);
    return done;
}

// 左右の平均
void toMono(juce::AudioBuffer<float>& audio)
{
    if (audio.getNumChannels() < 2) return;
    juce::AudioBuffer<float> mono(1, audio.getNumSamples());
    for (int i = 0; i < mono.getNumSamples(); ++i)
        mono.setSample(0, i, 0.5f * (audio.getSample(0, i) + audio.getSample(1, i)));
    audio = std::move(mono);
}

// ピークが -0.1dB を超えていれば、全体を下げる (少し余裕を残して、ディザを足しても 0dB を超えないようにする)
void limitPeak(juce::AudioBuffer<float>& audio)
{
    constexpr float ceiling = 0.989f;
    const float peak = audio.getMagnitude(0, audio.getNumSamples());
    if (peak > ceiling) audio.applyGain(ceiling / peak);
}

bool writeSound(SoundFileWriter& out, const juce::AudioBuffer<float>& audio, const Report& report)
{
    constexpr int block = 1 << 18;
    const int total = audio.getNumSamples();
    for (int position = 0; position < total; position += block)
    {
        if (! out.write(audio, position, juce::jmin(block, total - position))) return false;
        if (! report(juce::jmin(1.0, (double) (position + block) / total))) return false;
    }
    return out.finish();
}

bool renderAndWrite(AudioEngine& engine, const ExportEngine::Options& opts, const ExportEngine::Progress& progress,
                    const Cancelled& cancelled, juce::String& error)
{
    using Format = ExportEngine::Format;
    using Step   = ExportEngine::Step;
    const auto fail = [&error](const juce::String& why) { error = why; return false; };
    if (opts.endSec <= opts.startSec) return fail(tr(u8"範囲が無効です"));
    const double engineRate = engine.getSampleRate();
    if (engineRate <= 0.0) return fail(tr(u8"オーディオエンジンが起動していません"));

    // 棒のうち、描く段階と仕上げの段階が終わる所。かかる時間のおおよその比 (MP3 は変換が長い)
    const bool   mp3      = opts.format == Format::MP3;
    const double rendered = mp3 ? 0.45 : 0.80, finished = mp3 ? 0.55 : 0.97;
    const auto reporter = [&](Step step, double from, double to) -> Report
    {
        return [&progress, &cancelled, step, from, to](double p) { progress(from + (to - from) * p, step); return ! cancelled(); };
    };
    const auto rendering = reporter(Step::render, 0.0, rendered);
    const double converted = (rendered + finished) * 0.5;
    const auto converting = reporter(Step::finish, rendered, converted);
    const auto dithering  = reporter(Step::finish, converted, finished);
    const auto writing   = reporter(Step::write, finished, 1.0);

    // 描く
    if (! rendering(0.0)) return false;   // プラグインの準備の間も、段階の名前を出す
    juce::AudioBuffer<float> audio;
    engine.renderOfflineRange(opts.startSec, opts.endSec, audio, [&](double p) { rendering(p); },
                              opts.selectedTrackIndices, opts.preFader, opts.includeClick, cancelled);
    if (cancelled()) return false;

    // 仕上げる
    const double rate = opts.sampleRate > 0.0 ? opts.sampleRate : engineRate;
    if (! converting(0.0) || ! changeRate(audio, engineRate, rate, converting)) return false;
    if (opts.numChannels <= 1) toMono(audio);
    if (opts.peakGuard) limitPeak(audio);
    // AIFF は 32bit float に対応していないので 24bit で書く
    const int bits = opts.format == Format::AIFF ? juce::jmin(24, opts.bitDepth) : opts.bitDepth;
    if (opts.dither && ! applyDither(audio, bits, dithering)) return false;

    // 書く (同じ名前がある時の連番は、呼び出し側が済ませている)
    if (! writing(0.0)) return false;
    if (mp3)
    {
        if (! Mp3EncoderWriter::encodeBuffer(audio, rate, opts.mp3BitrateKbps, opts.file, &error, writing)) return false;
    }
    else
    {
        SoundFileWriter out(opts.file, { rate, audio.getNumChannels(), bits, bits == 32, {}, opts.format == Format::AIFF });
        if (! out.isOpen()) return fail(tr(u8"出力ファイルを開けません"));
        if (! writeSound(out, audio, writing)) return cancelled() ? false : fail(out.getError());
    }
    progress(1.0, Step::write);
    return true;
}
}

bool ExportEngine::render(AudioEngine& engine, const Options& opts, Progress progress,
                          std::function<bool()> shouldCancel, juce::String* errorOut)
{
    juce::String error;
    bool ok = false;
    // 範囲全体をメモリに描く (1 時間のステレオで約 1.4GB)。足りない時の例外で、アプリごと落ちないようにする
    try
    {
        ok = renderAndWrite(engine, opts, progress ? progress : [](double, Step) {}, shouldCancel ? shouldCancel : [] { return false; }, error);
    }
    catch (const std::bad_alloc&)
    {
        error = tr(u8"メモリが足りず書き出せませんでした。書き出す範囲を短くするか、トラックを分けて書き出してください。");
    }
    if (errorOut != nullptr && error.isNotEmpty()) *errorOut = error;   // 中止した時は空のまま
    return ok;
}
