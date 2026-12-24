// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// でたらめに組んだ曲を「再生した音」と「書き出した音」で 1 サンプルずつ比べる。
// 利用者が聞いて決めた音と、できあがったファイルの音が違うのを見つけるためのテスト。
// 種を変える: UTAWAVE_PLAY_SEEDS=開始,個数

#include "RandomSong.h"

using namespace RandomSong;

namespace
{
// 届いた MIDI ノートを、鳴らし始めてからのサンプル位置と一緒に書き留める音源の代わり
struct NoteRecorder : public juce::AudioPluginInstance
{
    NoteRecorder() : juce::AudioPluginInstance(BusesProperties()
              .withInput ("In",  juce::AudioChannelSet::stereo())
              .withOutput("Out", juce::AudioChannelSet::stereo())) {}
    void processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer& midi) override
    {
        for (const auto meta : midi)
            if (const auto m = meta.getMessage(); m.isNoteOn())
                notes.push_back({ m.getNoteNumber(), done + meta.samplePosition });
        done += b.getNumSamples();
    }
    using juce::AudioProcessor::processBlock;
    const juce::String getName() const override            { return "NoteRecorder"; }
    void prepareToPlay(double, int) override               {}
    void releaseResources() override                       {}
    double getTailLengthSeconds() const override           { return 0.0; }
    bool acceptsMidi() const override                      { return true; }
    bool producesMidi() const override                     { return false; }
    juce::AudioProcessorEditor* createEditor() override    { return nullptr; }
    bool hasEditor() const override                        { return false; }
    int getNumPrograms() override                          { return 1; }
    int getCurrentProgram() override                       { return 0; }
    void setCurrentProgram(int) override                   {}
    const juce::String getProgramName(int) override        { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override  {}
    void setStateInformation(const void*, int) override    {}
    void fillInPluginDescription(juce::PluginDescription& d) const override { d.name = getName(); }

    std::vector<std::pair<int, juce::int64>> notes;
    juce::int64 done { 0 };
};
}

struct PlaybackExportTests : public juce::UnitTest
{
    PlaybackExportTests() : juce::UnitTest("Playback matches export") {}
    juce::File dir;

    static juce::AudioBuffer<float> play(Song& s, int samples)
    {
        s.start();
        s.engine.setPosition(s.from);
        s.engine.play();
        juce::AudioBuffer<float> out(2, samples + s.block);
        out.clear();
        for (int at = 0, k = 0; at < samples; at += s.block, ++k)
        {
            float* ch[2] = { out.getWritePointer(0, at), out.getWritePointer(1, at) };
            s.engine.audioDeviceIOCallbackWithContext(nullptr, 0, ch, 2, juce::jmin(s.block, samples + s.block - at), {});
            if ((k & 63) == 0) juce::Thread::sleep(1);   // 先読みに追いつかせる
        }
        s.engine.stop();
        return out;
    }

    static constexpr int kStartFade = 256;   // 再生の出だしに入る、プチ音を防ぐ短いフェード

