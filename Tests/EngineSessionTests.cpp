// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 音声エンジンを、でたらめな操作をはさみながら動かし続けるテスト。
//   ・再生/停止/シーク/ループ/ミュート/ソロ/音量/移調/録音/遡及録音/モニター/MIDI キーボード/アプリの音/
//     クリップの編集 をどう混ぜても、出てくる音に壊れた値が混ざらない
//   ・録音したファイルの中身が、そのとき入ってきた音と 1 サンプルも違わない
//   ・複数コアで処理しても 1 本で処理しても、先読みをしてもしなくても、同じ音・同じメーターになる
// 種を変える: UTAWAVE_ENGINE_SEEDS=開始,個数
// UTAWAVE_ENGINE_TRACE=ファイル で 1 ブロックごとの音とメーターの指紋を書き出す。エンジンを作り直す時に、
// 前と後で書き出したものを比べれば、音が 1 サンプルも変わっていないことを確かめられる。

#include "RandomSong.h"
#include "../Source/Audio/StreamMirrorRing.h"
#include "../Source/Recording/LiveRecordingBuffer.h"

namespace
{
using namespace RandomSong;

struct Hash
{
    juce::uint64 h { 1469598103934665603ull };
    void bytes(const void* p, size_t n) { for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const juce::uint8*>(p)[i]) * 1099511628211ull; }
    void add(float v)  { if (v == 0.0f) v = 0.0f; bytes(&v, sizeof v); }   // -0 と +0 は同じ音
    void add(double v) { bytes(&v, sizeof v); }
    void add(const float* d, int n) { for (int i = 0; i < n; ++i) add(d[i]); }
    juce::String text() const { return juce::String::toHexString((juce::int64) h); }
};

// 録音 1 本ぶん。書いた音を後で入力と比べる
struct Take
{
    juce::File file;
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> writer;
    LiveRecordingBuffer live;
    int inputCh { 0 };
    bool stereo { false };
    std::vector<float> expected[2];
};
}

struct EngineSessionTests : public juce::UnitTest
{
    EngineSessionTests() : juce::UnitTest("Engine session") {}
    juce::File dir;
    juce::TimeSliceThread writerThread { "engine-session-writer" };

    std::unique_ptr<Take> newTake(double rate, int inputCh, bool stereo)
    {
        auto t = std::make_unique<Take>();
        t->file = dir.getNonexistentChildFile("take", ".wav"); t->inputCh = inputCh; t->stereo = stereo;
        juce::WavAudioFormat waf;
        auto opts = juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(stereo ? 2 : 1).withBitsPerSample(32)
                        .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
        std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream>(t->file);
        std::unique_ptr<juce::AudioFormatWriter> w(waf.createWriterFor(os, opts));
        t->writer = std::make_unique<juce::AudioFormatWriter::ThreadedWriter>(w.release(), writerThread, 1 << 20);
        t->live.reset();
        return t;
    }

