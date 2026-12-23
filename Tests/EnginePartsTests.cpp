// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 再生と書き出しが共通で使う部品 (EngineParts.h / LevelMeter.h / Declicker.h / MixBus.h) のテスト。
// エンジン全体の動きは EngineSessionTests / PlaybackExportTests / AudioEngineTests が見る。

#include <JuceHeader.h>
#include "../Source/Audio/Declicker.h"
#include "../Source/Audio/EngineParts.h"
#include "../Source/Audio/LevelMeter.h"
#include <limits>

using namespace EngineParts;

struct EnginePartsTests : public juce::UnitTest
{
    EnginePartsTests() : juce::UnitTest("Engine parts") {}

    using Events = std::vector<juce::MidiMessage>;

    static juce::AudioBuffer<float> constant(float l, float r, int n)
    {
        juce::AudioBuffer<float> b(2, n);
        juce::FloatVectorOperations::fill(b.getWritePointer(0), l, n);
        juce::FloatVectorOperations::fill(b.getWritePointer(1), r, n);
        return b;
    }

    static juce::MidiMessage at(juce::MidiMessage m, double secs) { m.setTimeStamp(secs); return m; }

    static juce::StringArray describe(const juce::MidiBuffer& mb)
    {
        juce::StringArray out;
        for (const auto meta : mb)
        {
            const auto m = meta.getMessage();
            const juce::String pos = "@" + juce::String(meta.samplePosition);
            if      (m.isNoteOn())          out.add("on" + juce::String(m.getNoteNumber()) + "v" + juce::String((int) m.getVelocity()) + pos);
            else if (m.isNoteOff())         out.add("off" + juce::String(m.getNoteNumber()) + pos);
            else if (m.isAllNotesOff())     out.add("alloff" + pos);
            else if (m.isController())      out.add("cc" + juce::String(m.getControllerNumber()) + "=" + juce::String(m.getControllerValue()) + pos);
            else if (m.isProgramChange())   out.add("pc" + juce::String(m.getProgramChangeNumber()) + pos);
            else if (m.isPitchWheel())      out.add("pb" + juce::String(m.getPitchWheelValue()) + pos);
            else if (m.isChannelPressure()) out.add("cp" + juce::String(m.getChannelPressureValue()) + pos);
        }
        return out;
    }

    void runTest() override
    {
        testMixing();
        testAudible();
        testMidiState();
        testMidiBlocks();
        testMeters();
        testDeclicker();
    }

    void testMixing()
    {
        beginTest("a bus is emptied only by the first track of each block");
        MixBus bus;
        bus.buf = constant(9.0f, 9.0f, 64);   // 前のブロックの残り
        addStereo(bus.begin(32), constant(1.0f, 2.0f, 32), 32, { 0.5f, 0.25f });
        addStereo(bus.begin(32), constant(1.0f, 1.0f, 32), 32, {});
        expectEquals(bus.buf.getNumSamples(), 32);
        expectEquals(bus.buf.getSample(0, 31), 1.5f);
        expectEquals(bus.buf.getSample(1, 31), 1.5f);
        bus.fed = false;
        expectEquals(bus.begin(64).getMagnitude(0, 64), 0.0f);

        beginTest("fader, pan and reverb send");
        juce::AudioFormatManager fmt; juce::AudioThumbnailCache cache { 4 };
        Track t("t", fmt, cache);
        t.setVolume(-6.0f); t.setPan(0.5f); t.setReverbSend(0.5f);
        const auto g = trackGains(&t);
        expectWithinAbsoluteError(g.r, 0.5012f, 0.001f);
        expectWithinAbsoluteError(g.l, 0.2506f, 0.001f);
        auto dest = constant(0.0f, 0.0f, 16);
        MixBus send;
        mixPostFader(&t, constant(1.0f, 1.0f, 16), 16, g, dest, send);
        expectEquals(dest.getSample(0, 7), g.l);
        expectEquals(dest.getSample(1, 7), g.r);
        expect(send.fed);
        expectWithinAbsoluteError(send.buf.getSample(1, 7), g.r * Track::reverbSendGain(0.5f), 1.0e-6f);

        t.setReverbSend(0.0f);
        MixBus unused;
        mixPostFader(&t, constant(1.0f, 1.0f, 16), 16, g, dest, unused);
        expect(! unused.fed, "no send, no reverb work");
        expectEquals(trackGains(nullptr).l, 1.0f);
    }

