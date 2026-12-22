// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — クリップの加工 (タイムストレッチ / キー変更の取り消し / ファイルの差し替え / 無音カット)、
// マーカー、クリップ名の編集、MIDI 録音の配置のユニットテスト
//
// 本物の TimelineView を画面に載せずに動かす。音の位置は、目印の音 (短い 1 kHz) を決まった時刻に
// 置いたファイルを使い、本物の書き出しで「何秒に聞こえるか」を測る。
// 変換の進み具合を出す画面が開かないように、伸縮後のファイルは先に作っておく (アプリも同名があれば使う)。
// 尺は 120 BPM・1 拍 100px = 1 秒 200px・スナップ無し。expect は ASCII。

#include <JuceHeader.h>
#include "../Source/UI/TimelineView.h"
#include "../Source/Tracks/TrackManager.h"
#include "../Source/Tracks/MidiClip.h"
#include "../Source/Audio/AudioEngine.h"
#include "../Source/Audio/PitchEngine.h"
#include "../Source/Edit/ClipStretchMath.h"
#include "../Source/Edit/EditActions.h"
#include "../Source/Edit/SilenceDetector.h"

namespace
{

class TimelineClipToolsTests : public juce::UnitTest
{
public:
    TimelineClipToolsTests() : juce::UnitTest("Timeline clip tools") {}

    static constexpr double kSr = 48000.0;
    juce::File dir;

    struct Scene
    {
        juce::AudioFormatManager fmt;
        TrackManager             tm { fmt };
        juce::UndoManager        undo;
        TimelineView             tv { tm };
        juce::Component&         comp { tv };
        std::vector<std::unique_ptr<AudioClip>> deferred;

        explicit Scene(SnapMode snap = SnapMode::Off)
        {
            fmt.registerBasicFormats();
            tm.addTrack("T1");
            AppSettings s;
            s.snapMode = snap;
            s.playheadFollowsSelection = false;
            tv.setAppSettings(s);
            tv.setBpm(120.0);
            tv.setSize(3400, 900);
            tv.setHorizontalZoom(100.0);
            tv.setUndoManager(&undo);
            tv.setEditChangeCallback([] {});
            tv.setEditBeforeChangeCallback([this] (std::vector<std::unique_ptr<AudioClip>>&& gone)
                                           { for (auto& c : gone) deferred.push_back(std::move(c)); });
            tv.refresh();
        }
        Track* track() { return tm.getTrack(0); }
        AudioClip* add(const juce::File& f, double start, double dur, double offset)
        {
            auto* c = track()->getLane(0)->addClip(f, start, dur, track()->getFormatManager(), track()->getThumbnailCache());
            c->setFileOffset(offset);
            c->setFadeInSecs(0.0f);
            c->setFadeOutSecs(0.0f);
            tv.refresh();
            return c;
        }
        AudioClip* clip(int i) { return track()->getLane(0)->clips[(size_t) i].get(); }
        int        count()     { return (int) track()->getLane(0)->clips.size(); }
        float x(double sec) const { return (float) (sec * 200.0); }
        float y(double part)      { return (float) (tv.getContentAreaForTests().getY() + tm.getTrackY(0) + track()->getMainHeight() * part); }
        juce::MouseEvent ev(juce::Point<float> p, int clicks = 1)
        {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p, juce::ModifierKeys::leftButtonModifier,
                                    0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &tv, &tv, juce::Time::getCurrentTime(), p,
                                    juce::Time::getCurrentTime(), clicks, false);
        }
        juce::TextEditor* editor()
        {
            for (auto* c : tv.getChildren()) if (auto* e = dynamic_cast<juce::TextEditor*>(c)) return e;
            return nullptr;
        }
        // クリップの全項目を文字にしたもの
        juce::String state()
        {
            juce::String s;
            for (auto& c : track()->getLane(0)->clips)
            {
                const auto& st = c->getStretch();
                s << c->getFile().getFileName() << " " << juce::String(c->getStartPosition(), 9) << " " << juce::String(c->getDuration(), 9)
                  << " " << juce::String(c->getFileOffset(), 9) << " fade " << c->getFadeInSecs() << "/" << c->getFadeOutSecs()
                  << " st " << st.ratio << " " << st.source.getFileName() << " " << st.srcStart << " " << st.semitones << " pts";
                for (auto& p : c->getGainPoints()) s << " " << juce::String(p.time, 6) << ":" << p.dB;
                s << "\n";
            }
            return s;
        }
    };

