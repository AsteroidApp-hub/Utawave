// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — 波形の編集 (コピー / 貼り付け / カット / 複製 / 範囲の削除 / テイク採用 /
// クロスフェード / フェード / 分割 / 結合 / ナッジ) のユニットテスト
//
// 本物の TimelineView を画面に載せずに作り、アプリのショートカットが呼ぶのと同じ関数を動かす。
// 見るのは次の 3 つ:
//   ・「何秒の所で、どのファイルの何秒目が、どの音量で聞こえるか」(heard) が期待どおりか。
//     編集した範囲の外は 1 つも変わらないか
//   ・元に戻す 1 回で、クリップの全項目が編集前と完全に同じになるか。やり直しで編集後と同じになるか
//   ・結合などは本物の書き出しで音を作り、編集の前後を 1 サンプル単位で比べる
// 最後に、決まった乱数で編集を何十回も続けて同じことを確かめる。
// 尺は 120 BPM・1 拍 100px = 1 秒 200px・スナップ無し。expect は ASCII。

#include <JuceHeader.h>
#include "../Source/UI/TimelineView.h"
#include "../Source/Tracks/TrackManager.h"
#include "../Source/Audio/AudioEngine.h"
#include "../Source/Audio/ClipCover.h"

namespace
{

// 1 クリップの全項目の写し
struct ClipCopy
{
    juce::int64  uid;
    juce::File   file;
    double       start, dur, offset, fadeIn, fadeOut;
    float        gain;
    FadeCurve    inCurve, outCurve;
    juce::String name;
    bool         customColour;
    juce::Colour colour;
    std::vector<GainPoint> points;

    explicit ClipCopy(const AudioClip& c)
        : uid(c.getUid()), file(c.getFile()), start(c.getStartPosition()), dur(c.getDuration()),
          offset(c.getFileOffset()), fadeIn(c.getFadeInSecs()), fadeOut(c.getFadeOutSecs()), gain(c.getGain()),
          inCurve(c.getFadeInCurve()), outCurve(c.getFadeOutCurve()), name(c.getName()),
          customColour(c.hasCustomColour()), colour(c.getColour()), points(c.getGainPoints())
    {
        // 作りたての極小クリップ (20 ms 未満) は既定の 10 ms フェードのまま = 復元すると半分に収まる。違いとみなさない
        fadeIn  = juce::jmin(fadeIn,  dur * 0.5);
        fadeOut = juce::jmin(fadeOut, dur * 0.5);
    }

    double end() const { return start + dur; }

    bool operator== (const ClipCopy& o) const
    {
        if (points.size() != o.points.size()) return false;
        for (size_t i = 0; i < points.size(); ++i)
            if (points[i].time != o.points[i].time || points[i].dB != o.points[i].dB) return false;
        return uid == o.uid && file == o.file && start == o.start && dur == o.dur && offset == o.offset
            && fadeIn == o.fadeIn && fadeOut == o.fadeOut && gain == o.gain && inCurve == o.inCurve
            && outCurve == o.outCurve && name == o.name && customColour == o.customColour
            && (! customColour || colour == o.colour);
    }
};
using LaneCopy = std::vector<ClipCopy>;
using Song     = std::vector<std::vector<LaneCopy>>;   // [トラック][レーン]

juce::String describe(const LaneCopy& lane)
{
    juce::String s;
    for (auto& c : lane)
        s << "{" << c.file.getFileNameWithoutExtension() << " " << juce::String(c.start, 4) << "-" << juce::String(c.end(), 4)
          << " off " << juce::String(c.offset, 4) << " fade " << juce::String(c.fadeIn, 4) << "/" << juce::String(c.fadeOut, 4)
          << " pts " << (int) c.points.size() << "} ";
    return s;
}

// ある時刻に聞こえている音 (ファイル・そのファイルの何秒目か・音量)
struct Heard
{
    juce::File file;
    double     src;
    float      level;   // クリップゲイン + 音量の線 (フェードは含めない)
    double     fade { 1.0 };   // 両端のフェード (直線として計算)
};

std::vector<Heard> heard(const LaneCopy& lane, double t)
{
    std::vector<ClipCover::Clip> bounds;
    for (auto& c : lane) bounds.push_back({ c.start, c.end(), c.fadeIn, c.fadeOut });
    std::vector<Heard> out;
    for (size_t i = 0; i < lane.size(); ++i)
        for (auto& seg : ClipCover::visibleSegments(bounds, i))
            if (t >= seg.start && t < seg.end)
                out.push_back({ lane[i].file, lane[i].offset + (t - lane[i].start),
                                lane[i].gain * juce::Decibels::decibelsToGain(
                                    AudioClip::envelopeDBAt(lane[i].points, t - lane[i].start), -60.0f),
                                juce::jmin(1.0, lane[i].fadeIn  > 0.0 ? (t - lane[i].start) / lane[i].fadeIn  : 1.0,
                                                lane[i].fadeOut > 0.0 ? (lane[i].end() - t) / lane[i].fadeOut : 1.0) });
    std::sort(out.begin(), out.end(), [] (const Heard& a, const Heard& b)
              { return a.file == b.file ? a.src < b.src : a.file < b.file; });
    return out;
}

bool sameSound(const std::vector<Heard>& a, const std::vector<Heard>& b)
{
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].file != b[i].file || std::abs(a[i].src - b[i].src) > 1.0e-6 || std::abs(a[i].level - b[i].level) > 1.0e-3f)
            return false;
    return true;
}

juce::String describeSound(const std::vector<Heard>& h)
{
    juce::String s;
    for (auto& x : h) s << " [" << x.file.getFileNameWithoutExtension() << " " << juce::String(x.src, 7) << " x" << juce::String(x.level, 5) << "]";
    return s;
}

bool nearEdge(const LaneCopy& lane, double t, double margin)
{
    for (auto& c : lane)
        if (std::abs(t - c.start) < margin || std::abs(t - c.end()) < margin) return true;
    return false;
}

class TimelineEditTests : public juce::UnitTest
{
public:
    TimelineEditTests() : juce::UnitTest("Timeline edits") {}

    struct Scene
    {
        juce::AudioFormatManager fmt;
        TrackManager             tm { fmt };
        juce::UndoManager        undo;
        TimelineView             tv { tm };
        juce::Component&         comp { tv };
        std::vector<std::unique_ptr<AudioClip>> deferred;   // 破棄を遅らせるクリップ (アプリでは再生側が持つ)
        int                      changes { 0 };

        explicit Scene(int numTracks)
        {
            fmt.registerBasicFormats();
            for (int i = 0; i < numTracks; ++i) tm.addTrack("T" + juce::String(i + 1));
            AppSettings s;
            s.snapMode = SnapMode::Off;
            s.playheadFollowsSelection = false;
            s.zeroCrossingFade = false;
            tv.setAppSettings(s);
            tv.setBpm(120.0);
            tv.setSize(3400, 1400);
            tv.setHorizontalZoom(100.0);
            tv.setUndoManager(&undo);
            tv.setEditChangeCallback([this] { ++changes; });
            tv.setEditBeforeChangeCallback([this] (std::vector<std::unique_ptr<AudioClip>>&& gone)
                                           { for (auto& c : gone) deferred.push_back(std::move(c)); });
            tv.onSetSelectionRange = [this] (double a, double b) { tv.setSelectionRange(a, b, b > a + 0.001); };
            tv.refresh();
        }
        AudioClip* add(int track, int lane, const juce::File& f, double start, double dur, double offset)
        {
            auto* t = tm.getTrack(track);
            auto* c = t->ensureLane(lane)->addClip(f, start, dur, t->getFormatManager(), t->getThumbnailCache());
            c->setFileOffset(offset);
            if (lane > 0) t->setLanesCollapsed(false);
            tv.refresh();
            return c;
        }
        LaneCopy lane(int track, int laneIdx = 0)
        {
            LaneCopy out;
            if (auto* l = tm.getTrack(track)->getLane(laneIdx))
                for (auto& c : l->clips) out.push_back(ClipCopy(*c));
            return out;
        }
        Song song()
        {
            Song s;
            for (int t = 0; t < tm.getTrackCount(); ++t)
            {
                s.push_back({});
                for (int l = 0; l < tm.getTrack(t)->getLaneCount(); ++l) s.back().push_back(lane(t, l));
            }
            return s;
        }
        void undoOnce() { undo.undo(); tv.clearSelectionsAfterExternalEdit(); }   // アプリの Cmd+Z と同じ
        void redoOnce() { undo.redo(); tv.clearSelectionsAfterExternalEdit(); }

        void range(int track, int laneIdx, double a, double b)
        {
            tv.clearSelectionsAfterExternalEdit();
            tv.setSelectionRange(a, b, true);
            tv.setSelectionFocus(track, laneIdx);
        }
        void noRange() { tv.setSelectionRange(0.0, 0.0, false); }