    void testAudible()
    {
        beginTest("mute and solo, inherited from the folder");
        juce::AudioFormatManager fmt; juce::AudioThumbnailCache cache { 4 };
        Track t("t", fmt, cache), folder("f", fmt, cache);
        auto audible = [&](bool tMute, bool tSolo, bool fMute, bool fSolo, bool inFolder, bool anySolo)
        {
            t.setMuted(tMute); t.setSoloed(tSolo); folder.setMuted(fMute); folder.setSoloed(fSolo);
            return isAudible(t, inFolder ? &folder : nullptr, anySolo);
        };
        for (int bits = 0; bits < 64; ++bits)
        {
            const bool tm = bits & 1, ts = bits & 2, fm = bits & 4, fs = bits & 8, in = bits & 16, any = bits & 32;
            const bool expected = ! tm && ! (in && fm) && (! any || ts || (in && fs));
            expect(audible(tm, ts, fm, fs, in, any) == expected, "case " + juce::String(bits));
        }
    }

    void testMidiState()
    {
        beginTest("state before the start: controllers, then program, bend and pressure");
        const Events e {
            at(juce::MidiMessage::programChange(1, 5), 0.0),
            at(juce::MidiMessage::controllerEvent(1, 7, 90), 0.1),
            at(juce::MidiMessage::controllerEvent(1, 7, 70), 0.2),
            at(juce::MidiMessage::pitchWheel(1, 12000), 0.3),
            at(juce::MidiMessage::channelPressureChange(1, 33), 0.4),
            at(juce::MidiMessage::programChange(1, 9), 1.0),
            at(juce::MidiMessage::controllerEvent(1, 64, 127), 1.5),
        };
        juce::MidiBuffer mb;
        addStateBefore(mb, e, 1.0);   // ちょうど 1.0 秒のものは、これから鳴らす側
        expectEquals(describe(mb).joinIntoString(" "), juce::String("cc7=70@0 cc64=0@0 pc5@0 pb12000@0 cp33@0"));

        beginTest("rewinding puts the bend and the pedal back");
        mb.clear();
        addStateBefore(mb, e, 0.0);
        expectEquals(describe(mb).joinIntoString(" "), juce::String("cc64=0@0 pb8192@0 cp0@0"));

        beginTest("held notes are played again at the new pitch");
        const Events notes {
            at(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 80), 0.0),
            at(juce::MidiMessage::noteOn(1, 64, (juce::uint8) 90), 0.1),
            at(juce::MidiMessage::noteOff(1, 60), 0.5),
            at(juce::MidiMessage::noteOn(1, 126, (juce::uint8) 50), 0.6),
            at(juce::MidiMessage::noteOn(1, 67, (juce::uint8) 100), 1.0),
        };
        mb.clear();
        addHeldNotes(mb, notes, 1.0, 5);
        expectEquals(describe(mb).joinIntoString(" "), juce::String("on69v90@0 on127v50@0"));