    // times の各秒から 60 ms の目印の音 (1 kHz) が入ったファイル
    juce::File makeMarks(const juce::String& name, double secs, const std::vector<double>& times, float level = 0.5f,
                         float noise = 0.0f, double sr = kSr)
    {
        auto f = dir.getChildFile(name + ".wav");
        juce::AudioBuffer<float> b(1, (int) (secs * sr));
        juce::Random r(3);
        for (int i = 0; i < b.getNumSamples(); ++i) b.setSample(0, i, noise * (r.nextFloat() * 2.0f - 1.0f));
        for (double t : times)
            for (int i = 0; i < (int) (0.060 * sr); ++i)
                b.addSample(0, (int) std::llround(t * sr) + i, level * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 1000.0 * i / sr));
        write(f, b, sr);
        return f;
    }
    static void write(const juce::File& f, const juce::AudioBuffer<float>& b, double sr)
    {
        std::unique_ptr<juce::OutputStream> os = f.createOutputStream();
        auto w = juce::WavAudioFormat().createWriterFor(os, juce::AudioFormatWriterOptions{}
            .withSampleRate(sr).withNumChannels(b.getNumChannels()).withBitsPerSample(32)
            .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        if (w != nullptr) w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
    }
    juce::AudioBuffer<float> render(Scene& s, double secs)
    {
        AudioEngine engine;
        engine.preparePlayback(s.tm);
        juce::AudioBuffer<float> out;
        engine.renderOfflineRange(0.0, secs, out);
        engine.shutdown();
        return out;
    }
    // 目印の音の始まり (無音のあと、山の半分を超えた所)
    static std::vector<double> marksIn(const juce::AudioBuffer<float>& b)
    {
        std::vector<double> out;
        const float limit = b.getMagnitude(0, 0, b.getNumSamples()) * 0.4f;
        int quiet = 100000;
        for (int i = 0; i < b.getNumSamples() && limit > 0.0f; ++i)
        {
            if (std::abs(b.getSample(0, i)) < limit) { ++quiet; continue; }
            if (quiet > (int) (0.080 * kSr)) out.push_back(i / kSr);
            quiet = 0;
        }
        return out;
    }
    void expectMarks(const juce::AudioBuffer<float>& b, const std::vector<double>& want, const juce::String& what, double tol = 0.015)
    {
        const auto got = marksIn(b);
        juce::String s = what + ": marks at";
        for (double t : got) s << " " << juce::String(t, 4);
        s << ", expected";
        for (double t : want) s << " " << juce::String(t, 4);
        bool ok = got.size() == want.size();
        for (size_t i = 0; ok && i < got.size(); ++i) ok = std::abs(got[i] - want[i]) < tol;
        expect(ok, s);
    }
    // applyClipStretch が作るファイルを先に作る (進み具合の画面を開かせない)
    void renderAhead(Scene& s, const juce::File& source, double from, double len, double ratio, double semis, double fileSecs, double sr = kSr)
    {
        const auto region = ClipStretchMath::renderRegion({ from, len }, fileSecs);
        const auto start  = (juce::int64) std::llround(region.start * sr), n = (juce::int64) std::llround(region.duration * sr);
        const int  k = juce::roundToInt(semis);
        const auto f = source.getSiblingFile(source.getFileNameWithoutExtension() + "_st" + juce::String(juce::roundToInt(ratio * 10000.0))
                                             + (k != 0 ? "_k" + juce::String(k > 0 ? "+" : "") + juce::String(k) : juce::String())
                                             + "_" + juce::String(start) + "_" + juce::String(n) + ".wav");
        if (! f.existsAsFile()) expect(PitchEngine::renderRegion(source, f, s.fmt, start, n, semis, ratio), "setup: rendered ahead");
    }
    template <class Fn> void edit(Scene& s, const juce::String& what, Fn&& fn)
    {
        const auto before = s.state();
        fn();
        const auto after = s.state();
        expect(after != before, what + ": something changed");
        s.undo.undo();
        expect(s.state() == before, what + ": one undo restores everything\n" + s.state() + "expected\n" + before);
        s.undo.redo();
        expect(s.state() == after, what + ": redo gives the same result\n" + s.state() + "expected\n" + after);
    }

    void runTest() override
    {
        dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                  .getChildFile("UtawaveClipTools_" + juce::String::toHexString(juce::Random::getSystemRandom().nextInt64()));
        dir.createDirectory();
        testStretch();
        testStretchDrag();
        testKeyAndFiles();
        testStripSilence();
        testStripSilenceRandom();
        testMarkers();
        testMarkerNames();
        testClipName();
        testRecordedMidi();
        dir.deleteRecursively();
    }

    void testStretch()
    {
        beginTest("stretching puts every sound where it should be, however often it is repeated");
        const auto src = makeMarks("Voice", 10.0, { 1.0, 2.0, 3.0, 4.5, 6.0, 8.0 });
        Scene s;
        auto* c = s.add(src, 1.0, 4.0, 1.5);                    // 元の 1.5〜5.5 秒 = 目印 2.0 / 3.0 / 4.5
        c->getGainPointsRW() = { { 0.0, 0.0f }, { 2.0, -3.0f } };
        c->setFadeOutSecs(0.05f);
        const auto original = s.state();
        expectMarks(render(s, 7.0), { 1.5, 2.5, 4.0 }, "before", 0.002);

        renderAhead(s, src, 1.5, 4.0, 1.5, 0.0, 10.0);
        edit(s, "x1.5", [&] { expect(s.tv.applyClipStretch(s.track(), c, 1.5, false), "stretched"); });
        expectWithinAbsoluteError(c->getStartPosition(), 1.0, 1.0e-9, "right corner: the start stays");
        expectWithinAbsoluteError(c->getDuration(), 6.0, 1.0e-9, "length x1.5");
        expectWithinAbsoluteError(c->getGainPoints()[1].time, 3.0, 1.0e-9, "the volume curve is stretched too");
        expectMarks(render(s, 8.0), { 1.0 + 0.75, 1.0 + 2.25, 1.0 + 4.5 }, "x1.5");

        renderAhead(s, src, 1.5, 4.0, 0.75, 0.0, 10.0);
        edit(s, "then x0.75 from the left corner", [&] { s.tv.applyClipStretch(s.track(), c, 0.75, true); });
        expectWithinAbsoluteError(c->getEndPosition(), 7.0, 1.0e-9, "left corner: the end stays");
        expectWithinAbsoluteError(c->getDuration(), 3.0, 1.0e-9, "measured from the original, not from the last result");
        expectMarks(render(s, 8.0), { 4.0 + 0.375, 4.0 + 1.125, 4.0 + 2.25 }, "x0.75");

        edit(s, "back to 100%", [&] { s.tv.applyClipStretch(s.track(), c, 1.0, true); });
        expect(c->getFile() == src && ! c->getStretch().isActive(), "the original file is used again");
        expectWithinAbsoluteError(c->getStartPosition(), 3.0, 1.0e-6, "100%: the end stayed");
        expectWithinAbsoluteError(c->getFileOffset(), 1.5, 1.0e-6, "100%: same part of the file");
        expectMarks(render(s, 8.0), { 3.5, 4.5, 6.0 }, "100%", 0.002);
        s.undo.undo(); s.undo.undo(); s.undo.undo();
        expect(s.state() == original, "undoing all three gives the first state");

        // 伸ばしてから分割 → 片方だけ 100% に戻しても、鳴っていた場所の音になる
        s.undo.redo();
        s.comp.mouseDown(altEvent(s, 3.0)); s.comp.mouseUp(altEvent(s, 3.0));
        expectEquals(s.count(), 2, "split");
        auto* right = s.clip(0)->getStartPosition() > 2.0 ? s.clip(0) : s.clip(1);
        expectMarks(render(s, 8.0), { 1.75, 3.25, 5.5 }, "split keeps the sound");
        const double from = right->getStartPosition();
        s.tv.applyClipStretch(s.track(), right, 1.0, false);
        expect(right->getFile() == src, "the right piece uses the original file");
        // 右の片は元の 1.5 + 2.0 / 1.5 秒から
        const double srcFrom = 1.5 + (from - 1.0) / 1.5;
        expectWithinAbsoluteError(right->getFileOffset(), srcFrom, 1.0e-6, "the right piece starts at the same sound");
        expectMarks(render(s, 8.0), { 1.75, from + 3.0 - srcFrom, from + 4.5 - srcFrom }, "right piece at 100%");

        beginTest("stretching works at the ends of the file and at other sample rates, and has limits");
        {
            const auto other = makeMarks("Cd", 3.0, { 0.0, 1.0, 2.5 }, 0.5f, 0.0f, 44100.0);
            Scene t;
            auto* whole = t.add(other, 2.0, 3.0, 0.0);
            renderAhead(t, other, 0.0, 3.0, 2.0, 0.0, 3.0, 44100.0);
            expect(t.tv.applyClipStretch(t.track(), whole, 9.0, false), "too much is limited to x2");
            expectWithinAbsoluteError(whole->getDuration(), 6.0, 1.0e-6, "x2");
            std::unique_ptr<juce::AudioFormatReader> r(t.fmt.createReaderFor(whole->getFile()));
            expect(r != nullptr && r->lengthInSamples >= (juce::int64) (6.0 * 44100.0) - 1, "the new file covers the whole clip");
            expect(r != nullptr && r->sampleRate == 44100.0, "same sample rate as the original");
            expect(other.deleteFile() && whole->getFile().existsAsFile(), "setup: original removed");
        }
    }
    juce::MouseEvent altEvent(Scene& s, double sec)
    {
        const juce::Point<float> p { s.x(sec), s.y(0.7) };
        return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p,
                                juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier),
                                0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &s.tv, &s.tv, juce::Time::getCurrentTime(), p, juce::Time::getCurrentTime(), 1, false);
    }

    void testStretchDrag()
    {
        beginTest("dragging the lower corners stretches, only when the setting is on");
        const auto src = makeMarks("Drag", 6.0, { 1.0, 3.0 });
        for (const bool on : { false, true })
        {
            Scene s;
            auto* c = s.add(src, 2.0, 4.0, 1.0);
            s.tv.setTimeStretchEnabled(on);
            renderAhead(s, src, 1.0, 4.0, 1.25, 0.0, 6.0);
            const float low = (float) (s.tv.getContentAreaForTests().getY() + s.tm.getTrackY(0) + s.track()->getMainHeight() - 5);
            const juce::Point<float> a { s.x(6.0) - 4.0f, low }, b { s.x(7.0), low };
            const auto before = s.state();
            s.comp.mouseDown(s.ev(a)); s.comp.mouseDrag(s.ev(b));
            if (on) expect(s.state() == before, "nothing changes until the mouse is released");
            s.comp.mouseUp(s.ev(b));
            juce::MessageManager::getInstance()->runDispatchLoopUntil(60);
            expect(c->getStretch().isActive() == on, on ? "stretched" : "setting off: not stretched");
            if (! on) continue;
            expectWithinAbsoluteError(c->getEndPosition(), 7.0, 0.001, "the end follows the mouse");
            expectWithinAbsoluteError(c->getStretch().ratio, 1.25, 1.0e-4, "ratio");
            s.undo.undo();
            expect(s.state() == before, "one undo");
            // 角をクリックしただけ (手ぶれ 2px) では何も起きない
            s.comp.mouseDown(s.ev(a)); s.comp.mouseDrag(s.ev(a.translated(2.0f, 0.0f))); s.comp.mouseUp(s.ev(a.translated(2.0f, 0.0f)));
            juce::MessageManager::getInstance()->runDispatchLoopUntil(60);
            expect(s.state() == before, "a shaky click does nothing");
        }
    }

    void testKeyAndFiles()
    {
        beginTest("changing the key of a stretched clip keeps its length, and file swaps can be undone");
        const auto src = makeMarks("Key", 6.0, { 1.0, 3.0 });
        Scene s;
        auto* c = s.add(src, 1.0, 4.0, 0.5);
        renderAhead(s, src, 0.5, 4.0, 1.2, 0.0, 6.0);
        renderAhead(s, src, 0.5, 4.0, 1.2, 3.0, 6.0);
        renderAhead(s, src, 0.5, 4.0, 0.8, 3.0, 6.0);
        s.tv.applyClipStretch(s.track(), c, 1.2, false);
        edit(s, "+3", [&] { s.tv.applyClipStretch(s.track(), c, 1.2, false, 3.0); });
        expectEquals(c->getStretch().semitones, 3.0, "key is remembered");
        expectWithinAbsoluteError(c->getDuration(), 4.8, 1.0e-9, "length does not change with the key");
        expectMarks(render(s, 7.0), { 1.0 + 0.6, 1.0 + 3.0 }, "+3 keeps the timing");
        edit(s, "stretch again", [&] { s.tv.applyClipStretch(s.track(), c, 0.8, false); });
        expectEquals(c->getStretch().semitones, 3.0, "stretching again keeps the key");
        expectMarks(render(s, 7.0), { 1.0 + 0.4, 1.0 + 2.0 }, "x0.8 with +3");

        // 伸縮していないクリップのキー変更 (ファイルの差し替え)
        const auto up = src.getSiblingFile("Key_pitch+2.wav");
        expect(PitchEngine::processFile(src, up, s.fmt, 2.0, 32, {}), "setup: key changed file");
        Scene k;
        auto* d = k.add(src, 0.0, 4.0, 0.5);
        edit(k, "key", [&] { k.tv.setClipFileUndoable(d, up); });
        expect(d->getFile() == up, "file swapped");
        const int steps = k.undo.getUndoDescriptions().size();
        k.tv.setClipFileUndoable(d, up);
        expectEquals(k.undo.getUndoDescriptions().size(), steps, "same file: no undo step");
        // キー変更済みを伸ばすと、元のファイルから一度に作り直す
        renderAhead(k, src, 0.5, 4.0, 1.5, 2.0, 6.0);
        edit(k, "stretch a key-changed clip", [&] { k.tv.applyClipStretch(k.track(), d, 1.5, false); });
        expect(d->getStretch().source == src && d->getStretch().semitones == 2.0, "made from the original with the key");
        edit(k, "back to 100%", [&] { k.tv.applyClipStretch(k.track(), d, 1.0, false); });
        expect(d->getFile() == up, "100% goes back to the key-changed file");
        expectWithinAbsoluteError(d->getFileOffset(), 0.5, 1.0e-6, "100%: same part");

        // サンプリングレートの変換: 同じファイルを使う全クリップを一度に差し替える (伸縮の元も)
        const auto conv = src.getSiblingFile("Key_48000Hz.wav");
        expect(src.copyFileTo(conv), "setup");
        Scene m;
        auto* p = m.add(src, 0.0, 1.0, 0.0);
        auto* q = m.add(src, 2.0, 4.0, 0.5);
        renderAhead(m, src, 0.5, 4.0, 1.2, 0.0, 6.0);
        m.tv.applyClipStretch(m.track(), q, 1.2, false);
        const auto stretched = q->getFile();
        edit(m, "convert", [&] { expectEquals(m.tv.replaceClipFilesUndoable({ { src.getFullPathName(), conv } }, "convert"), 2, "both clips"); });
        expect(p->getFile() == conv && q->getFile() == stretched && q->getStretch().source == conv, "file and stretch source are replaced");
        expectEquals(m.tv.replaceClipFilesUndoable({ { "/nowhere.wav", conv } }, "none"), 0, "nothing to replace");
    }

    // 画面の「適用」と同じ手順
    int strip(Scene& s, AudioClip* c, float thresholdDb, double minSilence, double pad, double fade)
    {
        const auto silence = SilenceDetector::detect(c->getFile(), c->getFileOffset(), c->getDuration(),
                                                     juce::Decibels::decibelsToGain(thresholdDb), minSilence, s.fmt);
        const auto keep = SilenceDetector::regionsToKeep(silence, c->getDuration(), pad, pad);
        if (silence.empty() || keep.empty()) return 0;
        std::vector<EditActions::StripSilenceAction::Segment> segs;
        for (auto& r : keep) segs.push_back({ r.start, r.end });
        s.undo.beginNewTransaction();
        s.undo.perform(new EditActions::StripSilenceAction(s.track()->getLane(0), c, std::move(segs), fade, s.track()->getFormatManager(),
                                                           s.track()->getThumbnailCache(), [] {},
                                                           [&s] (std::vector<std::unique_ptr<AudioClip>>&& gone) { for (auto& g : gone) s.deferred.push_back(std::move(g)); }));
        return (int) keep.size();
    }
    void testStripSilence()
    {
        beginTest("silence is found where the clip plays, not from the top of the file");
        juce::AudioFormatManager fmt;
        fmt.registerBasicFormats();
        const auto f = makeMarks("Phrases", 8.0, { 0.5, 2.0, 2.2, 5.0 }, 0.5f, 0.001f);
        auto at = [&] (double offset, double dur, float db, double minLen)
        {
            juce::String s;
            for (auto& r : SilenceDetector::detect(f, offset, dur, juce::Decibels::decibelsToGain(db), minLen, fmt))
                s << juce::String(r.start, 2) << "-" << juce::String(r.end, 2) << " ";
            return s.trim();
        };
        expectEquals(at(0.0, 8.0, -40.0f, 0.3), juce::String("0.00-0.50 0.56-2.00 2.26-5.00 5.06-8.00"), "whole file");
        expectEquals(at(1.5, 4.0, -40.0f, 0.3), juce::String("0.00-0.50 0.76-3.50 3.56-4.00"), "trimmed clip: times count from the clip start");
        expectEquals(at(0.0, 8.0, -40.0f, 1.0), juce::String("0.56-2.00 2.26-5.00 5.06-8.00"), "short gaps are kept");
        expectEquals(at(0.0, 8.0, -70.0f, 0.3), juce::String(), "noise above the limit is not silence");
        expectEquals(at(2.0, 0.06, -40.0f, 0.1), juce::String(), "no silence inside a phrase");
        expectEquals(at(9.0, 1.0, -40.0f, 0.1), juce::String(), "past the end of the file");
        expect(SilenceDetector::detect(dir.getChildFile("missing.wav"), 0.0, 1.0, 0.1f, 0.1, fmt).empty(), "missing file");

        beginTest("cutting silence keeps every phrase in place");
        Scene s;
        auto* c = s.add(f, 1.0, 6.0, 0.3);
        edit(s, "strip", [&] { expectEquals(strip(s, c, -40.0f, 0.3, 0.05, 0.005), 3, "three pieces"); });
        expectEquals(s.count(), 3, "three clips");
        expectMarks(render(s, 8.0), { 1.2, 2.7, 2.9, 5.7 }, "phrases stay", 0.002);
    }
    void testStripSilenceRandom()
    {
        beginTest("random phrases: nothing audible is lost and long silence is really gone");
        for (int seed = 1; seed <= 12; ++seed)
        {
            juce::Random r(seed);
            const double sr = r.nextBool() ? 48000.0 : 44100.0;
            std::vector<double> times;
            for (double t = r.nextDouble(); t < 7.8; t += 0.07 + r.nextDouble() * 1.5) times.push_back(t);
            const auto f = makeMarks("Rnd" + juce::String(seed), 8.0, times, 0.3f, 0.002f, sr);
            Scene s;
            const double offset = r.nextDouble() * 2.0, dur = 3.0 + r.nextDouble() * 2.9, minLen = 0.1 + r.nextDouble() * 0.5, pad = r.nextInt(3) * 0.03;
            auto* c = s.add(f, 1.0, dur, offset);
            juce::AudioBuffer<float> source;
            {
                std::unique_ptr<juce::AudioFormatReader> rd(s.fmt.createReaderFor(f));
                source.setSize(1, (int) rd->lengthInSamples);
                rd->read(&source, 0, source.getNumSamples(), 0, true, false);
            }
            strip(s, c, -40.0f, minLen, pad, 0.0);
            int lost = 0;
            for (int i = (int) std::ceil(offset * sr) + 1; i < (int) ((offset + dur) * sr) - 1; ++i)
                if (std::abs(source.getSample(0, i)) >= 0.0101f)
                {
                    const double t = 1.0 + i / sr - offset;
                    bool covered = false;
                    for (auto& k : s.track()->getLane(0)->clips)
                        covered = covered || (t >= k->getStartPosition() - 1.0e-6 && t < k->getEndPosition() + 1.0e-6
                                              && std::abs(k->getFileOffset() - k->getStartPosition() - (offset - 1.0)) < 1.0e-6);
                    if (! covered) ++lost;
                }
            expectEquals(lost, 0, "seed " + juce::String(seed) + ": audible samples outside the kept pieces");
            // 残した片の中に、長い無音 (最短の長さ + 前後の余白 + ブロック 2 つ分) は無い
            for (auto& k : s.track()->getLane(0)->clips)
            {
                double run = 0.0, worst = 0.0;
                for (int i = (int) (k->getFileOffset() * sr); i < (int) ((k->getFileOffset() + k->getDuration()) * sr) && i < source.getNumSamples(); ++i)
                {
                    run = std::abs(source.getSample(0, i)) >= 0.0101f ? 0.0 : run + 1.0 / sr;
                    worst = juce::jmax(worst, run);
                }
                expect(worst < minLen + 2.0 * pad + 0.021, "seed " + juce::String(seed) + ": silence of " + juce::String(worst, 3) + " s left (limit " + juce::String(minLen, 3) + ")");
            }
        }
    }

    void testMarkers()
    {
        beginTest("markers stay in order, snap to the grid and can be stepped through");
        Scene s(SnapMode::Quarter);
        s.tv.addMarkersNoEdit({ { 6.0, "C" }, { 2.0, "A" }, { -1.0, "Top" }, { 4.0, "B" } });
        auto names = [&s] { juce::String n; for (auto& m : s.tv.getMarkers()) n << m.name << "@" << juce::String(m.time, 2) << " "; return n.trim(); };
        expectEquals(names(), juce::String("Top@0.00 A@2.00 B@4.00 C@6.00"), "sorted, never before the start");
        s.tv.addMarkerAtTime(3.1, "New");
        s.tv.commitMarkerNameEdit();
        expectEquals(names(), juce::String("Top@0.00 A@2.00 New@3.00 B@4.00 C@6.00"), "snapped to the beat");

        double t = 0.0;
        juce::String visited;
        for (double now = 0.0; visited.length() < 60 && s.tv.jumpToNextMarker(now, t); now = t) visited << juce::String(t, 1) << " ";
        expectEquals(visited.trim(), juce::String("2.0 3.0 4.0 6.0"), "forward visits every marker once");
        visited.clear();
        for (double now = 9.0; visited.length() < 60 && s.tv.jumpToPrevMarker(now, t); now = t) visited << juce::String(t, 1) << " ";
        expectEquals(visited.trim(), juce::String("6.0 4.0 3.0 2.0 0.0"), "backward visits every marker once");
        expect(s.tv.jumpToPrevMarker(4.02, t) && std::abs(t - 3.0) < 1.0e-9, "just after a marker, back goes to the one before");
        Scene none;
        expect(! none.tv.jumpToNextMarker(0.0, t) && ! none.tv.jumpToPrevMarker(5.0, t), "no markers");
    }

    void testMarkerNames()
    {
        beginTest("a marker name goes to the marker it was typed for");
        Scene s;
        s.tv.addMarkersNoEdit({ { 2.0, "A" }, { 4.0, "B" } });
        auto nameAt = [&s] (double t) { for (auto& m : s.tv.getMarkers()) if (std::abs(m.time - t) < 1.0e-6) return m.name; return juce::String("?"); };
        s.tv.beginMarkerNameEdit(1);
        expect(s.editor() != nullptr && s.editor()->getText() == "B", "the editor shows the name");
        s.editor()->setText("Chorus", false);
        s.tv.addMarkerAtTime(1.0, "Intro");             // 前にマーカーが増えて番号がずれる
        expectEquals(nameAt(4.0), juce::String("Chorus"), "typed name is kept");
        expectEquals(nameAt(2.0), juce::String("A"), "others unchanged");
        s.editor()->setText("Start", false);
        s.editor()->onReturnKey();
        expect(s.editor() == nullptr, "Enter closes the editor");
        expectEquals(nameAt(1.0), juce::String("Start"), "new marker renamed");
        s.tv.beginMarkerNameEdit(0);
        s.editor()->setText("Nope", false);
        s.editor()->onEscapeKey();
        expectEquals(nameAt(1.0), juce::String("Start"), "Escape keeps the old name");
        s.tv.beginMarkerNameEdit(0);
        s.editor()->setText("Lost", false);
        s.tv.setMarkers({ { 4.0, "Chorus", juce::Colours::red } });   // 入力中に元のマーカーが消えた
        s.tv.commitMarkerNameEdit();
        expectEquals((int) s.tv.getMarkers().size(), 1, "one marker left");
        expectEquals(nameAt(4.0), juce::String("Chorus"), "the name does not go to another marker");
        s.tv.beginMarkerNameEdit(7);
        expect(s.editor() == nullptr, "no such marker");
        // 同じ位置に 2 つ目を置いた時は、新しい方の名前を入力する
        s.tv.addMarkerAtTime(4.0, "Second");
        expect(s.editor() != nullptr && s.editor()->getText() == "Second", "the new one is edited");
        s.tv.commitMarkerNameEdit();
    }

    void testClipName()
    {
        beginTest("renaming a clip can be undone and Escape cancels");
        Scene s;
        auto* c = s.add(makeMarks("Name", 2.0, { 0.5 }), 1.0, 2.0, 0.0);
        c->setName("before");
        const juce::Point<float> title { s.x(1.5), s.y(0.0) + 6.0f };
        auto open = [&] { s.comp.mouseDown(s.ev(title, 2)); s.comp.mouseDoubleClick(s.ev(title, 2)); s.comp.mouseUp(s.ev(title, 2)); return s.editor(); };
        auto* e = open();
        expect(e != nullptr, "double-click on the title opens the editor");
        if (e == nullptr) return;
        expectEquals(e->getText(), juce::String("before"), "shows the current name");
        e->setText("after", false);
        e->onReturnKey();
        expectEquals(c->getName(), juce::String("after"), "renamed");
        s.undo.undo();
        expectEquals(c->getName(), juce::String("before"), "undo");
        s.undo.redo();
        expectEquals(c->getName(), juce::String("after"), "redo");
        if (auto* e2 = open()) { e2->setText("x", false); e2->onEscapeKey(); }
        expectEquals(c->getName(), juce::String("after"), "Escape");
        const int steps = s.undo.getUndoDescriptions().size();
        if (auto* e3 = open()) e3->onReturnKey();
        expectEquals(s.undo.getUndoDescriptions().size(), steps, "same name: no undo step");
    }

    void testRecordedMidi()
    {
        beginTest("a recorded performance becomes a clip of whole bars and replaces what was there");
        Scene s;
        s.track()->setMidiTrack(true);
        auto note = [] (int n, double on, double off, std::vector<juce::MidiMessage>& v)
        {
            auto a = juce::MidiMessage::noteOn(1, n, (juce::uint8) 90); a.setTimeStamp(on);  v.push_back(a);
            if (off < 0.0) return;
            auto b = juce::MidiMessage::noteOff(1, n);                  b.setTimeStamp(off); v.push_back(b);
        };
        auto* old = s.track()->addMidiClip(0.0, 8.0);        // 1〜4 小節 (1 小節 2 秒)
        for (int i = 0; i < 16; ++i)
        {
            old->getSequence().addEvent(juce::MidiMessage::noteOn (1, 40 + i, (juce::uint8) 80), i * 0.5);
            old->getSequence().addEvent(juce::MidiMessage::noteOff(1, 40 + i), i * 0.5 + 0.4);
        }
        old->getSequence().updateMatchedPairs();
        auto list = [&s]
        {
            juce::StringArray a;
            for (int i = 0; i < s.track()->getMidiClipCount(); ++i)
            {
                auto* c = s.track()->getMidiClip(i);
                std::vector<juce::MidiMessage> ev;
                c->appendPlayableEvents(ev, c->getStartPosition());
                juce::String t = juce::String(c->getStartPosition(), 2) + "+" + juce::String(c->getDuration(), 2) + ":";
                for (auto& m : ev) if (m.isNoteOn()) t << " " << m.getNoteNumber() << "@" << juce::String(m.getTimeStamp(), 2);
                a.add(t);
            }
            a.sort(false);
            return a.joinIntoString(" | ");
        };
        const auto before = list();
        std::vector<juce::MidiMessage> played;
        note(70, 2.3, 2.9, played);
        note(72, 5.2, -1.0, played);                         // 押したまま停止
        s.tv.placeRecordedMidiClip(s.track(), played, 5.7);
        const juce::String want = "0.00+2.00: 40@0.00 41@0.50 42@1.00 43@1.50 | 2.00+4.00: 70@2.30 72@5.20 | 6.00+2.00: 52@6.00 53@6.50 54@7.00 55@7.50";
        expectEquals(list(), want, "bars 2-3 are replaced");
        s.undo.undo();
        expectEquals(list(), before, "one undo");
        s.undo.redo();
        expectEquals(list(), want, "redo");
        std::vector<juce::MidiMessage> pedal { juce::MidiMessage::controllerEvent(1, 64, 127) };
        s.tv.placeRecordedMidiClip(s.track(), pedal, 3.0);
        s.tv.placeRecordedMidiClip(s.track(), {}, 3.0);
        s.tv.placeRecordedMidiClip(nullptr, played, 3.0);
        expectEquals(list(), want, "no notes: nothing is placed");
    }
};

static TimelineClipToolsTests timelineClipToolsTests;

} // namespace