        float x(double sec) const { return (float) (sec * 200.0); }
        float y(int track, int laneIdx, double part)
        {
            auto* t = tm.getTrack(track);
            return (float) (tv.getContentAreaForTests().getY() + tm.getTrackY(track) + t->getLaneTop(laneIdx)
                            + t->getLaneRowHeight(laneIdx) * part);
        }
        juce::MouseEvent ev(juce::Point<float> p, int mods = 0)
        {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p,
                                    juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | mods),
                                    0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &tv, &tv, juce::Time::getCurrentTime(), p,
                                    juce::Time::getCurrentTime(), 1, false);
        }
        void click(juce::Point<float> p, int mods = 0) { comp.mouseDown(ev(p, mods)); comp.mouseUp(ev(p, mods)); }
        void drag(juce::Point<float> a, juce::Point<float> b) { comp.mouseDown(ev(a)); comp.mouseDrag(ev(b)); comp.mouseUp(ev(b)); }
        // クリップを選ぶ (Shift+クリック = 追加)
        void select(int track, int laneIdx, double sec) { click({ x(sec), y(track, laneIdx, 0.7) }, juce::ModifierKeys::shiftModifier); }
    };

    // ── 共通の確かめ方 ──
    bool same(const Song& a, const Song& b)
    {
        if (a == b) return true;
        for (size_t t = 0; t < a.size() && t < b.size(); ++t)
            for (size_t l = 0; l < a[t].size() && l < b[t].size(); ++l)
                if (! (a[t][l] == b[t][l]))
                    logMessage("track " + juce::String((int) t + 1) + " lane " + juce::String((int) l)
                               + "\n  expected " + describe(b[t][l]) + "\n  actual   " + describe(a[t][l]));
        return false;
    }
    // 編集を行い、元に戻す 1 回で完全に戻り、やり直しで編集後に戻ることを確かめる (編集後の状態で返る)
    template <class Fn> void edit(Scene& s, const juce::String& what, Fn&& fn)
    {
        const Song before = s.song();
        fn();
        const Song after = s.song();
        expect(! (after == before), what + ": something changed");
        s.undoOnce();
        expect(same(s.song(), before), what + ": one undo restores everything");
        s.redoOnce();
        expect(same(s.song(), after), what + ": redo gives the same result");
    }
    // [from, to) の外で、聞こえるものが変わっていない (端の margin 秒は見ない)
    void expectOutsideUntouched(const LaneCopy& before, const LaneCopy& after, double from, double to,
                                const juce::String& what, double margin = 0.031, bool skipCrossfades = false,
                                bool allowNewCrossfades = false, bool isCut = true)
    {
        // 切った残りがクロスフェードの 2 倍より短い所は、短いクロスフェードにつなぎ直される。
        // そこは同じ音かどうかでなく、音量の合計が 1 のまま (途切れも段差も無い) かを見る
        std::vector<std::pair<double, double>> joined;
        for (size_t i = 0; isCut && i < before.size(); ++i)
            for (size_t j = i + 1; j < before.size(); ++j)
            {
                const auto &p = before[i], &q = before[j];
                if (! ClipCover::isCrossfade({ p.start, p.end(), p.fadeIn, p.fadeOut }, { q.start, q.end(), q.fadeIn, q.fadeOut })) continue;
                const double s = juce::jmax(p.start, q.start), e = juce::jmin(p.end(), q.end()), reach = 2.0 * (e - s) + 0.07;
                if ((from > s && from - s < reach) || (to < e && e - to < reach)) joined.push_back({ s, e });
            }
        auto total = [] (const std::vector<Heard>& h) { double sum = 0.0; for (auto& x : h) sum += x.fade; return sum; };
        int bad = 0; double first = 0.0;
        for (double t = 0.0005; t < 16.0; t += 0.0037)
        {
            if (t > from - margin && t < to + margin) continue;
            if (std::any_of(joined.begin(), joined.end(), [t] (auto& j) { return t > j.first - 0.001 && t < j.second + 0.001; }))
            {
                const bool nearCut = t > from - 0.032 && t < to + 0.032;
                if (! nearCut && std::abs(total(heard(before, t)) - 1.0) < 0.02 && std::abs(total(heard(after, t)) - 1.0) > 0.02 && bad++ == 0) first = t;
                continue;
            }
            if (skipCrossfades && heard(before, t).size() > 1) continue;
            if (allowNewCrossfades && heard(after, t).size() > 1) continue;   // もともとの重なり全体がクロスフェードになる
            auto h0 = heard(before, t), h1 = heard(after, t);
            // 片方にだけある、フェードの端のほとんど聞こえない音は比べない
            auto dropFaint = [] (std::vector<Heard>& v, const std::vector<Heard>& other)
            {
                v.erase(std::remove_if(v.begin(), v.end(), [&other] (const Heard& x)
                {
                    return x.fade < 0.05 && std::none_of(other.begin(), other.end(), [&x] (const Heard& o)
                                                         { return o.file == x.file && std::abs(o.src - x.src) < 1.0e-6; });
                }), v.end());
            };
            const auto h1All = h1;
            dropFaint(h1, h0);
            dropFaint(h0, h1All);
            if (! sameSound(h0, h1)) { if (bad++ == 0) first = t; }
        }
        expect(bad == 0, what + ": sound outside the edit changed, first at " + juce::String(first, 4)
                             + "\n  before " + describe(before) + "\n  after  " + describe(after));
    }
    void expectSilent(const LaneCopy& lane, double from, double to, const juce::String& what)
    {
        for (double t = from + 0.0001; t < to - 0.0001; t += 0.003)
            if (! heard(lane, t).empty()) { expect(false, what + ": sound at " + juce::String(t, 4)); return; }
        expect(true);
    }
    // after の [to, to+len) に、source の [from, from+len) と同じ音がある
    void expectCopied(const LaneCopy& source, double from, const LaneCopy& after, double to, double len,
                      const juce::String& what)
    {
        for (double u = 0.0007; u < len; u += 0.0037)
            if (! sameSound(heard(source, from + u), heard(after, to + u)))
            {
                expect(false, what + ": different sound " + juce::String(u, 4) + " s into the copy\n  source "
                              + describe(source) + "\n  after  " + describe(after));
                return;
            }
        expect(true);
    }
    void expectNear(double a, double b, const juce::String& what) { expectWithinAbsoluteError(a, b, 1.0e-6, what); }

    juce::File dir, fileA, fileB, shortFile, waveFile;

    juce::File makeWav(const juce::String& name, double secs, float base, float slope, double sr = 48000.0, double hz = 0.0)
    {
        auto f = dir.getChildFile(name + ".wav");
        const int n = (int) (secs * sr);
        juce::AudioBuffer<float> b(1, n);
        for (int i = 0; i < n; ++i) b.setSample(0, i, base + slope * (float) ((double) i / sr) + (hz > 0.0 ? 0.4f * (float) std::sin(juce::MathConstants<double>::twoPi * hz * i / sr) : 0.0f));
        std::unique_ptr<juce::OutputStream> os = f.createOutputStream();
        auto w = juce::WavAudioFormat().createWriterFor(os, juce::AudioFormatWriterOptions{}
            .withSampleRate(sr).withNumChannels(1).withBitsPerSample(32)
            .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        if (w != nullptr) w->writeFromAudioSampleBuffer(b, 0, n);
        return f;
    }

    void runTest() override
    {
        dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                  .getChildFile("UtawaveTimelineEdit_" + juce::String::toHexString(juce::Random::getSystemRandom().nextInt64()));
        dir.createDirectory();
        fileA = makeWav("A", 20.0, 0.10f, 0.010f);
        fileB = makeWav("B", 20.0, -0.15f, -0.010f);
        shortFile = makeWav("Short", 2.0, 0.3f, 0.0f);
        waveFile  = makeWav("Wave", 20.0, 0.0f, 0.0f, 48000.0, 97.0);

        testCopyWholeClips();
        testPasteOverExisting();
        testRangeCopy();
        testRangeCutAcrossRows();
        testDuplicate();
        testDeleteRange();
        testDeleteAndNudge();
        testUseTake();
        testUseTakeAgain();
        testCrossfadeKey();
        testFadeKey();
        testRemoveCrossfade();
        testSplit();
        testConsolidate();
        testRenderedSound();
        testStackingOrder();
        testCutNearCrossfade();
        testCrossfadeChain();
        testDragCrossfade();
        testRandomEdits();
        testTakesAndFadesEverywhere();
        testCutsAndMovesEverywhere();

        dir.deleteRecursively();
    }

    // ── コピー / 貼り付け ──
    void testCopyWholeClips()
    {
        beginTest("copying clips of two tracks pastes each of them to its own track with every property");
        Scene s(3);
        auto* a = s.add(0, 0, fileA, 1.0, 2.0, 0.5);
        a->setFadeInSecs(0.3); a->setFadeOutSecs(0.4); a->setGain(0.5f);
        a->setFadeInCurve(FadeCurve::SCurve); a->setFadeOutCurve(FadeCurve::EqualPower);
        a->setName("verse"); a->setColour(juce::Colours::hotpink);
        a->getGainPointsRW() = { { 0.5, -3.0f }, { 1.5, -9.0f } };
        auto* b = s.add(1, 0, fileB, 2.5, 1.0, 4.0);
        b->setName("chorus");
        const Song before = s.song();
        s.select(0, 0, 2.0);
        s.select(1, 0, 3.0);
        s.tv.copySelectedClips();
        expect(same(s.song(), before), "copying changes nothing");
        expect(! s.undo.canUndo(), "copying is not an undo step");
        s.tv.clearSelectionsAfterExternalEdit();
        s.tv.copySelectedClips();                  // 何も選んでいない時のコピーで中身は消えない
        s.tv.setPlayheadPosition(6.0);
        edit(s, "paste", [&] { s.tv.pasteAtPlayhead(s.tm.getTrack(2)); });

        expectEquals((int) s.lane(2).size(), 0, "clips of two tracks are not piled onto the selected track");
        auto t0 = s.lane(0), t1 = s.lane(1);
        expect(t0.size() == 2 && t1.size() == 2, "one new clip on each track");
        if (t0.size() != 2 || t1.size() != 2) return;
        expect(t0[0] == before[0][0][0] && t1[0] == before[1][0][0], "the originals are untouched");
        ClipCopy want = before[0][0][0];
        want.uid = t0[1].uid; want.start = 6.0;
        expect(t0[1] == want, "the copy has every property: " + describe(t0));
        expectNear(t1[1].start, 7.5, "the distance between the clips is kept");
        expect(! t1[1].customColour, "a clip that follows the track colour still does");

        // 1 トラックからのコピーは、選択中のトラックへ入る
        s.tv.clearSelectionsAfterExternalEdit();
        s.select(1, 0, 3.0);
        s.tv.copySelectedClips();
        s.tv.setPlayheadPosition(0.0);
        edit(s, "paste to the selected track", [&] { s.tv.pasteAtPlayhead(s.tm.getTrack(2)); });
        expectEquals((int) s.lane(2).size(), 1, "pasted onto the selected track");
    }

    void testPasteOverExisting()
    {
        beginTest("pasting over a clip replaces only that part and crossfades both joints");
        Scene s(2);
        auto* a = s.add(0, 0, fileA, 1.0, 8.0, 2.0);
        a->getGainPointsRW() = { { 1.0, 0.0f }, { 6.0, -12.0f } };
        a->setFadeOutSecs(0.5);
        s.add(1, 0, fileB, 0.0, 2.0, 5.0);
        s.select(1, 0, 1.0);
        s.tv.copySelectedClips();
        s.tv.setPlayheadPosition(4.0);
        const auto before = s.lane(0), src = s.lane(1);
        edit(s, "paste into the middle", [&] { s.tv.pasteAtPlayhead(s.tm.getTrack(0)); });
        auto after = s.lane(0);
        expectEquals((int) after.size(), 3, "left part, right part and the pasted clip");
        expectOutsideUntouched(before, after, 4.0, 6.0, "paste into the middle");
        for (double u = 0.032; u < 1.968; u += 0.01)
            if (! sameSound(heard(src, u), heard(after, 4.0 + u))) { expect(false, "pasted sound differs"); break; }
        expectJoints(after, 4.0, 6.0);
        if (after.size() == 3) expectNear(after[1].fadeOut, 0.5, "the original fade-out stays at the end of the right part");

        // 頭に重ねる・尻に重ねる・全部覆う
        for (const double at : { 0.0, 8.0 })
        {
            Scene t(2);
            t.add(0, 0, fileA, 1.0, 8.0, 2.0);
            t.add(1, 0, fileB, 0.0, 2.0, 5.0);
            t.select(1, 0, 1.0);
            t.tv.copySelectedClips();
            t.tv.setPlayheadPosition(at);
            const auto b4 = t.lane(0);
            edit(t, "paste over one end", [&] { t.tv.pasteAtPlayhead(t.tm.getTrack(0)); });
            expectEquals((int) t.lane(0).size(), 2, "trimmed clip and the pasted clip");
            expectOutsideUntouched(b4, t.lane(0), at, at + 2.0, "paste over one end");
        }
        Scene c(2);
        c.add(0, 0, fileA, 3.0, 1.0, 2.0);
        c.add(1, 0, fileB, 0.0, 2.0, 5.0);
        c.select(1, 0, 1.0);
        c.tv.copySelectedClips();
        c.tv.setPlayheadPosition(2.5);
        edit(c, "paste over a whole clip", [&] { c.tv.pasteAtPlayhead(c.tm.getTrack(0)); });
        expectEquals((int) c.lane(0).size(), 1, "the covered clip is replaced");
    }
    // [from, to] の両端に、左右同じ長さのクロスフェードがある
    void expectJoints(const LaneCopy& lane, double from, double to)
    {
        for (const double edge : { from, to })
        {
            const ClipCopy *l = nullptr, *r = nullptr;
            for (auto& c : lane)
            {
                if (std::abs(c.end() - edge) < 0.0601 && c.start < edge - 0.1) l = &c;
                if (std::abs(c.start - edge) < 0.0601 && c.end() > edge + 0.1) r = &c;
            }
            expect(l != nullptr && r != nullptr, "clips meet at " + juce::String(edge, 3) + ": " + describe(lane));
            if (l == nullptr || r == nullptr) continue;
            const double overlap = l->end() - r->start;
            expect(overlap > 0.0199, "they overlap at " + juce::String(edge, 3) + ": " + describe(lane));
            expectNear(l->fadeOut, overlap, "fade-out covers the overlap");
            expectNear(r->fadeIn, overlap, "fade-in covers the overlap");
        }
    }

    void testRangeCopy()
    {
        beginTest("copying a range takes only that part, with the sound and volume curve in place");
        Scene s(2);
        auto* a = s.add(0, 0, fileA, 1.0, 6.0, 2.0);
        a->getGainPointsRW() = { { 1.0, 0.0f }, { 5.0, -12.0f } };
        a->setFadeInSecs(0.8);
        auto* front = s.add(0, 0, fileB, 3.0, 1.0, 0.0);   // 前面に重なる短いクリップ (下の音は聞こえない)
        front->setGain(0.7f);
        const auto src = s.lane(0);
        s.range(0, 0, 2.0, 5.5);
        s.tv.copySelectedClips();
        s.noRange();
        s.tv.setPlayheadPosition(8.0);
        edit(s, "paste range", [&] { s.tv.pasteAtPlayhead(s.tm.getTrack(1)); });
        expectCopied(src, 2.0, s.lane(1), 8.0, 3.5, "range copy");
        expectSilent(s.lane(1), 0.0, 8.0, "nothing before");
        expectSilent(s.lane(1), 11.5, 14.0, "nothing after");
        for (auto& c : s.lane(1)) expect(c.fadeIn <= 0.0101 && c.fadeOut <= 0.0101, "cut ends only get the small fade");

        // 範囲の中に無音があっても、貼った後の位置関係は範囲の頭から数える
        Scene g(1);
        g.add(0, 0, fileA, 3.0, 1.0, 0.0);
        g.range(0, 0, 2.0, 5.0);
        g.tv.copySelectedClips();
        g.noRange();
        g.tv.setPlayheadPosition(7.0);
        g.tv.pasteAtPlayhead(g.tm.getTrack(0));
        expectEquals((int) g.lane(0).size(), 2);
        if (g.lane(0).size() == 2) expectNear(g.lane(0)[1].start, 8.0, "the silence at the head of the range is kept");
    }

    void testRangeCutAcrossRows()
    {
        beginTest("cutting a range over several rows and pasting it back restores what is heard");
        Scene s(3);
        s.add(0, 0, fileA, 1.0, 6.0, 1.0);
        s.add(0, 1, fileB, 0.5, 6.0, 3.0);
        s.add(1, 0, fileB, 2.0, 3.0, 7.0);
        s.add(2, 0, fileA, 1.0, 6.0, 9.0);
        const Song before = s.song();
        // トラック 1 のメイン行の上半分から、トラック 2 までドラッグ (間のテイクの行も入る)
        s.drag({ s.x(2.5), s.y(0, 0, 0.3) }, { s.x(4.0), s.y(1, 0, 0.3) });
        expect(s.tv.hasSelectionRange(), "a range is selected");
        edit(s, "cut", [&] { s.tv.setSelectionRange(2.5, 4.0, true); s.tv.cutSelectedClips(); });
        expectSilent(s.lane(0, 0), 2.5, 4.0, "main row");
        expectSilent(s.lane(0, 1), 2.5, 4.0, "take row in between");
        expectSilent(s.lane(1, 0), 2.5, 4.0, "second track");
        expect(s.lane(2) == before[2][0], "the track outside the selection is untouched");
        for (auto rc : { std::pair<int, int> { 0, 0 }, { 0, 1 }, { 1, 0 } })
            expectOutsideUntouched(before[(size_t) rc.first][(size_t) rc.second], s.lane(rc.first, rc.second), 2.5, 4.0, "cut", 0.001);

        s.noRange();
        s.tv.setPlayheadPosition(2.5);
        edit(s, "paste back", [&] { s.tv.pasteAtPlayhead(s.tm.getTrack(2)); });
        for (auto rc : { std::pair<int, int> { 0, 0 }, { 0, 1 }, { 1, 0 } })
            expectCopied(before[(size_t) rc.first][(size_t) rc.second], 0.0, s.lane(rc.first, rc.second), 0.0, 8.0, "paste back");
        expect(s.lane(2) == before[2][0], "the third track is still untouched");
    }

    void testDuplicate()
    {
        beginTest("duplicating several clips puts the whole group behind itself");
        Scene s(2);
        auto* a = s.add(0, 0, fileA, 1.0, 1.0, 0.5);
        a->setGain(0.6f);
        a->getGainPointsRW() = { { 0.2, -2.0f }, { 0.8, -6.0f } };
        s.add(0, 0, fileB, 2.5, 0.5, 3.0);
        s.add(1, 0, fileB, 1.0, 2.0, 6.0);
        const Song before = s.song();
        s.select(0, 0, 1.5); s.select(0, 0, 2.7); s.select(1, 0, 2.0);
        edit(s, "duplicate", [&] { s.tv.duplicateSelectedClips(); });
        expectEquals((int) s.lane(0).size(), 4);
        expectEquals((int) s.lane(1).size(), 2);
        expectCopied(before[0][0], 1.0, s.lane(0), 3.0, 2.0, "track 1");
        expectCopied(before[1][0], 1.0, s.lane(1), 3.0, 2.0, "track 2");
        expectOutsideUntouched(before[0][0], s.lane(0), 3.0, 5.0, "track 1", 0.001);
    }

    // ── 削除 / ナッジ ──
    void testDeleteRange()
    {
        beginTest("deleting a range removes exactly that range and nothing else moves");
        Scene s(2);
        auto* a = s.add(0, 0, fileA, 1.0, 8.0, 2.0);
        a->getGainPointsRW() = { { 1.0, 0.0f }, { 7.0, -12.0f } };
        a->setFadeInSecs(0.5); a->setFadeOutSecs(0.6);
        a->setColour(juce::Colours::orange);
        s.add(0, 0, fileB, 9.0, 2.0, 1.0);
        s.add(1, 0, fileB, 0.0, 10.0, 0.0);
        const Song before = s.song();
        s.range(0, 0, 4.0, 6.0);
        edit(s, "middle", [&] { s.range(0, 0, 4.0, 6.0); s.tv.deleteSelectionRange(); });
        auto after = s.lane(0);
        expectEquals((int) after.size(), 3, "the clip is in two parts");
        expectSilent(after, 4.0, 6.0, "middle");
        expectOutsideUntouched(before[0][0], after, 4.0, 6.0, "middle", 0.001);
        expect(s.lane(1) == before[1][0], "the other track is untouched");
        for (auto& c : after)
        {
            if (c.file == fileB) continue;
            expect(c.customColour, "both parts keep the colour");
            const bool left = c.start < 4.0;
            expectNear(left ? c.fadeIn : c.fadeOut, left ? 0.5 : 0.6, "the outer fades stay");
            expectNear(left ? c.fadeOut : c.fadeIn, 0.010, "the cut edges get a small fade");
        }

        const auto b2 = s.lane(0);
        edit(s, "over the ends of two clips", [&] { s.range(0, 0, 8.5, 9.5); s.tv.deleteSelectionRange(); });
        expectSilent(s.lane(0), 8.5, 9.5, "two ends");
        expectOutsideUntouched(b2, s.lane(0), 8.5, 9.5, "two ends", 0.001);
        edit(s, "whole clips", [&] { s.range(0, 0, 0.0, 12.0); s.tv.deleteSelectionRange(); });
        expectEquals((int) s.lane(0).size(), 0, "all of it is gone");

        // 音の無い所の範囲は何も変えない
        Scene e(1);
        e.add(0, 0, fileA, 1.0, 1.0, 0.0);
        const Song b3 = e.song();
        e.range(0, 0, 3.0, 4.0);
        e.tv.deleteSelectionRange();
        expect(same(e.song(), b3), "an empty range changes nothing");
        // 範囲の端がクリップの端とぴったり同じ
        e.range(0, 0, 2.0, 4.0);
        e.tv.deleteSelectionRange();
        expect(same(e.song(), b3), "a range that only touches the clip changes nothing");
    }

    void testDeleteAndNudge()
    {
        beginTest("delete and nudge act on every selected clip, in one undo step");
        Scene s(2);
        s.add(0, 0, fileA, 0.3, 1.0, 0.0);
        s.add(0, 0, fileA, 2.0, 1.0, 2.0);
        s.add(0, 0, fileB, 4.0, 1.0, 2.0);
        s.add(1, 0, fileB, 1.0, 1.0, 0.0);
        const Song before = s.song();
        s.select(0, 0, 0.8); s.select(1, 0, 1.5);
        edit(s, "delete", [&] { s.tv.deleteSelectedClips(); });
        expect(s.lane(0).size() == 2 && s.lane(1).empty(), "only the selected clips are gone");
        s.undoOnce();
        expect(same(s.song(), before), "the order of the clips is restored too");

        s.select(0, 0, 0.8); s.select(1, 0, 1.5);
        edit(s, "nudge right", [&] { s.tv.nudgeSelectedClips(0.25); });
        expectNear(s.lane(0)[0].start, 0.55, "moved");
        expectNear(s.lane(1)[0].start, 1.25, "moved");
        expectNear(s.lane(0)[1].start, 2.0, "not selected, not moved");
        s.undoOnce();
        s.select(0, 0, 0.8); s.select(1, 0, 1.5);
        edit(s, "nudge left past zero", [&] { s.tv.nudgeSelectedClips(-1.0); });
        expectNear(s.lane(0)[0].start, 0.0, "stops at the start of the song");
        expectNear(s.lane(1)[0].start, 0.7, "the distance between the clips is kept");
    }

    // ── テイクの採用 ──
    void testUseTake()
    {
        beginTest("using a take replaces exactly the chosen range of the main row");
        Scene s(1);
        auto* mainClip = s.add(0, 0, fileA, 0.0, 10.0, 1.0);
        mainClip->getGainPointsRW() = { { 2.0, 0.0f }, { 9.0, -10.0f } };
        mainClip->setFadeOutSecs(0.7);
        auto* take = s.add(0, 1, fileB, 2.0, 6.0, 3.0);
        take->setGain(0.8f);
        take->getGainPointsRW() = { { 1.0, 0.0f }, { 5.0, -6.0f } };
        const Song before = s.song();
        edit(s, "range", [&] { s.range(0, 1, 3.0, 5.0); expect(s.tv.promoteTakeLane(0, 1), "accepted"); });
        auto after = s.lane(0);
        expectEquals((int) after.size(), 3, "left, take, right: " + describe(after));
        expectOutsideUntouched(before[0][0], after, 3.0, 5.0, "range");
        expectTakeInside(before[0][1], after, 3.0, 5.0);
        expectJoints(after, 3.0, 5.0);
        expect(s.lane(0, 1) == before[0][1], "the take itself is untouched");
        for (auto& c : after)
            if (c.end() > 9.9) expectNear(c.fadeOut, 0.7, "the fade-out at the end of the song stays");

        // 範囲がテイクより広い時は、テイクのある所だけ
        s.undoOnce();
        edit(s, "wide range", [&] { s.range(0, 1, 0.5, 9.5); s.tv.promoteTakeLane(0, 1); });
        expectOutsideUntouched(before[0][0], s.lane(0), 2.0, 8.0, "wide range");
        expectTakeInside(before[0][1], s.lane(0), 2.0, 8.0);

        // 範囲なし = 選択中のテイクのクリップ全体。Shift+↑ も同じ結果
        s.undoOnce(); s.noRange();
        edit(s, "selected clip", [&] { s.select(0, 1, 4.0); s.tv.promoteTakeLane(0, 1); });
        const Song whole = s.song();
        s.undoOnce(); s.noRange();
        s.select(0, 1, 4.0);
        expect(s.tv.copySelectionRangeToRecLane(), "the shortcut works on the selected clip");
        expectEquals(describe(s.lane(0)), describe(whole[0][0]), "the shortcut gives the same result as the button");

        // 別のトラックの範囲では何も起きない
        Scene o(2);
        o.add(0, 0, fileA, 0.0, 8.0, 0.0);
        o.add(0, 1, fileB, 0.0, 8.0, 0.0);
        const Song b2 = o.song();
        o.range(1, 0, 2.0, 4.0);
        expect(! o.tv.canPromoteTakeLane(0, 1) && ! o.tv.promoteTakeLane(0, 1), "a range on another track does nothing");
        expect(! o.tv.promoteTakeLane(0, 0) && ! o.tv.promoteTakeLane(7, 1), "bad rows are refused");
        expect(same(o.song(), b2), "nothing changed");
    }
    void expectTakeInside(const LaneCopy& take, const LaneCopy& lane, double from, double to)
    {
        for (double t = from + 0.031; t < to - 0.031; t += 0.004)
            if (! sameSound(heard(take, t), heard(lane, t)))
            {
                expect(false, "the take is not what is heard at " + juce::String(t, 3) + ": " + describe(lane));
                return;
            }
        expect(true);
    }

    void testUseTakeAgain()
    {
        beginTest("choosing other takes for the same range leaves no scraps behind");
        Scene s(1);
        s.add(0, 0, fileA, 0.0, 10.0, 1.0);
        s.add(0, 1, fileB, 1.0, 8.0, 3.0);
        s.add(0, 2, fileA, 1.0, 8.0, 9.0);
        const Song before = s.song();
        for (int i = 0; i < 6; ++i)
        {
            const int take = 1 + (i % 2);
            edit(s, "take " + juce::String(take), [&] { s.range(0, take, 3.0, 5.0); s.tv.promoteTakeLane(0, take); });
            expectEquals((int) s.lane(0).size(), 3, "always three clips: " + describe(s.lane(0)));
            expectTakeInside(before[0][(size_t) take], s.lane(0), 3.0, 5.0);
            expectOutsideUntouched(before[0][0], s.lane(0), 3.0, 5.0, "round " + juce::String(i));
            expectJoints(s.lane(0), 3.0, 5.0);
        }
        // 隣り合う範囲に別のテイク
        edit(s, "next range", [&] { s.range(0, 1, 5.0, 7.0); s.tv.promoteTakeLane(0, 1); });
        expectTakeInside(before[0][2], s.lane(0), 3.0, 5.0);
        expectTakeInside(before[0][1], s.lane(0), 5.0, 7.0);
        expectOutsideUntouched(before[0][0], s.lane(0), 3.0, 7.0, "two ranges");
        while (s.undo.canUndo()) s.undoOnce();
        expect(same(s.song(), before), "undoing all of it restores the start");
    }

    // ── クロスフェード / フェード ──
    void testCrossfadeKey()
    {
        beginTest("the crossfade key joins the clips that touch inside the range only");
        Scene s(2);
        s.add(0, 0, fileA, 0.0, 2.0, 1.0);
        s.add(0, 0, fileB, 2.0, 2.0, 1.0);     // 接している
        s.add(0, 0, fileA, 4.5, 2.0, 6.0);     // 離れている
        s.add(0, 0, fileB, 6.5, 2.0, 6.0);     // 範囲の外で接している
        s.add(1, 0, fileA, 0.0, 2.0, 1.0);     // 別トラックの同じ場所
        s.add(1, 0, fileB, 2.0, 2.0, 1.0);
        const Song before = s.song();
        edit(s, "crossfade", [&] { s.range(0, 0, 1.5, 5.0); s.tv.applyCrossfadeToSelection(); });
        auto after = s.lane(0);
        expectNear(after[0].end(), 2.03, "the left clip reaches 30 ms into the right one");
        expectNear(after[0].fadeOut, 0.03, "fade-out"); expectNear(after[1].fadeIn, 0.03, "fade-in");
        expectNear(after[1].start, 2.0, "the right clip does not move");
        expect(after[2] == before[0][0][2] && after[3] == before[0][0][3], "clips that do not touch, or outside, are untouched");
        expect(s.lane(1) == before[1][0], "the other track is untouched");
        expectOutsideUntouched(before[0][0], after, 2.0, 2.03, "crossfade", 0.001);

        // もう重なっている所は、その重なり全部をクロスフェードにする
        Scene o(1);
        o.add(0, 0, fileA, 0.0, 3.0, 1.0);
        o.add(0, 0, fileB, 2.5, 3.0, 1.0);
        edit(o, "overlap", [&] { o.range(0, 0, 2.0, 4.0); o.tv.applyCrossfadeToSelection(); });
        expectNear(o.lane(0)[0].fadeOut, 0.5, "whole overlap"); expectNear(o.lane(0)[1].fadeIn, 0.5, "whole overlap");
        expectEquals((int) heard(o.lane(0), 2.7).size(), 2, "both are heard");

        // 左のファイルに余りが無い時は無理に伸ばさない
        Scene n(1);
        n.add(0, 0, shortFile, 0.0, 2.0, 0.0);
        n.add(0, 0, fileB, 2.0, 2.0, 1.0);
        n.range(0, 0, 1.5, 2.5);
        n.tv.applyCrossfadeToSelection();
        expect(n.lane(0)[0].end() <= 2.0 + 1.0e-6, "never longer than its file");
    }

    void testFadeKey()
    {
        beginTest("the fade key fades the ends inside the range");
        Scene s(2);
        s.add(0, 0, fileA, 0.0, 3.0, 1.0);
        s.add(0, 0, fileB, 4.0, 3.0, 1.0);
        s.add(1, 0, fileB, 0.0, 3.0, 1.0);
        const Song before = s.song();
        edit(s, "fade", [&] { s.range(0, 0, 2.4, 4.7); s.tv.applyCrossfadeToSelection(TimelineView::FadeOpMode::FadesOnly); });
        auto after = s.lane(0);
        expectNear(after[0].fadeOut, 0.6, "fade-out from the start of the range");
        expectNear(after[1].fadeIn, 0.7, "fade-in to the end of the range");
        expectNear(after[0].fadeIn, before[0][0][0].fadeIn, "other end untouched");
        expect(after[0].dur == 3.0 && after[1].start == 4.0, "clips do not move");
        expect(s.lane(1) == before[1][0], "the other track is untouched");
    }

    void testRemoveCrossfade()
    {
        beginTest("removing a crossfade puts the clips edge to edge");
        Scene s(1);
        s.add(0, 0, fileA, 0.0, 3.0, 1.0)->setFadeOutSecs(0.5);
        s.add(0, 0, fileB, 2.5, 3.0, 1.0)->setFadeInSecs(0.5);
        const auto before = s.lane(0);
        edit(s, "remove", [&]
        {
            s.click({ s.x(2.75), s.y(0, 0, 0.7) });
            expect(s.tv.hasSelectedCrossfade(), "clicking the middle selects the crossfade");
            s.tv.deleteSelectedCrossfade();
        });
        expectNear(s.lane(0)[0].end(), 2.5, "the left clip ends where the right one starts");
        expectNear(s.lane(0)[0].fadeOut, 0.010, "small fade"); expectNear(s.lane(0)[1].fadeIn, 0.010, "small fade");
        expectOutsideUntouched(before, s.lane(0), 2.5, 3.0, "remove", 0.001);
    }

    // ── 分割 ──
    void testSplit()
    {
        beginTest("Option+click splits the clip without changing what is heard");
        Scene s(1);
        auto* a = s.add(0, 0, fileA, 1.0, 6.0, 2.0);
        a->setFadeInSecs(0.5); a->setFadeOutSecs(0.6); a->setGain(0.7f); a->setName("take"); a->setColour(juce::Colours::green);
        a->getGainPointsRW() = { { 1.0, 0.0f }, { 5.0, -12.0f } };
        const auto before = s.lane(0);
        edit(s, "split", [&] { s.click({ s.x(4.0), s.y(0, 0, 0.7) }, juce::ModifierKeys::altModifier); });
        auto after = s.lane(0);
        expectEquals((int) after.size(), 2);
        if (after.size() != 2) return;
        expectOutsideUntouched(before, after, 4.0, 4.0, "split", 0.001);
        expectNear(after[0].end(), after[1].start, "no gap");
        expectNear(after[0].fadeIn, 0.5, "fade-in stays left"); expectNear(after[1].fadeOut, 0.6, "fade-out stays right");
        expect(after[0].name == "take" && after[1].name == "take" && after[1].customColour, "name and colour on both");
        // 端の近く (10 ms 以内) では切れない
        const Song b2 = s.song();
        s.click({ s.x(1.005), s.y(0, 0, 0.7) }, juce::ModifierKeys::altModifier);
        expect(same(s.song(), b2), "no split right at the edge");
    }

    // ── 結合 ──
    juce::AudioBuffer<float> render(Scene& s, double secs)
    {
        AudioEngine engine;
        engine.preparePlayback(s.tm);
        juce::AudioBuffer<float> out;
        engine.renderOfflineRange(0.0, secs, out);
        engine.shutdown();
        return out;
    }
    // [from, to) 秒を除いて同じ音か。最大の差を返す
    static float maxDiff(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, double from = -1.0, double to = -1.0)
    {
        if (a.getNumSamples() != b.getNumSamples() || a.getNumChannels() != b.getNumChannels() || a.getNumSamples() == 0) return 99.0f;
        float m = 0.0f;
        for (int ch = 0; ch < a.getNumChannels(); ++ch)
            for (int i = 0; i < a.getNumSamples(); ++i)
            {
                const double t = (double) i / 48000.0;
                if (t >= from && t < to) continue;
                m = juce::jmax(m, std::abs(a.getSample(ch, i) - b.getSample(ch, i)));
            }
        return m;
    }

    void testConsolidate()
    {
        beginTest("joining clips into one gives the same sound as before");
        Scene s(1);
        s.tv.getAudioFolder = [this] { return dir.getChildFile("Audio"); };
        auto* a = s.add(0, 0, fileA, 0.5, 2.0, 1.0);
        a->setFadeInSecs(0.3); a->setFadeOutSecs(0.5); a->setGain(0.8f);
        a->getGainPointsRW() = { { 0.5, 0.0f }, { 1.5, -9.0f } };
        auto* b = s.add(0, 0, fileB, 2.0, 2.0, 4.0);       // a とクロスフェード
        b->setFadeInSecs(0.5);
        s.add(0, 0, fileA, 3.0, 0.4, 9.0);                 // b の上に重なる (下は聞こえない)
        s.add(0, 0, fileA, 4.5, 0.5, 3.0);                 // すき間の後
        auto* rest = s.add(0, 0, fileB, 5.5, 0.5, 0.0);    // 選ばない
        const auto restCopy = ClipCopy(*rest);
        const auto before = render(s, 6.5);
        s.select(0, 0, 4.75); s.select(0, 0, 3.7); s.select(0, 0, 1.0); s.select(0, 0, 3.2);
        edit(s, "join", [&] { s.tv.consolidateSelectedClips(); });
        auto after = s.lane(0);
        expectEquals((int) after.size(), 2, "one joined clip and the one that was not selected");
        if (after.size() != 2) return;
        expect(after[0] == restCopy, "the other clip is untouched");
        expectNear(after[1].start, 0.5, "start"); expectNear(after[1].end(), 5.0, "end");
        expect(after[1].file.isAChildOf(dir.getChildFile("Audio")), "saved in the project's audio folder");
        // 新しいクリップの両端 10 ms にはフェードが付く
        const auto joined = render(s, 6.5);
        float m = 0.0f;
        for (int i = 0; i < joined.getNumSamples() && i < before.getNumSamples(); ++i)
        {
            const double t = i / 48000.0;
            if (std::abs(t - 0.505) < 0.0055 || std::abs(t - 4.995) < 0.0055) continue;
            m = juce::jmax(m, std::abs(joined.getSample(0, i) - before.getSample(0, i)));
        }
        expect(m < 2.0e-4f, "same sound, largest difference " + juce::String(m, 6));

        // 1 つだけ / 別の行のクリップでは何もしない
        Scene n(2);
        n.add(0, 0, fileA, 0.0, 1.0, 0.0); n.add(1, 0, fileA, 0.0, 1.0, 0.0);
        const Song b2 = n.song();
        n.select(0, 0, 0.5);
        n.tv.consolidateSelectedClips();
        n.select(1, 0, 0.5);
        n.tv.consolidateSelectedClips();
        expect(same(n.song(), b2), "one clip, or clips of two tracks, are left alone");
    }

    // ── 本物の書き出しで、編集の前後を比べる ──
    void testRenderedSound()
    {
        beginTest("exported audio: only the edited part changes, and undo gives back identical audio");
        auto build = [this] (Scene& s)
        {
            auto* a = s.add(0, 0, fileA, 0.0, 6.0, 1.0);
            a->getGainPointsRW() = { { 1.0, 0.0f }, { 5.0, -6.0f } };
            s.add(0, 1, fileB, 1.0, 4.0, 2.0);
            s.add(1, 0, fileB, 0.5, 1.0, 8.0);
        };
        {
            Scene s(2); build(s);
            const auto before = render(s, 6.5);
            expect(before.getMagnitude(0, before.getNumSamples()) > 0.1f, "there is sound");
            s.range(0, 0, 2.0, 3.0);
            s.tv.deleteSelectionRange();
            const auto after = render(s, 6.5);
            expect(maxDiff(before, after, 1.989, 3.011) < 1.0e-6f, "delete: the rest is identical");
            expect(after.getMagnitude(96000, 48000) == 0.0f, "delete: the range is silent");
            s.undoOnce();
            expect(maxDiff(before, render(s, 6.5)) == 0.0f, "delete: undo is identical");
        }
        {
            Scene s(2); build(s);
            const auto before = render(s, 6.5);
            s.range(0, 1, 2.0, 3.0);
            s.tv.promoteTakeLane(0, 1);
            const auto after = render(s, 6.5);
            expect(maxDiff(before, after, 1.969, 3.031) < 1.0e-6f, "take: the rest is identical");
            float m = 0.0f;
            for (int i = 48000 * 2 + 1500; i < 48000 * 3 - 1500; ++i)   // テイク = B の (t - 1 + 2) 秒目
                m = juce::jmax(m, std::abs(after.getSample(0, i) - (-0.15f - 0.010f * (float) (i / 48000.0 + 1.0))));
            expect(m < 1.0e-5f, "take: exactly the take is heard, largest difference " + juce::String(m, 6));
            s.undoOnce();
            expect(maxDiff(before, render(s, 6.5)) == 0.0f, "take: undo is identical");
        }
        {
            Scene s(2); build(s);
            const auto before = render(s, 6.5);
            s.click({ s.x(3.0), s.y(0, 0, 0.7) }, juce::ModifierKeys::altModifier);
            expectEquals((int) s.lane(0).size(), 2, "split");
            expect(maxDiff(before, render(s, 6.5), 2.989, 3.011) < 1.0e-6f, "split: the rest is identical");
            // 切った 2 つをクロスフェードでつなぐと、切る前と同じ音になる
            s.range(0, 0, 2.8, 3.2);
            s.tv.applyCrossfadeToSelection();
            expect(maxDiff(before, render(s, 6.5)) < 2.0e-4f, "split and crossfade: the cut cannot be heard");
        }
    }

    // ── 並びの前後と、クロスフェードの近くでの編集 ──
    // 置いた順に手前になる。長いクリップの上に短いクリップが載り、下の部分は隠れている
    void testStackingOrder()
    {
        beginTest("cutting a clip that lies behind another keeps it behind");
        auto build = [this] (Scene& s)
        {
            s.add(0, 0, fileA, 0.5, 6.0, 1.0);        // 下
            s.add(0, 0, fileB, 4.0, 1.0, 3.0);        // 4〜5 秒を隠している
            s.add(0, 1, fileB, 1.0, 5.0, 8.0);        // テイク
            s.add(1, 0, fileB, 0.0, 0.5, 9.0);
        };
        auto check = [&] (const juce::String& what, double from, double to, auto&& fn)
        {
            Scene s(2); build(s);
            const auto before = s.lane(0);
            edit(s, what, [&] { fn(s); });
            expectOutsideUntouched(before, s.lane(0), from, to, what);
        };
        check("delete", 2.0, 3.0, [] (Scene& s) { s.range(0, 0, 2.0, 3.0); s.tv.deleteSelectionRange(); });
        check("take",   2.0, 3.0, [] (Scene& s) { s.range(0, 1, 2.0, 3.0); s.tv.promoteTakeLane(0, 1); });
        check("split",  2.0, 2.0, [] (Scene& s) { s.click({ s.x(2.0), s.y(0, 0, 0.7) }, juce::ModifierKeys::altModifier); });
        check("paste",  2.0, 2.5, [] (Scene& s)
        {
            s.select(1, 0, 0.25); s.tv.copySelectedClips(); s.tv.setPlayheadPosition(2.0);
            s.tv.pasteAtPlayhead(s.tm.getTrack(0));
        });
        check("drag from another track", 2.0, 2.5, [] (Scene& s)
              { s.drag({ s.x(0.25), s.y(1, 0, 0.7) }, { s.x(2.25), s.y(0, 0, 0.7) }); });
        {
            Scene s(1);
            s.add(0, 0, fileA, 0.5, 6.0, 1.0); s.add(0, 0, fileB, 4.0, 1.0, 3.0); s.add(0, 0, fileB, 7.0, 0.5, 9.0);
            const auto before = s.lane(0);
            edit(s, "drag along the row", [&] { s.drag({ s.x(7.25), s.y(0, 0, 0.7) }, { s.x(2.25), s.y(0, 0, 0.7) }); });
            for (double t = 2.6; t < 6.9; t += 0.01) if (! sameSound(heard(before, t), heard(s.lane(0), t))) { expect(false, "drag along the row: changed at " + juce::String(t)); break; }
        }

        beginTest("moving a clip from behind another and undoing puts it back behind");
        Scene s(1);
        s.add(0, 0, fileA, 0.5, 3.0, 1.0);
        s.add(0, 0, fileB, 3.0, 2.0, 3.0);
        // 再生側は変更の通知を受けた時の並びで作り直すので、最後の通知は並びを戻した後に来ること
        LaneCopy seen;
        s.tv.setEditChangeCallback([&] { seen = s.lane(0); });
        edit(s, "move away", [&] { s.drag({ s.x(1.5), s.y(0, 0, 0.7) }, { s.x(7.5), s.y(0, 0, 0.7) }); });
        s.undoOnce();
        expect(seen == s.lane(0), "the player is told after the order is back");
    }
    void testCutNearCrossfade()
    {
        beginTest("cutting close to a crossfade leaves a shorter crossfade, not a jump");
        auto build = [this] (Scene& s)
        {
            s.add(0, 0, fileA, 0.5, 2.5, 1.0)->setFadeOutSecs(0.5);
            s.add(0, 0, fileB, 2.5, 2.5, 3.0)->setFadeInSecs(0.5);
            s.add(0, 1, fileB, 0.0, 6.0, 8.0);
            s.add(1, 0, fileB, 0.0, 0.5, 9.0);
        };
        // 右のクリップが短く残る / 左が短く残る / 重なりの途中で切る
        for (const auto& cut : { std::pair<double, double> { 3.2, 3.7 }, { 1.8, 2.3 }, { 2.8, 3.3 }, { 2.2, 2.7 }, { 2.7, 2.8 } })
            for (int way = 0; way < 4; ++way)
            {
                Scene s(2); build(s);
                const auto   before = s.lane(0);
                const double a = cut.first, b = way == 3 ? a : way == 2 ? a + 0.5 : cut.second;
                const auto   what = juce::String(way == 0 ? "delete" : way == 1 ? "take" : way == 2 ? "paste" : "split") + " at " + juce::String(a, 2);
                edit(s, what, [&]
                {
                    if      (way == 0) { s.range(0, 0, a, b); s.tv.deleteSelectionRange(); }
                    else if (way == 1) { s.range(0, 1, a, b); s.tv.promoteTakeLane(0, 1); }
                    else if (way == 2) { s.select(1, 0, 0.25); s.tv.copySelectedClips(); s.tv.setPlayheadPosition(a); s.tv.pasteAtPlayhead(s.tm.getTrack(0)); }
                    else               s.click({ s.x(a), s.y(0, 0, 0.7) }, juce::ModifierKeys::altModifier);
                });
                expectOutsideUntouched(before, s.lane(0), a, b, what);
            }
    }
    void testDragCrossfade()
    {
        beginTest("dragging a crossfade far stops while both clips can still hold it");
        for (const double to : { -3.0, 3.0 })
        {
            Scene s(1);
            s.add(0, 0, fileA, 0.5, 2.5, 4.0)->setFadeOutSecs(0.5);
            s.add(0, 0, fileB, 2.5, 2.5, 5.0)->setFadeInSecs(0.5);
            edit(s, "drag", [&] { s.drag({ s.x(2.75), s.y(0, 0, 0.7) }, { s.x(2.75 + to), s.y(0, 0, 0.7) }); });
            const auto l = s.lane(0);
            expectNear(l[0].start, 0.5, "the left clip starts where it did");
            expectNear(l[1].end(), 5.0, "the right clip ends where it did");
            expectNear(l[0].end() - l[1].start, 0.5, "same overlap");
            expectNear(l[0].fadeOut, 0.5, "fade-out over the whole overlap");
            expectNear(l[1].fadeIn, 0.5, "fade-in over the whole overlap");
            expect(to < 0.0 ? l[1].start < 2.0 : l[1].start > 3.0, "it did move");
        }
        beginTest("moving one clip leaves the overlaps of the other clips alone");
        Scene s(1);
        s.add(0, 0, fileA, 0.5, 2.0, 1.0); s.add(0, 0, fileB, 2.0, 1.0, 3.0);   // ただの重なり
        s.add(0, 0, fileA, 6.0, 0.5, 9.0);
        const auto before = s.lane(0);
        edit(s, "move", [&] { s.drag({ s.x(6.25), s.y(0, 0, 0.7) }, { s.x(5.25), s.y(0, 0, 0.7) }); });
        const auto after = s.lane(0);
        expect(after[0] == before[0] && after[1] == before[1], "the overlapping pair is untouched");
    }
    void testCrossfadeChain()
    {
        beginTest("crossfading three clips in a row is undone completely, and doing it again adds no step");
        Scene s(1);
        s.add(0, 0, fileA, 0.5, 1.0, 1.0); s.add(0, 0, fileB, 1.5, 1.0, 3.0); s.add(0, 0, fileA, 2.5, 1.0, 5.0);
        edit(s, "chain", [&] { s.range(0, 0, 1.0, 3.0); s.tv.applyCrossfadeToSelection(); });
        const int steps = s.undo.getUndoDescriptions().size();
        s.range(0, 0, 1.0, 3.0);
        s.tv.applyCrossfadeToSelection();
        expectEquals(s.undo.getUndoDescriptions().size(), steps, "the crossfade key again");
        s.range(0, 0, 0.2, 0.7);
        s.tv.applyCrossfadeToSelection(TimelineView::FadeOpMode::FadesOnly);
        const int fades = s.undo.getUndoDescriptions().size();
        expectEquals(fades, steps + 1, "a fade");
        s.tv.applyCrossfadeToSelection(TimelineView::FadeOpMode::FadesOnly);
        expectEquals(s.undo.getUndoDescriptions().size(), fades, "the same fade again");
    }

    // ── 決まった乱数で編集を続ける ──
    void testRandomEdits()
    {
        beginTest("many random edits: each one touches only its own part and can be undone");
        // UTAWAVE_EDIT_SEEDS="開始,個数" で試す組を変えられる
        const auto seeds = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_EDIT_SEEDS", "1,12"), ",", "");
        for (int i = 0; i < seeds[1].getIntValue(); ++i) randomRun(seeds[0].getIntValue() + i);
    }

    // テイク採用とクロスフェード / フェードのキーを、でたらめな並び・範囲・選び方で動かす。
    // UTAWAVE_RANGE_SEEDS="開始,個数"、UTAWAVE_RANGE_TRACE=ファイル で結果を全部書き出す
    // (処理を整理する時は、前と後のファイルが完全に同じになることを確かめる)
    void testTakesAndFadesEverywhere()
    {
        beginTest("takes, crossfades and fades on any arrangement stay inside their files and can be undone");
        const auto seeds = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_RANGE_SEEDS", "1,60"), ",", "");
        juce::String trace;
        for (int i = 0; i < seeds[1].getIntValue(); ++i) rangeRun(seeds[0].getIntValue() + i, trace);
        const auto out = juce::SystemStats::getEnvironmentVariable("UTAWAVE_RANGE_TRACE", {});
        if (out.isNotEmpty()) juce::File(out).replaceWithText(trace);
    }
    static juce::String everything(const Lane& lane)
    {
        juce::String s;
        auto n = [] (double v) { return juce::String(v, 12) + " "; };
        for (auto& c : lane.clips)
        {
            s << "  " << c->getFile().getFileNameWithoutExtension() << " " << c->getName() << " " << n(c->getStartPosition())
              << n(c->getDuration()) << n(c->getFileOffset()) << n(c->getFadeInSecs()) << n(c->getFadeOutSecs())
              << (int) c->getFadeInCurve() << (int) c->getFadeOutCurve() << " " << n(c->getGain())
              << (c->hasCustomColour() ? c->getColour().toString() : "-") << " x" << c->getStretch().ratio << " " << c->getAra().pluginId;
            for (auto& p : c->getGainPoints()) s << " (" << n(p.time) << n(p.dB) << ")";
            s << "\n";
        }
        return s;
    }
    // でたらめな並び (トラック 1 の本体とテイク 2 つ、トラック 2 の本体)。すき間・重なり・分けた録音を混ぜる
    void scatterClips(Scene& s, juce::Random& r)
    {
        auto rnd = [&r] (double a, double b) { return a + (b - a) * r.nextDouble(); };
        const juce::File files[] = { fileA, fileB, shortFile, waveFile };
        for (int row = 0; row < 4; ++row)
        {
            double pos = rnd(0.0, 1.0);
            while (pos < 8.0)
            {
                const auto   f    = files[r.nextInt(4)];
                const double full = f == shortFile ? 2.0 : 20.0;
                const double len  = juce::jmin(full, r.nextInt(5) == 0 ? rnd(0.02, 0.2) : rnd(0.3, 2.5));
                auto* c = s.add(row / 3, row % 3, f, pos, len, r.nextInt(3) == 0 ? 0.0 : r.nextInt(4) == 0 ? full - len : rnd(0.0, full - len));
                if (r.nextInt(3) == 0) { c->setFadeInSecs(rnd(0.0, len)); c->setFadeOutSecs(rnd(0.0, len)); }
                if (r.nextInt(4) == 0) { c->setFadeInCurve((FadeCurve) r.nextInt(4)); c->setFadeOutCurve((FadeCurve) r.nextInt(4)); }
                if (r.nextInt(4) == 0) c->setGain((float) rnd(0.2, 1.5));
                if (r.nextInt(4) == 0) c->setName("n" + juce::String(r.nextInt(100)));
                if (r.nextInt(5) == 0) c->setColour(juce::Colour((juce::uint32) (0xff000000u + (juce::uint32) r.nextInt(0xffffff))));
                if (r.nextInt(6) == 0) { ClipStretch x; x.ratio = 1.5; x.source = f; c->setStretch(x); }
                if (r.nextInt(3) == 0) c->getGainPointsRW() = { { rnd(0.0, len * 0.4), (float) rnd(-12.0, 0.0) }, { rnd(len * 0.5, len), (float) rnd(-12.0, 6.0) } };
                if (len > 0.3 && r.nextInt(4) == 0)   // 同じ録音を分けたもの (続けて鳴る)
                {
                    const double cut = rnd(0.1, len - 0.1), lap = r.nextBool() ? 0.03 : 0.0;
                    c->setDuration(cut + lap);
                    s.add(row / 3, row % 3, f, pos + cut, len - cut, c->getFileOffset() + cut);
                }
                const int next = r.nextInt(6);
                pos += len + (next < 2 ? rnd(0.001, 0.6) : next == 2 ? -rnd(0.005, len * 0.9) : next == 3 ? -0.03 : 0.0);
            }
        }
    }
    // 範囲削除・コピー・カット・貼り付け・複製・ナッジ・結合・別の行への移動・分割を、でたらめな並びで動かす。
    // UTAWAVE_CUT_SEEDS="開始,個数"、UTAWAVE_CUT_TRACE=ファイル で結果を全部書き出す
    void testCutsAndMovesEverywhere()
    {
        beginTest("cutting, pasting and moving on any arrangement stays inside the files and can be undone");
        const auto seeds = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_CUT_SEEDS", "1,40"), ",", "");
        juce::String trace;
        for (int i = 0; i < seeds[1].getIntValue(); ++i) cutRun(seeds[0].getIntValue() + i, trace);
        const auto out = juce::SystemStats::getEnvironmentVariable("UTAWAVE_CUT_TRACE", {});
        if (out.isNotEmpty()) juce::File(out).replaceWithText(trace);
    }
    static juce::String nameOnly(const juce::String& text)   // 結合した音声の名前は時刻が入る
    {
        auto lines = juce::StringArray::fromLines(text);
        for (auto& l : lines)
            if (l.startsWith("  Consolidated_")) l = "  Consolidated" + l.fromFirstOccurrenceOf(" Consolidated ", false, false);
        return lines.joinIntoString("\n");
    }
    void cutRun(int seed, juce::String& trace)
    {
        juce::Random r(seed);
        Scene s(2);
        auto rnd = [&r] (double a, double b) { return a + (b - a) * r.nextDouble(); };
        s.tv.getAudioFolder = [this] { return dir; };
        scatterClips(s, r);
        const Song first = s.song();
        for (int step = 0; step < 14; ++step)
        {
            const Song before = s.song();
            const int  stepsBefore = s.undo.getUndoDescriptions().size(), row = r.nextInt(4), op = r.nextInt(10);
            const int  track = row / 3, lane = row % 3;
            double a = rnd(0.0, 8.0), b = a + (r.nextInt(5) == 0 ? rnd(0.0005, 0.08) : rnd(0.1, 4.0));
            if (const auto l = s.lane(track, lane); r.nextBool() && ! l.empty())
            {
                const auto& c = l[(size_t) r.nextInt((int) l.size())];
                a = c.start; if (r.nextBool()) b = c.end();
                if (b <= a) b = a + 0.5;
            }
            const auto what = "cut seed " + juce::String(seed) + " step " + juce::String(step) + " op " + juce::String(op) + " row " + juce::String(row);
            s.tv.clearSelectionsAfterExternalEdit();
            s.noRange();
            auto pick = [&] (int n) { for (int i = 0; i < n; ++i) s.select(track, lane, rnd(0.0, 9.0)); };
            s.tv.setPlayheadPosition(r.nextInt(9000) / 1000.0);
            switch (op)
            {
                case 0: case 1: s.range(track, lane, a, b); s.tv.deleteSelectionRange(); break;
                case 2: s.range(track, lane, a, b); s.tv.copySelectedClips(); s.noRange(); s.tv.pasteAtPlayhead(r.nextBool() ? s.tm.getTrack(r.nextInt(2)) : nullptr); break;
                case 3: s.range(track, lane, a, b); s.tv.cutSelectedClips(); break;
                case 4: pick(3); s.tv.copySelectedClips(); s.tv.pasteAtPlayhead(r.nextBool() ? s.tm.getTrack(r.nextInt(2)) : nullptr); break;
                case 5: pick(3); s.tv.duplicateSelectedClips(); break;
                case 6: pick(3); s.tv.nudgeSelectedClips(rnd(-1.0, 1.0)); break;
                case 7: pick(2); if (r.nextInt(3) == 0) s.tv.consolidateSelectedClips(); else s.tv.deleteSelectedClips(); break;
                case 8:   // 選んだ中の 1 つを掴んで、どこかの行へ
                {
                    pick(2);
                    const int to = r.nextInt(4);
                    s.drag({ s.x(a + 0.05), s.y(track, lane, 0.7) }, { s.x(rnd(0.0, 8.0)), s.y(to / 3, to % 3, 0.7) });
                    break;
                }
                case 9: s.click({ s.x(a + 0.2), s.y(track, lane, 0.7) }, juce::ModifierKeys::altModifier); break;
            }
            const Song after = s.song();
            trace << what << " undo " << s.undo.getUndoDescriptions().size() << "\n";
            for (int t = 0; t < 2; ++t) for (int l = 0; l < s.tm.getTrack(t)->getLaneCount(); ++l) trace << " " << t << "/" << l << "\n" << nameOnly(everything(*s.tm.getTrack(t)->getLane(l)));
            for (auto& t : after) for (auto& l : t) for (auto& c : l)
                expect(c.start >= -1.0e-9 && c.dur > 0.0 && c.offset >= -1.0e-9 && c.fadeIn + c.fadeOut <= c.dur + 1.0e-9,
                       what + ": a valid clip: " + describe({ c }));
            const int added = s.undo.getUndoDescriptions().size() - stepsBefore;
            if (op != 3 && op != 2 && op != 4) expect(added == (after == before ? 0 : 1), what + ": undo steps " + juce::String(added));
            if (added == 0) continue;
            s.undoOnce(); expect(same(s.song(), before), what + ": undo");
            s.redoOnce(); expect(same(s.song(), after),  what + ": redo");
        }
        while (s.undo.canUndo()) s.undoOnce();
        expect(same(s.song(), first), "undoing everything restores the start, cut seed " + juce::String(seed));
    }

    void rangeRun(int seed, juce::String& trace)
    {
        juce::Random r(seed);
        Scene s(2);
        auto rnd = [&r] (double a, double b) { return a + (b - a) * r.nextDouble(); };
        AppSettings settings;
        settings.snapMode = SnapMode::Off;
        settings.playheadFollowsSelection = false;
        settings.zeroCrossingFade = r.nextInt(3) == 0;
        s.tv.setAppSettings(settings);
        scatterClips(s, r);
        const Song first = s.song();
        for (int step = 0; step < 14; ++step)
        {
            const Song before = s.song();
            const int  stepsBefore = s.undo.getUndoDescriptions().size(), row = r.nextInt(4), op = r.nextInt(6);
            double a = rnd(0.0, 8.0), b = a + (r.nextInt(5) == 0 ? rnd(0.0005, 0.08) : rnd(0.1, 4.0));
            // 半分は、どれかのクリップの端に合わせた範囲
            if (const auto l = s.lane(row / 3, row % 3); r.nextBool() && ! l.empty())
            {
                const auto& c = l[(size_t) r.nextInt((int) l.size())];
                a = c.start; if (r.nextBool()) b = c.end();
                if (b <= a) b = a + 0.5;
            }
            const auto what = "seed " + juce::String(seed) + " step " + juce::String(step) + " op " + juce::String(op) + " row " + juce::String(row);
            s.tv.clearSelectionsAfterExternalEdit();
            s.noRange();
            if (op < 2)
            {
                const int take = 1 + r.nextInt(2);
                if (op == 0) { s.range(0, take, a, b); s.tv.promoteTakeLane(0, take); }
                else         { s.select(0, take, rnd(0.0, 9.0)); s.tv.copySelectionRangeToRecLane(); }
            }
            else
            {
                const auto mode = op == 5 ? TimelineView::FadeOpMode::FadesOnly : TimelineView::FadeOpMode::CrossfadeOnly;
                if (op == 4) for (int i = 0; i < 4; ++i) s.select(row / 3, row % 3, rnd(0.0, 9.0));
                else         s.range(row / 3, row % 3, a, b);
                s.tv.applyCrossfadeToSelection(mode);
            }
            const Song after = s.song();
            trace << what << " undo " << s.undo.getUndoDescriptions().size() << " calls " << s.changes << " kept " << (int) s.deferred.size() << "\n";
            for (int t = 0; t < 2; ++t) for (int l = 0; l < s.tm.getTrack(t)->getLaneCount(); ++l) trace << " " << t << "/" << l << "\n" << everything(*s.tm.getTrack(t)->getLane(l));
            for (size_t t = 0; t < after.size(); ++t)
                for (size_t l = 0; l < after[t].size(); ++l)
                {
                    if ((op < 2 && (t != 0 || l != 0)) || (op >= 2 && (int) t != row / 3)) expect(after[t][l] == before[t][l], what + ": another row changed");
                    for (auto& c : after[t][l])
                        expect(c.start >= -1.0e-9 && c.dur > 0.0 && c.offset >= -1.0e-9 && c.fadeIn + c.fadeOut <= c.dur + 1.0e-9
                               && c.offset + c.dur <= (c.file == shortFile ? 2.0 : 20.0) + 1.0e-6,
                               what + ": inside its file: " + describe({ c }));
                }
            const int added = s.undo.getUndoDescriptions().size() - stepsBefore;
            expect(added == (after == before ? 0 : 1), what + ": undo steps " + juce::String(added));
            if (added == 0) continue;
            s.undoOnce(); expect(same(s.song(), before), what + ": undo");
            s.redoOnce(); expect(same(s.song(), after),  what + ": redo");
        }
        while (s.undo.canUndo()) s.undoOnce();
        expect(same(s.song(), first), "undoing everything restores the start, seed " + juce::String(seed));
    }

    int failures { 0 };
    int getRunnerFailures() const { return failures; }
    void expect(bool ok, const juce::String& message = {}) { if (! ok) ++failures; juce::UnitTest::expect(ok, message); }

    void randomRun(int seed)
    {
        juce::Random r(seed);
        Scene s(3);
        auto rnd = [&r] (double a, double b) { return a + (b - a) * r.nextDouble(); };
        for (int t = 0; t < 3; ++t)
            for (int l = 0; l < (t == 0 ? 3 : 1); ++l)
            {
                double pos = rnd(0.0, 1.0);
                while (pos < 10.0)
                {
                    const double len = rnd(0.6, 3.0);
                    auto* c = s.add(t, l, r.nextBool() ? fileA : fileB, pos, len, rnd(0.2, 14.0));
                    c->setGain((float) rnd(0.3, 1.0));
                    if (r.nextInt(3) == 0) c->getGainPointsRW() = { { rnd(0.0, len * 0.4), (float) rnd(-12.0, 0.0) },
                                                                    { rnd(len * 0.5, len), (float) rnd(-12.0, 0.0) } };
                    const int next = r.nextInt(6);             // すき間 / 重なり / 接する
                    pos += len + (next < 2 ? rnd(0.1, 1.0) : next == 2 ? -rnd(0.05, len * 0.6) : 0.0);
                }
            }
        const Song first = s.song();
        std::vector<Song> history { first };
        for (int step = 0; step < 24; ++step)
        {
            const Song before = s.song();
            const int  ti = r.nextInt(3);
            const int  li = ti == 0 ? r.nextInt(3) : 0;
            const double a = rnd(0.0, 9.0), b = a + rnd(0.15, 3.0);
            const int op = r.nextInt(8);
            const juce::String what = "seed " + juce::String(seed) + " step " + juce::String(step) + " op " + juce::String(op)
                                      + " track " + juce::String(ti + 1) + " lane " + juce::String(li) + " range "
                                      + juce::String(a, 4) + "-" + juce::String(b, 4);
            int    changedTrack = ti, changedLane = li;
            double from = a, to = b, margin = op == 0 || op == 2 ? 0.0101 : 0.001;   // 切った残りは最短 10 ms
            s.tv.clearSelectionsAfterExternalEdit();
            s.noRange();
            const int pasteTrack = r.nextInt(3);
            const double pasteAt = r.nextInt(9000) / 1000.0;   // 0.1 ms 未満の移動は再生位置に反映されないため 1 ms 刻み
            const int stepsBefore = s.undo.getUndoDescriptions().size();
            switch (op)
            {
                case 0:   // 範囲の削除
                    s.range(ti, li, a, b);
                    s.tv.deleteSelectionRange();
                    expectSilent(s.lane(ti, li), a + 0.0101, b, what);   // 残りは最短 10 ms
                    break;
                case 1:   // 範囲のコピー → 別の場所へ
                {
                    s.range(ti, li, a, b);
                    s.tv.copySelectedClips();
                    s.noRange();
                    const double at = pasteAt;
                    changedTrack = pasteTrack; changedLane = 0;
                    s.tv.setPlayheadPosition(at);
                    s.tv.pasteAtPlayhead(s.tm.getTrack(changedTrack));
                    const auto src = before[(size_t) ti][(size_t) li], dst = s.lane(changedTrack);
                    for (double u = 0.002; u < b - a; u += 0.007)
                    {
                        auto h = heard(src, a + u);
                        if (h.size() != 1 || nearEdge(src, a + u, 0.032) || u < 0.032 || u > b - a - 0.032) continue;
                        if (! sameSound(h, heard(dst, at + u)))
                        {
                            expect(false, what + ": pasted sound differs at " + juce::String(u, 4) + describeSound(h) + " / " + describeSound(heard(dst, at + u)) + "\n  src " + describe(src) + "\n  dst " + describe(dst));
                            break;
                        }
                    }
                    from = at; to = at + (b - a); margin = 0.031;
                    break;
                }
                case 2:   // 範囲のカット
                    s.range(ti, li, a, b);
                    s.tv.cutSelectedClips();
                    expectSilent(s.lane(ti, li), a + 0.0101, b, what);   // 残りは最短 10 ms
                    break;
                case 3:   // テイクの採用
                    changedTrack = 0; changedLane = 0;
                    s.range(0, 1 + r.nextInt(2), a, b);
                    s.tv.promoteTakeLane(0, s.tv.getSelectionFocusLane());
                    margin = 0.0601;
                    break;
                case 4:   // クロスフェード
                    s.range(ti, li, a, b);
                    s.tv.applyCrossfadeToSelection();
                    margin = 0.0601;
                    break;
                case 5:   // 分割
                {
                    const auto id = s.y(ti, li, 0.7);
                    s.click({ s.x(a), id }, juce::ModifierKeys::altModifier);
                    from = to = a; margin = 0.016;   // 切り口の 10 ms フェードの分
                    break;
                }
                case 7:   // つかんで横へ動かす
                {
                    const auto lane = before[(size_t) ti][(size_t) li];
                    const ClipCopy* held = nullptr;
                    bool nearAnEdge = false;
                    for (auto& c : lane)
                    {
                        if (a > c.start && a < c.end()) held = &c;             // 手前 (後ろの順) のもの
                        nearAnEdge |= std::abs(a - c.start) < 0.1 || std::abs(a - c.end()) < 0.1;
                    }
                    const double by = rnd(-2.0, 2.0);
                    if (held == nullptr || nearAnEdge) continue;
                    s.drag({ s.x(a), s.y(ti, li, 0.7) }, { s.x(a + by), s.y(ti, li, 0.7) });
                    double now = held->start;
                    for (auto& c : s.lane(ti, li)) if (c.uid == held->uid) now = c.start;
                    from = juce::jmin(now, held->start); to = juce::jmax(now, held->start) + held->dur;
                    margin = 0.031;
                    if (heard(lane, a).size() > 1)   // クロスフェードの上をつかむと、つなぎ目だけが動く
                    {
                        from = 99.0; to = 0.0;
                        for (const auto& l : { lane, s.lane(ti, li) })
                            for (auto& p : l)
                                for (auto& q : l)
                                    if (p.start < q.start && p.end() < q.end() && p.start < a && q.end() > a && p.end() > q.start
                                        && heard(l, (q.start + p.end()) * 0.5).size() > 1)
                                    { from = juce::jmin(from, q.start); to = juce::jmax(to, p.end()); }
                    }
                    break;
                }
                default:  // フェード
                    s.range(ti, li, a, b);
                    s.tv.applyCrossfadeToSelection(TimelineView::FadeOpMode::FadesOnly);
                    break;
            }
            const Song after = s.song();
            const int  failsBefore = getRunnerFailures();
            for (int t = 0; t < 3; ++t)
                for (int l = 0; l < (int) after[(size_t) t].size(); ++l)
                {
                    const auto &x0 = before[(size_t) t][(size_t) l], &x1 = after[(size_t) t][(size_t) l];
                    if (t == changedTrack && l == changedLane) expectOutsideUntouched(x0, x1, from, to, what, margin, op == 3 || op == 6, op == 4, op != 4 && op != 6);
                    else expect(x0 == x1, what + ": another row changed");
                }
            const int steps = s.undo.getUndoDescriptions().size() - stepsBefore;
            if (after == before)
            {
                expect(steps == 0, what + ": nothing changed, but an empty undo step was added");
                if (steps != 0) s.undoOnce();
                continue;
            }
            s.undoOnce();
            expect(same(s.song(), before), what + ": undo");
            s.redoOnce();
            expect(same(s.song(), after), what + ": redo");
            history.push_back(after);
            if (getRunnerFailures() != failsBefore) return;   // 同じ原因の失敗を並べない
        }
        for (size_t i = history.size(); i-- > 1;)
        {
            expect(same(s.song(), history[i]), "undo chain, seed " + juce::String(seed));
            s.undoOnce();
        }
        expect(same(s.song(), first), "undoing everything restores the start, seed " + juce::String(seed));
        while (s.undo.canRedo()) s.redoOnce();
        expect(same(s.song(), history.back()), "redoing everything gives the end, seed " + juce::String(seed));
    }
};

static TimelineEditTests timelineEditTests;

} // namespace
