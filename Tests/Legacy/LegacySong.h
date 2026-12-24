// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 以前の版で保存した曲を開くテストの共通部分。
// 過去の版でビルドする LegacySongGen.cpp と、今の LegacyProjectTests.cpp の両方が使うので、
// v0.1.0 からある関数だけで書く (新しい関数を足さないこと)。

#pragma once
#include <JuceHeader.h>
#include <array>
#include <cmath>
#include "../../Source/Audio/AudioEngine.h"
#include "../../Source/Tracks/TrackManager.h"
#include "../../Source/Tracks/MidiClip.h"
#include "../../Source/VST/PluginChain.h"
#include "../../Source/Project/ProjectManager.h"

namespace legacy
{
constexpr double kRate   = 48000.0;
constexpr int    kBlock  = 512;
constexpr double kLength = 4.0;   // 再生して比べる長さ (秒)

// 音源は式で作る (リポジトリに音声ファイルを置かないため。どの環境でも同じ音になる)
inline void writeWav(const juce::File& f, int channels, double secs, double freq, double wobble)
{
    juce::AudioBuffer<float> b(channels, (int) (secs * kRate));
    for (int ch = 0; ch < channels; ++ch)
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const double t = i / kRate, w = 6.283185307179586;
            b.setSample(ch, i, (float) (0.25 * std::sin(w * freq * (1.0 + 0.5 * ch) * t) * (0.6 + 0.4 * std::sin(w * wobble * t))));
        }
    f.getParentDirectory().createDirectory();
    f.deleteFile();
    std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream>(f);
    juce::WavAudioFormat wav;
    auto w = wav.createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(kRate).withNumChannels(channels).withBitsPerSample(24));
    if (w != nullptr) w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
}

inline void writeSources(const juce::File& audio)
{
    writeWav(audio.getChildFile("oke.wav"),            2, 4.0, 220.0, 1.5);
    writeWav(audio.getChildFile("vocal 1.wav"),        1, 3.0, 440.0, 2.0);
    writeWav(audio.getChildFile("vocal 2.wav"),        1, 3.0, 554.0, 3.0);
    writeWav(audio.getChildFile("harmony.wav"),        1, 4.0, 330.0, 1.0);
    writeWav(audio.getChildFile("harmony_st.wav"),     1, 4.5, 330.0, 0.7);   // 伸縮したファイルの代わり
}

struct Song
{
    juce::AudioFormatManager fmt;
    TrackManager tm { fmt };
    AudioEngine engine;
    AppSettings settings;
    std::vector<Marker> markers;
    double bpm { 120.0 }, loopStart { 0.0 }, loopEnd { 0.0 }, head { 0.0 }, zoom { 100.0 };
    bool loop { false };
    std::vector<juce::String> missing;

    Song() { fmt.registerBasicFormats(); }

    ProjectManager::State state()
    {
        ProjectManager::State s;
        s.trackManager = &tm;        s.appSettings = &settings;   s.markers = &markers;
        s.bpm = &bpm;                s.loopStartSecs = &loopStart; s.loopEndSecs = &loopEnd;
        s.loopActive = &loop;        s.playheadSecs = &head;      s.pixelsPerBeat = &zoom;
        s.pluginSampleRate = kRate;  s.pluginBlockSize = kBlock;
        s.masterChain = &engine.getMasterChain();
        s.missingFiles = &missing;
        return s;
    }
};

