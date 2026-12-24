// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 録音を止めた時の置き方のテスト (RecordingManager)。でたらめな条件で録音する:
//   普通の録音 / 再生中のパンチイン (裏で録っていた分を使う) / ループ録音、カウントインの有無、遅れの補正 (±)、
//   ファイルの用意の遅れ、複数トラック、「テイクを残す」リテイク、録音の取りやめ
// 入ってくる音の値を「何番目のサンプルか」にしておき、置かれた波形のどこを読んでも、その位置で歌った音に
// なっていることを確かめる。まわりの波形や前からあったテイクが変わらないことも見る。
//
// 種を変える: UTAWAVE_RECORD_SEEDS=開始,個数
// UTAWAVE_RECORD_TRACE=ファイル で、置いた結果とファイルの中身の指紋を書き出す。録音まわりを作り直す時に、
// 前と後で書き出したものを比べる。

#include "RandomSong.h"
#include "../Source/Recording/RecordingManager.h"

namespace
{
class RecordingStopTests : public juce::UnitTest
{
public:
    RecordingStopTests() : juce::UnitTest("Recording stop") {}

    void runTest() override
    {
        dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("UtawaveRecordStop", "");
        dir.createDirectory();
        const auto range = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_RECORD_SEEDS", "1,60"), ",", "");
        const auto traceFile = juce::SystemStats::getEnvironmentVariable("UTAWAVE_RECORD_TRACE", {});
        beginTest("random recordings are placed where they were sung");
        juce::StringArray trace;
        for (int i = 0; i < range[1].getIntValue(); ++i) trace.addArray(session(range[0].getLargeIntValue() + i));
        expect(kinds[0] > 0 && kinds[1] > 0 && kinds[2] > 0, "every way of recording was tried");
        if (traceFile.isNotEmpty()) juce::File(traceFile).replaceWithText(trace.joinIntoString("\n"));
        dir.deleteRecursively();
    }

private:
    juce::File dir;
    int kinds[3] {};
    static constexpr double kStep = 1.0 / (1 << 22);   // 入力の値 1 つぶん (24bit でも正確に表せる)

    // Lane 0 のその時刻に聞こえる音 (重なりは並びの後ろが手前)
    static std::pair<juce::File, double> heardAt(Track& t, double at)
    {
        std::pair<juce::File, double> heard;
        for (auto& c : t.getLane(0)->clips)
            if (c->getStartPosition() <= at && at < c->getEndPosition())
                heard = { c->getFile(), at - c->getStartPosition() + c->getFileOffset() };
        return heard;
    }
    static juce::String shape(const AudioClip& c)
    {
        return juce::String(c.getStartPosition(), 9) + " +" + juce::String(c.getDuration(), 9) + " @" + juce::String(c.getFileOffset(), 9)
             + " fade " + juce::String(c.getFadeInSecs(), 9) + "/" + juce::String(c.getFadeOutSecs(), 9);
    }
    struct Before
    {
        std::vector<std::pair<juce::File, double>> lane0;
        std::map<const AudioClip*, juce::String> takes;
        juce::StringArray lane0Shapes;
    };