    static float worst(const juce::AudioBuffer<float>& live, const juce::AudioBuffer<float>& file, int shift, int& at)
    {
        float m = 0.0f; at = -1;
        const int n = juce::jmin(file.getNumSamples(), live.getNumSamples() - shift);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = kStartFade; i < n; ++i)
            {
                const float d = std::abs(live.getSample(ch, i + shift) - file.getSample(ch, i));
                if (! (d <= m)) { m = d; at = i; }
            }
        return m;
    }

    void compare(juce::int64 seed, bool effects)
    {
        const auto src = sourcesFor(dir, rateOf(seed));
        Song a(seed, src, effects), b(seed, src, effects);
        const int samples = (int) (a.length * a.rate);
        const int look = (int) std::ceil(a.rate * 0.003) + 2;      // マキシマイザー 1 段ぶんの先読み
        auto live = play(a, samples + look * 8);

        b.start();
        juce::AudioBuffer<float> file;
        b.engine.renderOfflineRange(b.from, b.from + b.length, file);
        expectEquals(file.getNumSamples(), samples, "length");

        // 再生はプラグインの先読みのぶんだけ遅れて聞こえる (書き出しは前へ詰める)
        const int shift = (int) std::lround(a.engine.getLatency().getPlaybackSecs() * a.rate);
        expect(shift <= look * 8, "delay is within the recorded length");
        int at = 0;
        const float diff = worst(live, file, shift, at);
        // 出だしのフェードで、ゲートの開く時刻などがごくわずかに変わる
        const bool same = diff <= (effects ? 5.0e-4f : 1.0e-4f);
        if (! same)
            logMessage("  seed " + juce::String(seed) + (effects ? " fx: " : " dry: ") + a.about + "\n  worst "
                       + juce::String(diff, 6) + " at " + juce::String(at / a.rate, 4) + " s (sample " + juce::String(at)
                       + "), playback " + juce::String(live.getSample(0, at + shift), 6) + ", export "
                       + juce::String(file.getSample(0, at), 6));
        expect(same, "seed " + juce::String(seed) + (effects ? " fx" : " dry") + " differs by " + juce::String(diff, 6));
    }

    // 拍にぴったり合わせたノートは、ブロックの境目ちょうどに来ることが多い (48kHz・480 サンプルなら 10ms ごと)。
    // 境目の時刻の計算が前後のブロックで食い違うと、同じ音が 2 回鳴ったり抜けたりする
    void notesOnBlockEdges(double rate, int block, double bpm, double from)
    {
        juce::AudioFormatManager fmt;
        fmt.registerBasicFormats();
        TrackManager tm(fmt);
        auto* t = tm.addTrack({}, false);
        t->setMidiTrack(true); t->setSynthEnabled(false);
        const double step = 60.0 / bpm / 4.0, length = 12.0;
        auto* clip = t->addMidiClip(0.0, from + length + 1.0);
        std::vector<std::pair<int, juce::int64>> expected;
        for (int k = 0; k * step < from + length; ++k)
        {
            const int note = 40 + k % 40;
            auto on = juce::MidiMessage::noteOn(1, note, (juce::uint8) 100); on.setTimeStamp(k * step);
            auto off = juce::MidiMessage::noteOff(1, note);                  off.setTimeStamp((k + 0.5) * step);
            clip->getSequence().addEvent(on); clip->getSequence().addEvent(off);
            if (k * step >= from) expected.push_back({ note, juce::roundToInt((k * step - from) * rate) });
        }
        clip->getSequence().updateMatchedPairs();
        auto owned = std::make_unique<NoteRecorder>();
        auto& seen = *owned;
        t->getPluginChain().addPlugin(std::move(owned));

        AudioEngine e;
        SizedDevice device(rate, block);
        e.audioDeviceAboutToStart(&device);
        e.preparePlayback(tm);
        const juce::String where = juce::String(rate) + " Hz, " + juce::String(block) + " samples, " + juce::String(bpm) + " bpm, from " + juce::String(from);
        auto check = [&](const juce::String& how)
        {
            expectEquals((int) seen.notes.size(), (int) expected.size(), how + ": each note once at " + where);
            int wrong = 0;
            for (size_t i = 0; i < juce::jmin(seen.notes.size(), expected.size()); ++i)
                if (seen.notes[i].first != expected[i].first || std::abs(seen.notes[i].second - expected[i].second) > 1) ++wrong;
            expectEquals(wrong, 0, how + ": in the right place at " + where);
            seen.notes.clear(); seen.done = 0;
        };

        juce::AudioBuffer<float> file;
        e.renderOfflineRange(from, from + length, file);
        check("export");

        juce::AudioBuffer<float> out(2, block);
        e.setPosition(from);
        e.play();
        while (seen.done < (juce::int64) std::llround(length * rate))
            e.audioDeviceIOCallbackWithContext(nullptr, 0, out.getArrayOfWritePointers(), 2,
                                               (int) juce::jmin((juce::int64) block, (juce::int64) std::llround(length * rate) - seen.done), {});
        check("playback");
        e.audioDeviceStopped();
        e.clearPlayback();
    }

    void runTest() override
    {
        beginTest("notes on the edge of a block sound exactly once");
        for (const double bpm : { 100.0, 120.0, 150.0 })
            for (const double from : { 0.0, 2.0 })
            {
                notesOnBlockEdges(48000.0, 480, bpm, from);
                notesOnBlockEdges(48000.0, 128, bpm, from);
                notesOnBlockEdges(44100.0, 441, bpm, from);
            }
        dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("UtawavePlaybackExport" + juce::String(juce::Time::getHighResolutionTicks()));
        writeSources(dir);
        juce::int64 first = 1; int count = 12;
        if (const auto v = juce::SystemStats::getEnvironmentVariable("UTAWAVE_PLAY_SEEDS", {}); v.isNotEmpty())
        {
            first = v.upToFirstOccurrenceOf(",", false, false).getLargeIntValue();
            count = juce::jmax(1, v.fromFirstOccurrenceOf(",", false, false).getIntValue());
        }
        beginTest("random songs without effects");
        for (int i = 0; i < count; ++i) compare(first + i, false);
        beginTest("random songs with effects");
        for (int i = 0; i < count; ++i) compare(first + i, true);
        dir.deleteRecursively();
    }
};

static PlaybackExportTests playbackExportTests;
