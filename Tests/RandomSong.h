// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// でたらめな曲を組む部品 (PlaybackExportTests / EngineSessionTests で共用)。同じ種なら必ず同じ曲になる

#pragma once
#include <JuceHeader.h>
#include "../Source/Audio/AudioEngine.h"
#include "../Source/Audio/builtin/BuiltInEffect.h"
#include "../Source/Audio/builtin/BuiltInFactory.h"
#include "../Source/Tracks/TrackManager.h"
#include "../Source/Tracks/MidiClip.h"
#include "../Source/VST/PluginChain.h"

namespace RandomSong
{
struct SizedDevice : public juce::AudioIODevice
{
    SizedDevice(double r, int b) : juce::AudioIODevice("SizedDevice", "FakeType"), rate(r), block(b) {}
    juce::StringArray getOutputChannelNames() override        { return { "L", "R" }; }
    juce::StringArray getInputChannelNames() override         { return { "In 1", "In 2" }; }
    juce::Array<double> getAvailableSampleRates() override    { return { rate }; }
    juce::Array<int> getAvailableBufferSizes() override       { return { block }; }
    int getDefaultBufferSize() override                       { return block; }
    juce::String open(const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
    void close() override                                     {}
    bool isOpen() override                                    { return true; }
    void start(juce::AudioIODeviceCallback*) override         {}
    void stop() override                                      {}
    bool isPlaying() override                                 { return false; }
    juce::String getLastError() override                      { return {}; }
    int getCurrentBufferSizeSamples() override                { return block; }
    double getCurrentSampleRate() override                    { return rate; }
    int getCurrentBitDepth() override                         { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { juce::BigInteger b; b.setRange(0, 2, true); return b; }
    juce::BigInteger getActiveInputChannels() const override  { juce::BigInteger b; b.setRange(0, 2, true); return b; }
    int getOutputLatencyInSamples() override                  { return 0; }
    int getInputLatencyInSamples() override                   { return 0; }
    double rate; int block;
};

// 近い種どうしが似た曲にならないように混ぜる (juce::Random は種が近いと最初の値も近い)
inline juce::Random mixed(juce::int64 seed)
{
    juce::Random r((juce::int64) ((juce::uint64) seed * 0x9E3779B97F4A7C15ull));
    for (int i = 0; i < 4; ++i) r.nextInt();
    return r;
}

// 1 曲ぶんの部品。同じ種なら必ず同じ曲になる (再生用と書き出し用に 2 つ作って比べる)
struct Song
{
    juce::AudioFormatManager fmt;
    std::unique_ptr<TrackManager> tm;
    std::unique_ptr<SizedDevice> device;
    AudioEngine engine;
    double rate { 48000.0 };
    int block { 512 };
    double from { 0.0 }, length { 4.0 };
    juce::String about;

    Song(juce::int64 seed, const juce::File& dir, bool effects, int forcedBlock = 0)
    {
        fmt.registerBasicFormats();
        tm = std::make_unique<TrackManager>(fmt);
        auto r = mixed(seed);
        auto rnd = [&](double a, double b) { return a + (b - a) * r.nextDouble(); };
        auto chance = [&](double p) { return r.nextDouble() < p; };

        const double rates[] = { 44100.0, 48000.0, 96000.0 };
        const int blocks[] = { 32, 64, 128, 441, 480, 512, 1024, 2048 };
        rate  = rates[r.nextInt(3)];
        block = blocks[r.nextInt(8)];
        if (forcedBlock > 0) block = forcedBlock;
        device = std::make_unique<SizedDevice>(rate, block);
        from = chance(0.5) ? 0.0 : rnd(0.0, 3.0);
        about << rate << " Hz / " << block << " / from " << juce::String(from, 4);

        AppSettings cfg;
        cfg.initialBpm = rnd(70.0, 190.0);
        cfg.autoCrossfade = chance(0.3);
        cfg.zeroCrossingFade = seed % 2 == 0;   // 自動クロスフェードの曲だけに効く
        if (chance(0.4))
        {
            cfg.bpmChanges   = { { 0.0, cfg.initialBpm }, { rnd(0.5, 4.0), rnd(70.0, 190.0) } };
            cfg.meterChanges = { { 0, 4, 4 }, { 1 + r.nextInt(3), 3, 4 } };
        }

        const int n = 2 + r.nextInt(6);
        for (int i = 0; i < n; ++i)
        {
            const double kind = r.nextDouble();
            Track* t = nullptr;
            if (kind < 0.62)      { t = tm->addTrack({}, chance(0.5)); addAudio(*t, r, dir); }
            else if (kind < 0.82) { t = tm->addTrack({}, true);        addNotes(*t, r); }
            else if (kind < 0.95) t = tm->addFolderTrack();
            else if (tm->getClickTrack() == nullptr) t = tm->addClickTrack();
            if (t == nullptr) continue;
            t->setVolume((float) rnd(-24.0, 6.0));
            t->setPan(chance(0.4) ? 0.0f : (float) rnd(-1.0, 1.0));
            if (! t->isClickTrack() && chance(0.3)) t->setReverbSend((float) r.nextDouble());
            if (chance(0.1)) t->setMuted(true);
            if (chance(0.07)) t->setSoloed(true);
            if (effects) addEffects(t->getPluginChain(), r, about, "t" + juce::String(i));
        }
        for (int i = 0; i < tm->getTrackCount(); ++i)     // フォルダへ入れる
        {
            auto* t = tm->getTrack(i);
            if (t->isFolderTrack() || t->isClickTrack() || ! chance(0.5)) continue;
            for (int k = 0; k < tm->getTrackCount(); ++k)
                if (tm->getTrack(k)->isFolderTrack()) { t->setFolderParent(tm->getTrack(k)); break; }
        }
        tm->normalizeFolderContiguity();
        // 途中からの再生は、出だしの短いフェードがマスターの残響などで後ろへ伸びるので比べられない
        if (effects && from == 0.0) addEffects(engine.getMasterChain(), r, about, "master");
        engine.setMasterGain((float) rnd(0.3, 1.2));

        engine.setAppSettings(cfg);
        engine.getMetronome().setBpm(cfg.initialBpm);
        engine.getMetronome().setBeatsPerBar(4);
        engine.getMetronome().setSound(r.nextInt(3) * 2);   // 1 と 3 は毎回違うノイズを使うので比べられない
        if (auto* c = tm->getClickTrack()) engine.getMetronome().setPan(c->getPan());
        engine.setMulticoreAudioEnabled(chance(0.5));
        engine.setDiskStreamingEnabled(chance(0.7));
        engine.setForcedAudioWorkerCountForTests(3);
        for (int i = 0; i < tm->getTrackCount(); ++i)
        {
            auto* t = tm->getTrack(i);
            about << "\n  [" << i << "] " << (t->isFolderTrack() ? "folder" : t->isClickTrack() ? "click" : t->isMidiTrack() ? "midi" : "audio")
                  << (t->isMuted() ? " M" : "") << (t->isSoloed() ? " S" : "")
                  << (t->getFolderParent() != nullptr ? " in folder" : "") << " send " << juce::String(t->getReverbSend(), 2);
        }
    }

    void start()
    {
        engine.audioDeviceAboutToStart(device.get());
        engine.preparePlayback(*tm);
    }

    static void addAudio(Track& t, juce::Random& r, const juce::File& dir)
    {
        const int n = 1 + r.nextInt(5);
        for (int i = 0; i < n; ++i)
        {
            const bool stereo = r.nextBool();
            auto* c = t.addClipToLane0(dir.getChildFile(stereo ? "st.wav" : "mono.wav"),
                                       r.nextDouble() * 6.0, 0.02 + r.nextDouble() * 3.0);
            c->setFileOffset(r.nextDouble() * 4.0);
            c->setGain(juce::Decibels::decibelsToGain((float) (r.nextDouble() * 18.0 - 12.0)));
            c->setFadeInCurve((FadeCurve) r.nextInt(4));
            c->setFadeOutCurve((FadeCurve) r.nextInt(4));
            c->setFadeInSecs(r.nextBool() ? 0.01 : r.nextDouble());
            c->setFadeOutSecs(r.nextBool() ? 0.01 : r.nextDouble());
            if (r.nextInt(3) == 0)
                for (int k = 0, m = 2 + r.nextInt(4); k < m; ++k)
                    c->getGainPointsRW().push_back({ c->getDuration() * k / m, (float) (r.nextDouble() * 24.0 - 18.0) });
        }
    }

    static void addNotes(Track& t, juce::Random& r)
    {
        t.setMidiTrack(true);
        t.setSynthEnabled(true);
        t.setSynthWaveform(r.nextInt(3));
        t.setSemitoneTranspose(r.nextInt(7) - 3);
        const int n = 1 + r.nextInt(3);
        for (int i = 0; i < n; ++i)
        {
            const double len = 0.5 + r.nextDouble() * 2.0;
            auto* c = t.addMidiClip(i * 2.6 + r.nextDouble() * 0.1, len);
            auto& seq = c->getSequence();
            for (int k = 0, m = r.nextInt(12); k < m; ++k)
            {
                const double s = r.nextDouble() * len * 0.9, e = juce::jmin(len, s + 0.02 + r.nextDouble());
                const int note = 40 + r.nextInt(40);
                auto on = juce::MidiMessage::noteOn(1, note, (juce::uint8) (1 + r.nextInt(127))); on.setTimeStamp(s);
                auto off = juce::MidiMessage::noteOff(1, note);                                   off.setTimeStamp(e);
                seq.addEvent(on); seq.addEvent(off);
            }
            if (r.nextInt(3) == 0)
            {
                auto pb = juce::MidiMessage::pitchWheel(1, r.nextInt(16384)); pb.setTimeStamp(r.nextDouble() * len);
                seq.addEvent(pb);
            }
            seq.updateMatchedPairs();
        }
    }

    static void addEffects(PluginChain& chain, juce::Random& r, juce::String& about, const juce::String& where)
    {
        static const char* ids[] = { "utawave.eq", "utawave.comp", "utawave.deesser", "utawave.gate",
                                     "utawave.maximizer", "utawave.delay", "utawave.reverb" };
        for (int k = r.nextInt(3); k > 0; --k)
        {
            const char* id = ids[r.nextInt(7)];
            auto fx = BuiltInFactory::create(id);
            for (int p = 0; p < fx->getParamCount(); ++p)
            {
                const auto& pi = fx->getParamInfo(p);
                if (r.nextBool()) fx->setP(p, pi.minV + (pi.maxV - pi.minV) * r.nextFloat());
            }
            about << " / " << where << " " << id;
            chain.addPlugin(std::move(fx));
        }
    }
};
// 種からレートを知るため、先に 1 度だけ引く (Song と同じ順番)
inline double rateOf(juce::int64 seed)
{
    auto r = mixed(seed);
    const double rates[] = { 44100.0, 48000.0, 96000.0 };
    return rates[r.nextInt(3)];
}

inline void writeSource(const juce::File& f, double rate, int chans)
{
    const int n = (int) (rate * 8.0);
    juce::AudioBuffer<float> b(chans, n);
    for (int ch = 0; ch < chans; ++ch)
        for (int i = 0; i < n; ++i)
        {
            const double s = i / rate;
            b.setSample(ch, i, (float) (0.35 * std::sin(6.2831853 * (180.0 + 70.0 * ch + 40.0 * s) * s)
                                        * (0.6 + 0.4 * std::sin(9.0 * s)) + 0.1 * std::sin(6.2831853 * 6500.0 * s)));
        }
    juce::WavAudioFormat waf;
    auto opts = juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(chans).withBitsPerSample(32)
                    .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
    f.deleteFile();
    std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream>(f);
    std::unique_ptr<juce::AudioFormatWriter> w(waf.createWriterFor(os, opts));
    if (w != nullptr) w->writeFromAudioSampleBuffer(b, 0, n);
}

// dir/<レート>/mono.wav, st.wav を作る
inline juce::File sourcesFor(const juce::File& dir, double rate) { return dir.getChildFile(juce::String((int) rate)); }
inline void writeSources(const juce::File& dir)
{
    for (double rate : { 44100.0, 48000.0, 96000.0 })
    {
        sourcesFor(dir, rate).createDirectory();
        writeSource(sourcesFor(dir, rate).getChildFile("mono.wav"), rate, 1);
        writeSource(sourcesFor(dir, rate).getChildFile("st.wav"), rate, 2);
    }
}
} // namespace RandomSong