        beginTest("stopping sends a note-off for each note that the clip uses");
        mb.clear();
        addClipNotesOff(mb, notes, 5, false);
        expectEquals(describe(mb).joinIntoString(" "), juce::String("off65@0 off69@0 off72@0 off127@0"));
        mb.clear();
        addClipNotesOff(mb, notes, 0, true);
        const auto all = describe(mb);
        expectEquals(all.size(), 4 + 16 * 2);
        expect(all.contains("cc64=0@0") && all.contains("alloff@0"));
        mb.clear();
        addAllNotesOff(mb);
        expectEquals(mb.getNumEvents(), 16);
    }

    void testMidiBlocks()
    {
        beginTest("each event is sent exactly once, whatever the block sizes");
        juce::Random r(3);
        for (int round = 0; round < 20; ++round)
        {
            const double rate = round % 2 == 0 ? 48000.0 : 44100.0;
            Events e;
            for (int i = 0; i < 200; ++i)
                e.push_back(at(juce::MidiMessage::noteOn(1, 40 + i % 50, (juce::uint8) (1 + i % 120)), r.nextInt(48000) / 48000.0));
            std::stable_sort(e.begin(), e.end(), [](auto& a, auto& b) { return a.getTimeStamp() < b.getTimeStamp(); });

            int sent = 0;
            juce::int64 pos = 0;
            while (pos < (juce::int64) rate + 10)
            {
                const int n = 1 + r.nextInt(700);
                juce::MidiBuffer mb;
                addBlockEvents(mb, e, (double) pos / rate, (double) (pos + n) / rate, n, rate, 3);
                for (const auto meta : mb)
                {
                    const auto& original = e[(size_t) sent];
                    expect(meta.samplePosition >= 0 && meta.samplePosition < n);
                    expect(std::abs((double) (pos + meta.samplePosition) - original.getTimeStamp() * rate) <= 1.01, "in the right place");
                    expectEquals(meta.getMessage().getNoteNumber(), original.getNoteNumber() + 3);
                    ++sent;
                }
                pos += n;
            }
            expectEquals(sent, (int) e.size());
        }
    }

    void testMeters()
    {
        beginTest("meters: level, fall and broken values");
        LevelMeter m;
        expectEquals(m.peakDb.load(), -96.0f);
        const float coef = LevelMeter::coefFor(48000.0, 480);
        for (int i = 0; i < 300; ++i) m.measure(0.5f, coef);   // 3 秒
        expectWithinAbsoluteError(m.peakDb.load(), -6.02f, 0.01f);
        expectWithinAbsoluteError(m.vuDb.load(), -6.02f, 0.01f);
        m.measure(std::numeric_limits<float>::quiet_NaN(), coef);
        m.measure(std::numeric_limits<float>::infinity(), coef);
        expect(std::isfinite(m.vuDb.load()) && std::isfinite(m.peakDb.load()));
        int blocks = 0;
        m.measure(1.0f, coef);
        while (m.peakDb.load() > -96.0f && blocks < 1000) { m.decay(coef); ++blocks; }
        expect(blocks > 20 && blocks < 100, "falls in about half a second: " + juce::String(blocks));
        for (int i = 0; i < 1000; ++i) m.decay(coef);
        expect(m.isSilent());

        beginTest("VU needle moves the same with any block size");
        float levels[3];
        const int sizes[3] = { 64, 480, 2400 };
        for (int k = 0; k < 3; ++k)
        {
            LevelMeter v;
            for (int done = 0; done < 14400; done += sizes[k]) v.measure(1.0f, LevelMeter::coefFor(48000.0, sizes[k]));   // 0.3 秒
            levels[k] = v.vu;
        }
        expectWithinAbsoluteError(levels[0], 0.632f, 0.002f);
        expectWithinAbsoluteError(levels[1], 0.632f, 0.002f);
        expectWithinAbsoluteError(levels[2], 0.632f, 0.002f);

        beginTest("stereo meter follows the fader and the pan");
        StereoMeter s;
        s.measure(constant(0.5f, -0.5f, 64), 64, coef, { 1.0f, 0.5f });
        expectWithinAbsoluteError(s.l.peakDb.load(), -6.02f, 0.01f);
        expectWithinAbsoluteError(s.r.peakDb.load(), -12.04f, 0.01f);
        for (int i = 0; i < 2000; ++i) s.decay(coef);
        expect(s.l.isSilent() && s.r.isSilent());
    }

    void testDeclicker()
    {
        beginTest("a sudden change becomes a short slope, with any block size");
        juce::Random r(9);
        for (int round = 0; round < 30; ++round)
        {
            Declicker d;
            const int length = round % 2 == 0 ? 256 : 64;
            auto before = constant(0.8f, -0.8f, 100);
            d.process(before, 100);
            expectEquals(before.getSample(0, 99), 0.8f);   // 始めていない時は何も変えない
            d.start(length);
            float last = 0.8f, biggest = 0.0f;
            for (int done = 0; done < 600; )
            {
                const int n = 1 + r.nextInt(200);
                auto after = constant(-0.6f, 0.6f, n);
                d.process(after, n);
                for (int i = 0; i < n; ++i, ++done)
                {
                    const float v = after.getSample(0, i);
                    biggest = juce::jmax(biggest, std::abs(v - last));
                    last = v;
                    if (done >= length) expectEquals(v, -0.6f);
                    expectWithinAbsoluteError(after.getSample(1, i), -v, 1.0e-6f);
                }
            }
            expect(biggest <= 1.4f / (float) length + 1.0e-4f, "no click: " + juce::String(biggest));
        }

        beginTest("after a stop, the sound comes in from silence");
        Declicker d;
        auto loud = constant(1.0f, 1.0f, 64);
        d.process(loud, 64);
        d.reset();
        d.start(256);
        auto next = constant(1.0f, 1.0f, 64);
        d.process(next, 64);
        expectEquals(next.getSample(0, 0), 0.0f);
        expect(next.getSample(0, 63) < 0.3f);
    }
};

static EnginePartsTests enginePartsTests;