    // 1 回の通し。戻り値 = ブロックごとの指紋 (コア数や先読みの有無を変えても同じになるはず)
    juce::StringArray session(juce::int64 seed, bool threads)
    {
        Song s(seed, sourcesFor(dir, rateOf(seed)), true);
        s.engine.setMulticoreAudioEnabled(threads);
        s.engine.setDiskStreamingEnabled(threads);
        s.start();
        auto r = mixed(seed + 77777);
        auto& e = s.engine;
        const int numIn = r.nextInt(4), numOut = 1 + r.nextInt(3);
        juce::AudioBuffer<float> in(4, s.block), out(4, s.block), mirrorOut(2, s.block);
        juce::StringArray marks;
        std::vector<std::unique_ptr<Take>> takes, finished;
        std::unique_ptr<Take> retro;
        auto mirror = std::make_shared<StreamMirrorRing>(); StreamMirrorReader mirrorReader; mirror->reset(s.rate); e.setMirrorRing(mirror);
        std::vector<std::shared_ptr<AudioEngine::AppCaptureVoice>> voices;
        std::vector<std::unique_ptr<AudioClip>> gone;
        double phase = 0.0; int blocks = 0; bool monitor = false;
        double writeFrom = 0.0;

        auto randomTrack = [&]() -> Track* { return s.tm->getTrack(r.nextInt(s.tm->getTrackCount())); };
        auto stopRecording = [&]
        {
            e.setRecordingActive(false); e.clearRecordingTargets();
            for (auto& t : takes) finished.push_back(std::move(t));
            takes.clear();
        };
        auto stopRetro = [&] { e.setRetrospectiveTarget(nullptr); if (retro) finished.push_back(std::move(retro)); };
        auto operate = [&]() -> juce::String
        {
            auto* t = randomTrack(); const int idx = s.tm->indexOf(t);
            switch (r.nextInt(26))
            {
                case 0: case 1: case 2: e.play(); return "play";
                case 3: stopRecording(); stopRetro(); e.stop(); return "stop";
                case 4: { const double at = r.nextDouble() * 7.0; if (takes.empty()) e.setPosition(at); return "seek"; }
                case 5: { const double a = r.nextDouble() * 5.0, len = r.nextInt(4) == 0 ? 0.002 : 0.05 + r.nextDouble(); const bool on = r.nextInt(3) != 0; if (takes.empty()) e.setLoopRange(a, a + len, on); return "loop"; }
                case 6: t->setMuted(! t->isMuted()); return "mute";
                case 7: t->setSoloed(! t->isSoloed()); return "solo";
                case 8: t->setVolume((float) (r.nextDouble() * 24.0 - 20.0)); t->setPan((float) (r.nextDouble() * 2.0 - 1.0)); return "volume";
                case 9: t->setReverbSend(r.nextBool() ? 0.0f : r.nextFloat()); return "send";
                case 10: t->setSemitoneTranspose(r.nextInt(9) - 4); return "transpose";
                case 11: t->setSynthEnabled(! t->isSynthEnabled()); t->setSynthWaveform(r.nextInt(3)); return "synth";
                case 12: e.setLiveMidiTargetTrack(r.nextInt(3) == 0 ? -1 : idx); return "keyboard to";
                case 13: case 14:
                {
                    const int note = 48 + r.nextInt(5);
                    const int kind = r.nextInt(8);
                    e.pushLiveMidi(kind == 0 ? juce::MidiMessage::pitchWheel(1, r.nextInt(16384)) : kind == 1 ? juce::MidiMessage::allNotesOff(1)
                                   : kind < 5 ? juce::MidiMessage::noteOn(1, note, (juce::uint8) 90) : juce::MidiMessage::noteOff(1, note));
                    return "keyboard";
                }
                case 15: { const int note = r.nextInt(4) == 0 ? -1 : 50 + r.nextInt(4); const bool on = r.nextBool(); e.previewMidiNote(r.nextInt(5) == 0 ? -1 : idx, note, 0.7f, on); return "preview"; }
                case 16:
                {
                    monitor = ! monitor; e.setInputMonitoringActive(monitor); e.setMonitorReverbSend(r.nextBool() ? 0.0f : r.nextFloat());
                    const int ch = r.nextInt(3); const bool st = r.nextBool(), chain = r.nextInt(3) != 0; const float pan = r.nextFloat() * 2.0f - 1.0f;
                    e.setMonitorChain(monitor && chain ? &t->getPluginChain() : nullptr, ch, st, pan, -3.0f); return "monitor";
                }
                case 17: e.setMetronomeEnabled(! e.isMetronomeEnabled()); e.setMetronomeVolume(0.2f + 0.3f * r.nextFloat()); return "click";
                case 18: e.setOfflineRenderActiveForTests(r.nextInt(3) == 0); return "export flag";
                case 19:
                {
                    voices.clear();
                    for (int i = r.nextInt(3); i > 0; --i)
                    {
                        auto v = std::make_shared<AudioEngine::AppCaptureVoice>(); v->ring = std::make_shared<StreamMirrorRing>(); v->ring->reset(r.nextBool() ? 48000.0 : 44100.0);
                        v->gainL = r.nextFloat(); v->gainR = r.nextFloat(); v->mute = r.nextInt(5) == 0; v->solo = r.nextInt(6) == 0; v->trackIdx = r.nextInt(s.tm->getTrackCount());
                        voices.push_back(v);
                    }
                    e.setAppCaptureVoices(std::make_shared<const AudioEngine::AppCaptureVoices>(voices)); return "apps";
                }
                case 20: case 21:
                {
                    if (! takes.empty()) { stopRecording(); return "stop recording"; }
                    const double pos = e.getCurrentPositionSeconds(), lead = r.nextInt(3) == 0 ? 0.0 : r.nextDouble() * 0.2;
                    std::vector<AudioEngine::RecordingTarget> targets;
                    for (int i = 1 + r.nextInt(3); i > 0; --i)
                    {
                        const int ch = r.nextInt(3); const bool st = r.nextBool();
                        takes.push_back(newTake(s.rate, ch, st)); targets.push_back({ takes.back()->writer.get(), &takes.back()->live, ch, st });
                    }
                    writeFrom = pos + r.nextDouble() * 0.05; e.setRecordingActive(true, writeFrom + lead, writeFrom); e.setRecordingTargets(targets); return "record";
                }
                case 22:
                {
                    if (retro) { stopRetro(); return "stop retro"; }
                    const int ch = r.nextInt(3); const bool st = r.nextBool(); retro = newTake(s.rate, ch, st);
                    e.setRetrospectiveTarget(retro->writer.get(), r.nextBool() ? &retro->live : nullptr, ch, st); return "retro";
                }
                case 23:
                {
                    auto* lane = t->getLaneCount() > 0 ? t->getLane(0) : nullptr;
                    if (lane == nullptr || lane->clips.empty()) return "nothing to edit";
                    if (r.nextInt(3) == 0) { gone.clear(); gone.push_back(std::move(lane->clips.back())); lane->clips.pop_back(); e.deferClipDestruction(std::move(gone)); }
                    else { auto* c = lane->clips[(size_t) r.nextInt((int) lane->clips.size())].get(); c->setStartPosition(r.nextDouble() * 6.0); c->setGain(0.2f + r.nextFloat()); }
                    e.invalidatePlayback(); return "edit";
                }
                case 24: e.setMasterGain(0.2f + r.nextFloat()); e.setAnyTrackRecArmed(r.nextBool()); return "master";
                default: if (r.nextBool()) e.beginRealtimeCapture(s.block * 5 + 7); else
                {
                    juce::AudioBuffer<float> got(2, s.block * 5 + 7); got.clear(); e.copyRealtimeCaptureTo(got); e.endRealtimeCapture();
                    Hash c; for (int ch = 0; ch < got.getNumChannels(); ++ch) c.add(got.getReadPointer(ch), got.getNumSamples());
                    return "captured " + c.text();
                }
                return "capture";
            }
        };
        auto runBlock = [&](Hash& h)
        {
            for (int ch = 0; ch < 4; ++ch)
                for (int i = 0; i < s.block; ++i) in.setSample(ch, i, (float) (0.3 * std::sin((phase + i) * (0.011 + 0.007 * ch)) + 0.05 * ch));
            phase += s.block;
            for (size_t v = 0; v < voices.size(); ++v)   // ブラウザ等の音 (取り込み側のスレッドの代わり)
                voices[v]->ring->push(in.getReadPointer((int) v), in.getReadPointer((int) v + 1), s.block);
            const float* ins[4]; float* outs[4];
            for (int ch = 0; ch < 4; ++ch) { ins[ch] = in.getReadPointer(ch); outs[ch] = out.getWritePointer(ch); }
            const bool writing = e.isCurrentlyPlaying() && numIn > 0;
            const double posBefore = e.getCurrentPositionSeconds(); const auto recorded = e.getRecordedSampleCount(); const int wraps = e.getLoopWrapCount();
            e.audioDeviceIOCallbackWithContext(numIn > 0 ? ins : nullptr, numIn, outs, numOut, s.block, {});
            // 録音されるはずの音 (ループの境目ではブロックが分かれるので、書き始めたかどうかはエンジンの数で見る)
            auto expectWritten = [&](Take& t, int n)
            {
                const int chL = juce::jlimit(0, numIn - 1, t.inputCh), chR = numIn >= 2 ? juce::jlimit(0, numIn - 1, t.inputCh + 1) : chL;
                for (int i = s.block - n; i < s.block; ++i) { t.expected[0].push_back(in.getSample(chL, i)); if (t.stereo) t.expected[1].push_back(in.getSample(chR, i)); }
            };
            const int got = (int) (e.getRecordedSampleCount() - recorded);
            if (! takes.empty() && writing)
            {
                for (auto& t : takes) expectWritten(*t, got);
                if (wraps == e.getLoopWrapCount()) expect(got == (posBefore >= writeFrom - 1.0e-6 || got == s.block ? s.block : 0), "writes from the asked position on");
            }
            else expectEquals(got, 0);
            if (retro && writing) expectWritten(*retro, s.block);

            for (int ch = 0; ch < numOut; ++ch)
            {
                const auto m = juce::FloatVectorOperations::findMinAndMax(outs[ch], s.block);
                if (! (std::abs(m.getStart()) < 100.0f && std::abs(m.getEnd()) < 100.0f)) expect(false, "broken sound in block " + juce::String(blocks));
                h.add(outs[ch], s.block);
            }
            mirrorReader.pull(*mirror, mirrorOut.getWritePointer(0), mirrorOut.getWritePointer(1), s.block, s.rate);
            h.add(mirrorOut.getReadPointer(0), s.block); h.add(mirrorOut.getReadPointer(1), s.block);
            h.add(e.getCurrentPositionSeconds()); h.add((double) e.getLoopWrapCount()); h.add((double) e.getRecordedSampleCount());
            for (float v : { e.getPeakL(), e.getPeakR(), e.getVUL(), e.getVUR(), e.getPeakHoldL(), e.getPeakHoldR(), e.getRecordingPeak() }) h.add(v);
            h.add(e.getRecordingFirstWritePosSecs(-1.0)); h.add(e.getRetroFirstWritePosSecs(-1.0));
            auto livePeaks = [&](const Take& t) { const int n = t.live.getPeakCount(); h.add((double) n); for (int i = juce::jmax(0, n - 12); i < n; ++i) h.add(t.live.getPeak(i)); };
            for (auto& t : takes) livePeaks(*t);
            if (retro) livePeaks(*retro);
            for (int ch = 0; ch < 5; ++ch) { h.add(e.getInputPeak(ch)); h.add(e.getInputVU(ch)); }
            for (int t = 0; t < s.tm->getTrackCount(); ++t) { h.add(e.getTrackOutputPeakL(t)); h.add(e.getTrackOutputPeakR(t)); h.add(e.getTrackOutputVUL(t)); h.add(e.getTrackOutputVUR(t)); }
            ++blocks;
        };

        for (int step = 0; step < 90; ++step)
        {
            const auto what = operate();
            Hash h;
            for (int n = 1 + r.nextInt(juce::jmax(2, (int) (0.12 * s.rate / s.block))); n > 0; --n) runBlock(h);
            marks.add(juce::String(step) + " " + what + " " + h.text());
        }
        // 書き出し (選び方・フェーダー前・クリックの有無も混ぜる)。続けて鳴らしても、直前の書き出しが残っていない
        stopRecording(); stopRetro(); e.stop(); e.setOfflineRenderActiveForTests(false);
        for (int i = 0; i < 3; ++i)
        {
            std::vector<int> only; if (i > 0) for (int t = 0; t < s.tm->getTrackCount(); ++t) if (r.nextBool()) only.push_back(t);
            const bool pre = r.nextInt(3) == 0, click = r.nextBool(); const double from = r.nextDouble() * 2.0;
            juce::AudioBuffer<float> file; double last = 0.0; bool forwards = true;
            e.renderOfflineRange(from, from + 1.5, file, [&](double p) { forwards = forwards && p >= last; last = p; }, only, pre, click);
            expect(forwards && last == 1.0, "progress ends at 1"); expectEquals(file.getNumSamples(), juce::roundToInt(1.5 * s.rate));
            Hash h; for (int ch = 0; ch < 2; ++ch) h.add(file.getReadPointer(ch), file.getNumSamples());
            marks.add("export " + juce::String(i) + " " + h.text());
        }
        Hash after; e.play(); for (int i = 0; i < 5; ++i) runBlock(after); e.stop(); marks.add("after export " + after.text());

        e.setAppCaptureVoices(nullptr); e.setMirrorRing(nullptr); e.clearPlayback();
        for (auto& t : finished) checkTake(*t, seed);
        return marks;
    }

