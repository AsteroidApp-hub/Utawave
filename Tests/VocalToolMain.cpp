// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — 歌声のピッチ編集 CLI ツール (開発用・vocalcore の試作確認)
//
//   UtawaveVocalTool <audiofile>                       音符一覧を表示するだけ
//   UtawaveVocalTool <audiofile> [options]             編集して <stem>_vocal.wav を書く
//     --shift <st>       全音符を st 半音移動 (小数可)
//     --flatten <0..1>   全音符を中心音程へまっすぐにする強さ
//     --note <i>:<st>    音符 i だけ st 半音移動 (複数指定可)
//     --out <file>       出力先 (既定: 入力と同じフォルダの <stem>_vocal.wav)
//     --compare <file>   入力と別ファイルの音程をフレームごとに比べる (差の中央値と分布を表示)
// コンソール出力は ASCII のみ。

#include <JuceHeader.h>
#include "../Source/Audio/vocalcore/VocalCore.h"
#include <iostream>
#include <cstdio>
#include <algorithm>

namespace
{
    juce::String noteName(float cents)
    {
        static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        const int midi = (int) std::lround(cents / 100.0f);
        const int dev  = (int) std::lround(cents - midi * 100.0f);
        const int pc = ((midi % 12) + 12) % 12;
        return juce::String(names[pc]) + juce::String(midi / 12 - 1)
             + (dev >= 0 ? " +" : " ") + juce::String(dev) + "c";
    }
}