    juce::StringArray session(juce::int64 seed)
    {
        auto r = RandomSong::mixed(seed);
        const double rate = r.nextBool() ? 48000.0 : 44100.0;
        const int block = juce::Array<int> { 64, 256, 441, 512, 1024 }[r.nextInt(5)];
        const auto folder = dir.getChildFile(juce::String(seed));
        const juce::String name = "seed " + juce::String(seed) + " ";

        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        TrackManager tm(fmt);
        RandomSong::SizedDevice device(rate, block);
        AudioEngine engine;
        const double comp = r.nextInt(3) == 0 ? 0.0 : (double) (r.nextInt(120) - 40);   // ms
        engine.getLatency().setPreference(false, comp);
        RecordingManager mgr(engine, tm, fmt);
        mgr.getAudioFolder = [folder] { return folder; };
        mgr.setBitDepth(r.nextBool() ? 24 : 32);

        // 前からある波形とテイク
        const auto old = folder.getChildFile("old.wav"); folder.createDirectory();
        RandomSong::writeSource(old, rate, 1);
        std::vector<Track*> tracks;
        for (int i = 1 + r.nextInt(3); i > 0; --i)
        {
            auto* t = tm.addTrack({}, r.nextInt(3) == 0);
            t->setInputChannel(t->isStereo() ? 0 : r.nextInt(2));
            t->setRecArmed(tracks.empty() || r.nextInt(3) != 0);
            for (double at = r.nextDouble() * 0.6; at < 4.0 && r.nextInt(4) != 0; at += 0.1 + r.nextDouble())
            {
                const double len = 0.05 + r.nextDouble() * 1.2;
                t->getLane(0)->addClip(old, at, len, fmt, tm.getThumbnailCache())->setFileOffset(r.nextDouble() * 0.5);
                at += len;
            }
            for (int li = 1; li <= r.nextInt(4); ++li)
                t->ensureLane(li)->addClip(old, r.nextDouble() * 3.0, 0.3, fmt, tm.getThumbnailCache());
            tracks.push_back(t);
        }
        const int samplePoints = 500;
        const auto timeOf = [](int i) { return i * 0.01 + 0.0037; };
        std::map<Track*, Before> before;
        for (auto* t : tracks)
        {
            auto& b = before[t];
            for (int i = 0; i < samplePoints; ++i) b.lane0.push_back(heardAt(*t, timeOf(i)));
            for (auto& c : t->getLane(0)->clips) b.lane0Shapes.add(shape(*c));
            for (int li = 1; li < t->getLaneCount(); ++li) for (auto& c : t->getLane(li)->clips) b.takes[c.get()] = shape(*c);
        }

        engine.audioDeviceAboutToStart(&device);
        engine.preparePlayback(tm);

        // 入ってきた音 1 サンプルごとの再生位置
        std::vector<double> positionOf;
        const int kind = r.nextInt(3); ++kinds[kind];   // 0 = 普通 / 1 = 再生中のパンチイン / 2 = ループ
        const double loopStart = 0.5 + r.nextDouble() * 0.5, loopEnd = loopStart + 0.3 + r.nextDouble() * 0.6;
        int wrapsSeen = 0; const int wrapDelay = r.nextInt(4);   // 画面側が周回に気づくまでの遅れ (ブロック)
        int sinceWrap = 0;
        const auto run = [&](double seconds)
        {
            juce::AudioBuffer<float> in(2, block), out(2, block);
            for (int n = (int) std::ceil(seconds * rate / block); n > 0; --n)
            {
                const double pos = engine.getCurrentPositionSeconds();
                for (int i = 0; i < block; ++i)
                {
                    double p = pos + i / rate;
                    if (kind == 2 && pos < loopEnd && p >= loopEnd) p -= loopEnd - loopStart;
                    const float v = (float) ((double) (positionOf.size() + 1) * kStep);
                    in.setSample(0, i, v); in.setSample(1, i, -v);
                    positionOf.push_back(p);
                }
                engine.audioDeviceIOCallbackWithContext(in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, block, {});
                if (engine.getLoopWrapCount() > wrapsSeen && ++sinceWrap > wrapDelay) { wrapsSeen = engine.getLoopWrapCount(); sinceWrap = 0; mgr.followLoop(); }
            }
        };

        // ── 録音する ──
        double start = 0.0;
        Track* punched = nullptr;
        engine.resetLoopWrapCount();
        if (kind == 1)
        {
            engine.setPosition(r.nextDouble()); engine.play();
            run(r.nextInt(3) * 0.02);
            punched = tracks[(size_t) r.nextInt((int) tracks.size())];
            expect(mgr.startRetrospective(punched, engine.getCurrentPositionSeconds()), name + "capture");
            run(0.1 + r.nextDouble() * 0.6);
            start = engine.getCurrentPositionSeconds();
            expect(mgr.startRecording(start, start), name + "starts");
        }
        else
        {
            start = kind == 2 ? loopStart - 0.2 + r.nextDouble() * (loopEnd - loopStart) : 0.4 + r.nextDouble();
            const double from = r.nextBool() ? start : juce::jmax(0.0, start - r.nextDouble() * 0.5);
            if (kind == 2) engine.setLoopRange(loopStart, loopEnd, true);
            engine.setPosition(from); engine.play();
            run(r.nextInt(3) * 0.02);   // ファイルの用意が遅れた分
            expect(mgr.startRecording(start, from, kind == 2, loopStart, loopEnd), name + "starts");
        }
        run(kind == 2 ? 0.1 + r.nextDouble() * 2.6 : r.nextInt(8) == 0 ? 0.0 : 0.6 + r.nextDouble() * 1.4);
        const double end = engine.getCurrentPositionSeconds();
        const bool discard = r.nextInt(8) == 0, takesOnly = r.nextInt(4) == 0;
        if (discard) mgr.discardRecording(); else mgr.stopRecording(end, takesOnly);
        engine.stop();
        expect(! mgr.isRecording() && mgr.getWriteProblem() == RecordingManager::WriteProblem::none, name + "finished without losses");
        if (mgr.hasRetrospective()) mgr.stopRetrospective(false, end);
        engine.setLoopRange(0.0, 0.0, false);

        // ── 置かれたものを確かめる ──
        juce::StringArray trace { "seed " + juce::String(seed) + (discard ? " discard" : takesOnly ? " takes only" : "") + " kind " + juce::String(kind) };
        std::map<juce::String, juce::AudioBuffer<float>> audio;
        const double shift = comp * 0.001, tolerance = (1.6 + engine.getLoopWrapCount()) / rate;   // 周回ごとに 1 サンプルまでの端数が出る
        for (size_t ti = 0; ti < tracks.size(); ++ti)
        {
            auto* t = tracks[ti]; const auto& b = before[t];
            const juce::String who = name + "track " + juce::String((int) ti) + ": ";
            std::vector<AudioClip*> newTakes, newMain;
            for (int li = 0; li < t->getLaneCount(); ++li)
                for (auto& c : t->getLane(li)->clips)
                {
                    trace.add("  " + juce::String((int) ti) + "/" + juce::String(li) + " " + (c->getFile() == old ? "old " : "new ") + shape(*c));
                    if (c->getFile() == old)
                    {
                        if (li > 0) expect(b.takes.count(c.get()) > 0 && b.takes.at(c.get()) == shape(*c), who + "older takes stay as they were");
                        continue;
                    }
                    (li == 0 ? newMain : newTakes).push_back(c.get());
                    auto& sound = audio[c->getFile().getFileName()];
                    if (sound.getNumSamples() == 0)
                    {
                        std::unique_ptr<juce::AudioFormatReader> reader(fmt.createReaderFor(c->getFile()));
                        expect(reader != nullptr, who + "the file can be read"); if (reader == nullptr) continue;
                        sound.setSize((int) reader->numChannels, (int) reader->lengthInSamples);
                        reader->read(&sound, 0, sound.getNumSamples(), 0, true, true);
                        juce::uint64 h = 1469598103934665603ull;
                        for (int ch = 0; ch < sound.getNumChannels(); ++ch) for (int i = 0; i < sound.getNumSamples(); ++i)
                            h = (h ^ (juce::uint64) (juce::int64) std::lround(sound.getSample(ch, i) / kStep)) * 1099511628211ull;
                        trace.add("  sound " + juce::String(sound.getNumChannels()) + "x" + juce::String(sound.getNumSamples()) + " " + juce::String::toHexString((juce::int64) h));
                        expectEquals(sound.getNumChannels(), t->isStereo() ? 2 : 1, who + "channels");
                        for (int i = 1; i < sound.getNumSamples(); ++i)
                            if (std::lround(std::abs(sound.getSample(0, i) - sound.getSample(0, i - 1)) / kStep) != 1) { expect(false, who + "a sample is missing at " + juce::String(i)); break; }
                    }
                    // 端と真ん中: その位置で入ってきた音か
                    for (const double part : { 0.002, 0.33, 0.71, 0.998 })
                    {
                        const double at = c->getDuration() * part;
                        const int index = (int) std::lround((c->getFileOffset() + at) * rate);
                        if (index < 0 || index >= sound.getNumSamples()) { expect(false, who + "the clip is longer than its file: " + shape(*c)); continue; }
                        const float v = sound.getSample(0, index);
                        const bool right = ! t->isStereo() && t->getInputChannel() == 1;
                        expect((v < 0.0f) == right, who + "from the chosen input");
                        const size_t k = (size_t) std::lround(std::abs(v) / kStep) - 1;
                        const double sung = k < positionOf.size() ? positionOf[k] : -1.0;
                        expectWithinAbsoluteError(sung - shift, c->getStartPosition() + at, tolerance, who + "in time, " + shape(*c));
                    }
                }

            const bool recorded = ! discard && (t->isRecArmed());
            const double sungFor = end - start;
            if (! recorded) expect(newMain.empty() && newTakes.empty(), who + "nothing is placed");
            else if (kind != 2 && sungFor > 0.2) expectEquals((int) newTakes.size(), 1, who + "one take");
            if (newMain.empty())
            {
                juce::StringArray now; for (auto& c : t->getLane(0)->clips) now.add(shape(*c));
                expect(now == b.lane0Shapes, who + "the main lane is untouched");
                expect(! recorded || takesOnly || newTakes.empty(), who + "a take is also heard on the main lane");
                continue;
            }
            expect(! takesOnly, who + "only the take lanes");
            // 前後の波形が切られて、今回の録音は 1 つのまま
            expectEquals((int) newMain.size(), 1, who + "one clip on the main lane");
            auto* c = newMain.front();
            auto* last = newTakes.empty() ? nullptr : newTakes.back();
            expect(last != nullptr && last->getStartPosition() == c->getStartPosition() && last->getDuration() == c->getDuration() && last->getFileOffset() == c->getFileOffset(), who + "the same as the last take");
            for (int i = 0; i < samplePoints; ++i)
            {
                const double at = timeOf(i);
                const auto now = heardAt(*t, at);
                if (at > c->getStartPosition() && at < c->getEndPosition()) { if (now.first != c->getFile()) { expect(false, who + "the new recording is heard at " + juce::String(at)); break; } }
                else if (at < c->getStartPosition() - 0.031 || at > c->getEndPosition() + 0.031)
                {
                    const auto& was = b.lane0[(size_t) i];
                    // 切られて残りが 0.01 秒以下になった波形は消える
                    const bool sliver = now.first == juce::File() && (std::abs(at - c->getStartPosition()) < 0.05 || std::abs(at - c->getEndPosition()) < 0.05);
                    if (! sliver && (now.first != was.first || std::abs(now.second - was.second) > 1.0e-6)) { expect(false, who + "the sound around it stays, at " + juce::String(at)); break; }
                }
            }

            if (kind == 2)
            {
                // 周回ごとに 1 つ、上から下へ
                int lane = 0; double previousEnd = -1.0;
                for (int li = 1; li < t->getLaneCount(); ++li)
                    for (auto& take : t->getLane(li)->clips)
                        if (take->getFile() != old)
                        {
                            expect(li > lane, who + "one take per lane, going down"); lane = li;
                            const double from = take->getFileOffset();
                            if (previousEnd >= 0.0) expectWithinAbsoluteError(from - previousEnd, juce::jmax(0.0, shift), tolerance, who + "each pass once, in order, nothing left out");
                            previousEnd = from + take->getDuration();
                            for (auto& other : t->getLane(li)->clips)
                                expect(other == take || other->getEndPosition() <= take->getStartPosition() || other->getStartPosition() >= take->getEndPosition(), who + "takes do not cover others");
                        }
            }
        }
        if (discard)
            for (auto& f : folder.findChildFiles(juce::File::findFiles, false, "*.wav")) expect(f == old, name + "no file is left");
        engine.clearPlayback();
        engine.audioDeviceStopped();
        return trace;
    }
};

static RecordingStopTests recordingStopTests;
}