    void checkTake(Take& t, juce::int64 seed)
    {
        t.writer.reset();   // 残りを書き切って閉じる
        juce::WavAudioFormat waf;
        std::unique_ptr<juce::AudioFormatReader> rd(waf.createReaderFor(t.file.createInputStream().release(), true));
        if (rd == nullptr) { expect(t.expected[0].empty(), "a recording that can be opened"); return; }
        expectEquals((int) rd->lengthInSamples, (int) t.expected[0].size(), "length of the recording, seed " + juce::String(seed));
        const int n = juce::jmin((int) rd->lengthInSamples, (int) t.expected[0].size());
        if (n == 0) return;
        juce::AudioBuffer<float> b(2, n); rd->read(&b, 0, n, 0, true, true);
        for (int ch = 0; ch < (t.stereo ? 2 : 1); ++ch)
            expect(std::memcmp(b.getReadPointer(ch), t.expected[ch].data(), sizeof(float) * (size_t) n) == 0, "the recording is exactly what came in, seed " + juce::String(seed));
    }

    void runTest() override
    {
        dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("UtawaveEngineSession_" + juce::Uuid().toString());
        writeSources(dir);
        writerThread.startThread();
        const auto seeds = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_ENGINE_SEEDS", "1,10"), ",", "");
        std::unique_ptr<juce::FileOutputStream> trace;
        if (const auto f = juce::SystemStats::getEnvironmentVariable("UTAWAVE_ENGINE_TRACE", {}); f.isNotEmpty()) { juce::File(f).deleteFile(); trace = std::make_unique<juce::FileOutputStream>(juce::File(f)); }
        beginTest("random sessions sound the same on one core and on many");
        for (int i = 0; i < seeds[1].getIntValue(); ++i)
        {
            const auto seed = seeds[0].getLargeIntValue() + i;
            const auto one = session(seed, false), many = session(seed, true);
            for (int k = 0; k < one.size(); ++k)
                if (one[k] != many[k]) { expect(false, "seed " + juce::String(seed) + " differs from: " + one[k] + " / " + many[k]); break; }
            expectEquals(one.size(), many.size());
            if (trace) for (const auto& m : one) *trace << seed << " " << m << "\n";
        }
        writerThread.stopThread(5000);
        dir.deleteRecursively();
    }
};

static EngineSessionTests engineSessionTests;