struct Device : public juce::AudioIODevice
{
    Device() : juce::AudioIODevice("Legacy", "Fake") {}
    juce::StringArray getOutputChannelNames() override        { return { "L", "R" }; }
    juce::StringArray getInputChannelNames() override         { return { "In 1", "In 2" }; }
    juce::Array<double> getAvailableSampleRates() override    { return { kRate }; }
    juce::Array<int> getAvailableBufferSizes() override       { return { kBlock }; }
    int getDefaultBufferSize() override                       { return kBlock; }
    juce::String open(const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
    void close() override                                     {}
    bool isOpen() override                                    { return true; }
    void start(juce::AudioIODeviceCallback*) override         {}
    void stop() override                                      {}
    bool isPlaying() override                                 { return false; }
    juce::String getLastError() override                      { return {}; }
    int getCurrentBufferSizeSamples() override                { return kBlock; }
    double getCurrentSampleRate() override                    { return kRate; }
    int getCurrentBitDepth() override                         { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { juce::BigInteger b; b.setRange(0, 2, true); return b; }
    juce::BigInteger getActiveInputChannels() const override  { juce::BigInteger b; b.setRange(0, 2, true); return b; }
    int getOutputLatencyInSamples() override                  { return 0; }
    int getInputLatencyInSamples() override                   { return 0; }
};

// 先頭から再生した音 (利用者が聞いていた音)。書き出しは昔の版に抜けがあったので比べる相手にしない
inline juce::AudioBuffer<float> play(Song& s)
{
    Device dev;
    s.engine.setAppSettings(s.settings);
    s.engine.getMetronome().setBpm(s.settings.initialBpm);
    s.engine.audioDeviceAboutToStart(&dev);
    s.engine.preparePlayback(s.tm);
    s.engine.play();
    juce::AudioBuffer<float> out(2, (int) (kLength * kRate) / kBlock * kBlock), in(2, kBlock);
    in.clear(); out.clear();
    for (int at = 0; at < out.getNumSamples(); at += kBlock)
    {
        float* const o[] { out.getWritePointer(0, at), out.getWritePointer(1, at) };
        s.engine.audioDeviceIOCallbackWithContext(in.getArrayOfReadPointers(), 2, o, 2, kBlock, {});
    }
    s.engine.stop();
    s.engine.audioDeviceStopped();
    return out;
}

// 比べる音の種類: "" = 曲全体 / トラック名 / トラック名 + kReverb (残響あり)
constexpr const char* kReverb = " +reverb";

// 残響の送りとマスターのエフェクトは外して比べる (後の版でわざと直したため。README.md)。
// ソロだと v0.5.x までは CLICK も鳴るので、ほかのトラックをミュートする
inline juce::AudioBuffer<float> playSection(Song& s, const juce::String& section)
{
    const bool reverb = section.endsWith(kReverb);
    const auto name   = section.upToLastOccurrenceOf(kReverb, false, false);
    for (int i = 0; i < s.tm.getTrackCount(); ++i)
        if (auto* t = s.tm.getTrack(i))
        {
            if (! reverb) t->setReverbSend(0.0f);
            if (name.isNotEmpty() && t->getName() != name && t->getName() != "Chorus")   // Chorus = フォルダ
                t->setMuted(true);
        }
    auto& master = s.engine.getMasterChain();
    for (int i = 0; i < master.getNumPlugins(); ++i) master.setBypassed(i, true);
    return play(s);
}

// 音の要約: 2048 サンプルごとの 実効値・最大・平均 (左右)
inline juce::StringArray summary(const juce::AudioBuffer<float>& b)
{
    juce::StringArray lines;
    for (int at = 0; at + 2048 <= b.getNumSamples(); at += 2048)
    {
        juce::String l;
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* p = b.getReadPointer(ch, at);
            double sq = 0.0, sum = 0.0, peak = 0.0;
            for (int i = 0; i < 2048; ++i) { sq += (double) p[i] * p[i]; sum += p[i]; peak = juce::jmax(peak, (double) std::abs(p[i])); }
            for (double v : { std::sqrt(sq / 2048.0), peak, sum / 2048.0 })
                l << juce::String(v, 6) << " ";
        }
        lines.add(l.trimEnd());
    }
    return lines;
}

// 曲の中身を 1 行ずつ書き出す (名前=値)
inline juce::StringArray contents(Song& s)
{
    juce::StringArray o;
    auto n = [](double v) { return juce::String(v, 4); };
    auto b = [](bool v) { return juce::String(v ? 1 : 0); };
    const auto& c = s.settings;
    o.add("tempo=" + n(c.initialBpm) + " meter=" + juce::String(c.meterNumerator) + "/" + juce::String(c.meterDenominator));
    for (auto& t : c.bpmChanges)   o.add("tempoChange=" + n(t.timeSec) + " " + n(t.bpm));
    for (auto& m : c.meterChanges) o.add("meterChange=" + juce::String(m.barIndex) + " " + juce::String(m.numerator) + "/" + juce::String(m.denominator));
    o.add("project=" + n(c.projectSampleRate) + " " + juce::String(c.projectBitDepth) + " import " + juce::String(c.resampleOutputBits));
    o.add("snap=" + juce::String((int) c.snapMode) + " tool=" + juce::String((int) c.toolMode) + " xfade=" + b(c.autoCrossfade) + b(c.zeroCrossingFade)
          + " gain=" + b(c.showClipGain) + " markerColour=" + b(c.useMarkerColors));
    o.add("flow=" + b(c.playheadFollowsSelection) + b(c.retrospectiveEnabled) + b(c.returnToStartOnStop) + b(c.zoomToMousePosition)
          + " count=" + juce::String(c.countInBars) + " preroll=" + n(c.preRollSecs));
    o.add("save=" + juce::String(c.autoSaveIntervalMinutes) + " backups=" + juce::String(c.maxBackups) + " vu=" + n(c.vuReferenceLevel)
          + " lufs=" + n(c.loudnessTargetLufs) + " import=" + b(c.autoNormalizeOnImport) + b(c.stripImportedMetadata) + " guard=" + b(c.exportPeakGuard));
    o.add("transport=" + n(s.bpm) + " loop=" + n(s.loopStart) + "-" + n(s.loopEnd) + " " + b(s.loop) + " head=" + n(s.head) + " zoom=" + n(s.zoom));
    for (auto& m : s.markers) o.add("marker=" + n(m.time) + " " + m.name + " " + m.colour.toString());

    auto fx = [&](PluginChain& ch, const juce::String& where)
    {
        for (int i = 0; i < ch.getNumPlugins(); ++i)
            if (auto* p = ch.getPlugin(i))
            {
                juce::MemoryBlock mb;
                p->getStateInformation(mb);
                juce::PluginDescription d;
                p->fillInPluginDescription(d);
                o.add(where + " fx" + juce::String(i) + "=" + d.fileOrIdentifier + " off=" + b(ch.isBypassed(i)) + " " + (mb.getSize() > 9 ? juce::String::fromUTF8((const char*) mb.getData() + 8, (int) mb.getSize() - 9) : juce::String()).removeCharacters("\r\n"));
            }
    };
    fx(s.engine.getMasterChain(), "master");

    for (int ti = 0; ti < s.tm.getTrackCount(); ++ti)
    {
        auto* t = s.tm.getTrack(ti);
        const juce::String at = "track" + juce::String(ti);
        o.add(at + "=" + t->getName() + " vol=" + n(t->getVolume()) + " pan=" + n(t->getPan()) + " send=" + n(t->getReverbSend())
              + " mute=" + b(t->isMuted()) + " solo=" + b(t->isSoloed()) + " stereo=" + b(t->isStereo()) + " in=" + juce::String(t->getInputChannel())
              + " colour=" + t->getColour().toString() + " height=" + juce::String(t->getMainHeight()));
        if (t->isClickTrack()) o.add(at + " click");
        if (t->isMidiTrack())
            o.add(at + " midi synth=" + b(t->isSynthEnabled()) + " wave=" + juce::String(t->getSynthWaveform())
                  + " oct=" + juce::String(t->getOctaveShift()) + " semi=" + juce::String(t->getSemitoneTranspose()));
        fx(t->getPluginChain(), at);
        for (int li = 0; li < t->getLaneCount(); ++li)
            for (auto& cl : t->getLane(li)->clips)
            {
                juce::String l = at + " lane" + juce::String(li) + "=" + cl->getFile().getFileName() + " name=" + cl->getName()
                    + " at=" + n(cl->getStartPosition()) + " len=" + n(cl->getDuration()) + " offset=" + n(cl->getFileOffset())
                    + " gain=" + n(cl->getGain()) + " fade=" + n(cl->getFadeInSecs()) + "/" + n(cl->getFadeOutSecs())
                    + " curve=" + juce::String((int) cl->getFadeInCurve()) + "/" + juce::String((int) cl->getFadeOutCurve());
                if (cl->hasCustomColour()) l << " colour=" << cl->getColour().toString();
                for (auto& gp : cl->getGainPoints()) l << " (" << n(gp.time) << " " << n(gp.dB) << ")";
                o.add(l);
            }
        for (int ci = 0; ci < t->getMidiClipCount(); ++ci)
        {
            auto* mc = t->getMidiClip(ci);
            o.add(at + " midi=" + mc->getName() + " at=" + n(mc->getStartPosition()) + " len=" + n(mc->getDuration()) + " ch=" + juce::String(mc->getChannel()));
            for (int e = 0; e < mc->getSequence().getNumEvents(); ++e)
            {
                const auto& m = mc->getSequence().getEventPointer(e)->message;
                o.add(at + "   " + n(m.getTimeStamp()) + " " + juce::String::toHexString(m.getRawData(), m.getRawDataSize()));
            }
        }
    }
    return o;
}
} // namespace legacy