int main(int argc, char* argv[])
{
    if (argc < 2)
    {
        std::cout << "Usage: UtawaveVocalTool <audiofile> [--shift st] [--flatten 0..1] "
                     "[--note i:st ...] [--out file]\n";
        return 2;
    }
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    const juce::File inFile = cwd.getChildFile(juce::String(argv[1]));
    if (!inFile.existsAsFile()) { std::cout << "Input file not found\n"; return 2; }

    float shift = 0.0f, flatten = 0.0f;
    std::vector<std::pair<int, float>> perNote;
    juce::File outFile, compareFile;
    bool doRender = false;
    for (int i = 2; i < argc; ++i)
    {
        const juce::String a(argv[i]);
        const juce::String v = (i + 1 < argc) ? juce::String(argv[i + 1]) : juce::String();
        if (a == "--shift")        { shift = v.getFloatValue(); doRender = true; ++i; }
        else if (a == "--flatten") { flatten = v.getFloatValue(); doRender = true; ++i; }
        else if (a == "--note")    { perNote.push_back({ v.upToFirstOccurrenceOf(":", false, false).getIntValue(),
                                                         v.fromFirstOccurrenceOf(":", false, false).getFloatValue() });
                                     doRender = true; ++i; }
        else if (a == "--out")     { outFile = cwd.getChildFile(v); ++i; }
        else if (a == "--compare") { compareFile = cwd.getChildFile(v); ++i; }
    }

    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(fmt.createReaderFor(inFile));
    if (reader == nullptr) { std::cout << "Unsupported audio file\n"; return 1; }
    const int nch = (int) reader->numChannels;
    const auto n = (int) reader->lengthInSamples;
    const double sr = reader->sampleRate;
    juce::AudioBuffer<float> buf(nch, n);
    reader->read(&buf, 0, n, 0, true, true);

    std::vector<float> mono((size_t) n, 0.0f);
    for (int ch = 0; ch < nch; ++ch)
        juce::FloatVectorOperations::addWithMultiply(mono.data(), buf.getReadPointer(ch), 1.0f / (float) nch, n);

    const double t0 = juce::Time::getMillisecondCounterHiRes();
    const auto an = vocalcore::analyze(mono.data(), n, sr);
    const double t1 = juce::Time::getMillisecondCounterHiRes();

    int voicedFrames = 0;
    for (auto& f : an.frames) voicedFrames += f.voiced ? 1 : 0;
    std::printf("Analysis: %.1f s audio, %d frames (%d voiced), %d notes, %d runs, %d ms\n",
                n / sr, (int) an.frames.size(), voicedFrames, (int) an.notes.size(), (int) an.runs.size(),
                (int) (t1 - t0));
    for (size_t i = 0; i < an.notes.size(); ++i)
    {
        const auto& nt = an.notes[i];
        std::printf("  #%3d  %7.3f - %7.3f s  %s\n", (int) i, nt.startSec, nt.endSec,
                    noteName(nt.centerCents).toRawUTF8());
    }
    if (compareFile.existsAsFile())
    {
        std::unique_ptr<juce::AudioFormatReader> r2(fmt.createReaderFor(compareFile));
        if (r2 == nullptr) { std::cout << "Unsupported compare file\n"; return 1; }
        const auto n2 = (int) r2->lengthInSamples;
        juce::AudioBuffer<float> b2((int) r2->numChannels, n2);
        r2->read(&b2, 0, n2, 0, true, true);
        std::vector<float> m2((size_t) n2, 0.0f);
        for (int ch = 0; ch < b2.getNumChannels(); ++ch)
            juce::FloatVectorOperations::addWithMultiply(m2.data(), b2.getReadPointer(ch), 1.0f / (float) b2.getNumChannels(), n2);
        const auto an2 = vocalcore::analyze(m2.data(), n2, r2->sampleRate);
        std::vector<float> d;
        int lost = 0;
        for (size_t i = 0; i < an.frames.size() && i < an2.frames.size(); ++i)
        {
            if (!an.frames[i].voiced) continue;
            if (!an2.frames[i].voiced) { ++lost; continue; }
            d.push_back(an2.frames[i].cents - an.frames[i].cents);
        }
        if (d.empty()) { std::cout << "No common voiced frames\n"; return 0; }
        std::vector<float> sorted = d;
        std::sort(sorted.begin(), sorted.end());
        auto pct = [&](double q) { return sorted[(size_t) std::min<double>(sorted.size() - 1, q * sorted.size())]; };
        std::printf("Compare: %d frames, median delta %.1f c, p10 %.1f c, p90 %.1f c, voiced lost %d (%.1f%%)\n",
                    (int) d.size(), pct(0.5), pct(0.1), pct(0.9), lost, 100.0 * lost / (lost + d.size()));
        return 0;
    }
    if (!doRender) return 0;

    std::vector<vocalcore::NoteEdit> edits(an.notes.size());
    for (auto& e : edits) { e.shiftCents = shift * 100.0f; e.flatten = flatten; }
    for (auto [idx, st] : perNote)
        if (idx >= 0 && idx < (int) edits.size()) edits[(size_t) idx].shiftCents = st * 100.0f;

    juce::AudioBuffer<float> outBuf(nch, n);
    const double t2 = juce::Time::getMillisecondCounterHiRes();
    vocalcore::render(buf.getArrayOfReadPointers(), outBuf.getArrayOfWritePointers(), nch, an, edits);
    const double t3 = juce::Time::getMillisecondCounterHiRes();

    if (outFile == juce::File())
        outFile = inFile.getParentDirectory().getChildFile(inFile.getFileNameWithoutExtension() + "_vocal.wav");
    outFile.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os(outFile.createOutputStream());
    if (os == nullptr) { std::cout << "Cannot write output\n"; return 1; }
    auto opts = juce::AudioFormatWriterOptions{}.withSampleRate(sr).withNumChannels(nch).withBitsPerSample(32)
                    .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
    auto writer = wav.createWriterFor(os, opts);
    if (writer == nullptr) { std::cout << "Cannot create writer\n"; return 1; }
    writer->writeFromAudioSampleBuffer(outBuf, 0, n);
    writer.reset();
    std::printf("Rendered %s (%d ms)\n", outFile.getFullPathName().toRawUTF8(), (int) (t3 - t2));
    return 0;
}
