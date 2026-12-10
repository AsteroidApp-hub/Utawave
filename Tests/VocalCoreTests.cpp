// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// vocalcore (歌声のピッチ編集エンジン) のユニットテスト。
// 合成した「声らしい」周期信号 (倍音 30 本・1/k 減衰・任意の音程カーブ) で、解析 (f0 / 音符分け) と
// 合成 (音程の移動 / まっすぐにする / 未編集区間のビット同一) を確認する。

#include <JuceHeader.h>
#include "../Source/Audio/vocalcore/VocalCore.h"
#include <cmath>
#include <functional>

namespace
{
constexpr double kSr = 48000.0;
constexpr double kTwoPi = 6.283185307179586;

float hzToCents(double hz) { return (float) (6900.0 + 1200.0 * std::log2(hz / 440.0)); }

// f0Of(t) Hz の音程カーブで声らしい信号を作る (f0Of が 0 を返す区間は無音)
std::vector<float> makeVoice(double seconds, const std::function<double(double)>& f0Of, float amp = 0.3f)
{
    const int n = (int) (seconds * kSr);
    std::vector<float> x((size_t) n, 0.0f);
    double phase = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const double f0 = f0Of(i / kSr);
        if (f0 <= 0.0) { phase = 0.0; continue; }
        phase += f0 / kSr;
        double s = 0.0;
        for (int k = 1; k <= 30 && k * f0 < 0.45 * kSr; ++k)
            s += std::sin(kTwoPi * k * phase) / k;
        x[(size_t) i] = (float) (amp * 0.6 * s);
    }
    return x;
}

// [t0, t1] の有声フレームの音程 (セント) の中央値
float medianCents(const vocalcore::Analysis& a, double t0, double t1)
{
    std::vector<float> v;
    for (auto& f : a.frames)
        if (f.voiced && f.timeSec >= t0 && f.timeSec <= t1) v.push_back(f.cents);
    if (v.empty()) return 0.0f;
    std::nth_element(v.begin(), v.begin() + (std::ptrdiff_t) (v.size() / 2), v.end());
    return v[v.size() / 2];
}

// [t0, t1] の有声フレームの音程の標準偏差 (セント)
float centsStdDev(const vocalcore::Analysis& a, double t0, double t1)
{
    double sum = 0, sum2 = 0; int n = 0;
    for (auto& f : a.frames)
        if (f.voiced && f.timeSec >= t0 && f.timeSec <= t1) { sum += f.cents; sum2 += (double) f.cents * f.cents; ++n; }
    if (n < 2) return 0.0f;
    const double m = sum / n;
    return (float) std::sqrt(std::max(0.0, sum2 / n - m * m));
}

double rms(const std::vector<float>& x, double t0, double t1)
{
    double s = 0; int n = 0;
    for (int i = (int) (t0 * kSr); i < (int) (t1 * kSr) && i < (int) x.size(); ++i) { s += (double) x[(size_t) i] * x[(size_t) i]; ++n; }
    return n > 0 ? std::sqrt(s / n) : 0.0;
}

std::vector<float> renderMono(const std::vector<float>& in, const vocalcore::Analysis& a,
                              const std::vector<vocalcore::NoteEdit>& edits)
{
    std::vector<float> out(in.size(), 0.0f);
    const float* ip = in.data();
    float* op = out.data();
    vocalcore::render(&ip, &op, 1, a, edits);
    return out;
}

class VocalCoreTests : public juce::UnitTest
{
public:
    VocalCoreTests() : juce::UnitTest("VocalCore (pitch editing engine)") {}

    void runTest() override
    {
        testSteadyNote();
        testTwoNotes();
        testVibratoStaysOneNote();
        testSilence();
        testShiftWholeNote();
        testIdentityIsBitExact();
        testEditOneNoteOnly();
        testFlattenRemovesVibrato();
        testStereoAndCancel();
    }

    void testSteadyNote()
    {
        beginTest("analyze: steady 220 Hz -> voiced, accurate f0, one note");
        const auto x = makeVoice(1.0, [](double) { return 220.0; });
        const auto a = vocalcore::analyze(x.data(), (std::int64_t) x.size(), kSr);
        int voiced = 0;
        for (auto& f : a.frames) voiced += f.voiced ? 1 : 0;
        expect(voiced > (int) a.frames.size() * 9 / 10, "almost all frames voiced");
        expectWithinAbsoluteError(medianCents(a, 0.1, 0.9), hzToCents(220.0), 5.0f, "f0 within 5 cents");
        expectEquals((int) a.notes.size(), 1, "one note");
        if (!a.notes.empty())
            expectWithinAbsoluteError(a.notes[0].centerCents, hzToCents(220.0), 5.0f, "note centre = A3");
        expectEquals((int) a.runs.size(), 1, "one voiced run");
        if (!a.runs.empty())
        {
            const auto& m = a.runs[0].marks;
            // マーク間隔 = 1 周期 (218.2 サンプル)
            const double avg = (double) (m.back() - m.front()) / (double) (m.size() - 1);
            expectWithinAbsoluteError(avg, kSr / 220.0, 1.0, "pitch marks one period apart");
        }
    }

    void testTwoNotes()
    {
        beginTest("analyze: two legato notes split at the pitch change");
        const auto x = makeVoice(1.2, [](double t) { return t < 0.6 ? 220.0 : 261.63; });
        const auto a = vocalcore::analyze(x.data(), (std::int64_t) x.size(), kSr);
        expectEquals((int) a.notes.size(), 2, "two notes");
        if (a.notes.size() == 2)
        {
            expectWithinAbsoluteError(a.notes[0].centerCents, hzToCents(220.0), 10.0f, "note 1 = A3");
            expectWithinAbsoluteError(a.notes[1].centerCents, hzToCents(261.63), 10.0f, "note 2 = C4");
            expectWithinAbsoluteError(a.notes[1].startSec, 0.6, 0.04, "boundary near 0.6 s");
        }
    }

    void testVibratoStaysOneNote()
    {
        beginTest("analyze: +-40 cent vibrato stays one note");
        const auto x = makeVoice(1.5, [](double t) { return 220.0 * std::pow(2.0, 0.40 / 12.0 * std::sin(kTwoPi * 5.5 * t)); });
        const auto a = vocalcore::analyze(x.data(), (std::int64_t) x.size(), kSr);
        expectEquals((int) a.notes.size(), 1, "vibrato does not split the note");
        expect(centsStdDev(a, 0.2, 1.3) > 20.0f, "vibrato is visible in the pitch track");
    }

    void testSilence()
    {
        beginTest("analyze/render: silence -> no notes, output unchanged");
        std::vector<float> x((size_t) kSr, 0.0f);
        const auto a = vocalcore::analyze(x.data(), (std::int64_t) x.size(), kSr);
        expect(a.notes.empty() && a.runs.empty(), "no notes");
        const auto y = renderMono(x, a, {});
        expect(y == x, "silence stays silence");
    }

    void testShiftWholeNote()
    {
        beginTest("render: +2 semitones on a note -> f0 moves, length and level kept");
        const auto x = makeVoice(1.0, [](double t) { return (t > 0.1 && t < 0.9) ? 220.0 : 0.0; });
        const auto a = vocalcore::analyze(x.data(), (std::int64_t) x.size(), kSr);
        expectEquals((int) a.notes.size(), 1, "one note");
        std::vector<vocalcore::NoteEdit> e(a.notes.size());
        for (auto& ed : e) ed.shiftCents = 200.0f;
        const auto y = renderMono(x, a, e);
        expectEquals((int) y.size(), (int) x.size(), "length kept");
        const auto b = vocalcore::analyze(y.data(), (std::int64_t) y.size(), kSr);
        expectWithinAbsoluteError(medianCents(b, 0.2, 0.8), hzToCents(220.0) + 200.0f, 10.0f, "f0 raised by 200 cents");
        const double r0 = rms(x, 0.2, 0.8), r1 = rms(y, 0.2, 0.8);
        expect(r1 > r0 * 0.8 && r1 < r0 * 1.25, "level kept within ~2 dB");
        bool finite = true;
        for (float v : y) finite = finite && std::isfinite(v);
        expect(finite, "no NaN/Inf");
        // 無音区間は触らない
        bool silentKept = true;
        for (int i = 0; i < (int) (0.05 * kSr); ++i) silentKept = silentKept && y[(size_t) i] == 0.0f;
        expect(silentKept, "leading silence untouched");
    }

    void testIdentityIsBitExact()
    {
        beginTest("render: no edits -> bit-identical");
        const auto x = makeVoice(1.0, [](double t) { return t < 0.5 ? 220.0 : 330.0; });
        const auto a = vocalcore::analyze(x.data(), (std::int64_t) x.size(), kSr);
        std::vector<vocalcore::NoteEdit> e(a.notes.size());
        expect(renderMono(x, a, e) == x, "unchanged with zero edits");
        expect(renderMono(x, a, {}) == x, "unchanged with empty edit list");
    }

    void testEditOneNoteOnly()
    {
        beginTest("render: editing note 2 leaves note 1 bit-identical (away from the boundary)");
        const auto x = makeVoice(1.2, [](double t) { return t < 0.6 ? 220.0 : 261.63; });
        const auto a = vocalcore::analyze(x.data(), (std::int64_t) x.size(), kSr);
        expectEquals((int) a.notes.size(), 2, "two notes");
        if (a.notes.size() != 2) return;
        std::vector<vocalcore::NoteEdit> e(2);
        e[1].shiftCents = -100.0f;
        const auto y = renderMono(x, a, e);
        // 境界の 0.6s から 60ms (平滑 2 フレーム + 広げ 3 フレーム + 5ms ランプ) より手前は同一
        bool same = true;
        for (int i = 0; i < (int) (0.54 * kSr); ++i) same = same && y[(size_t) i] == x[(size_t) i];
        expect(same, "note 1 untouched");
        const auto b = vocalcore::analyze(y.data(), (std::int64_t) y.size(), kSr);
        expectWithinAbsoluteError(medianCents(b, 0.75, 1.1), hzToCents(261.63) - 100.0f, 10.0f, "note 2 lowered by 100 cents");
        expectWithinAbsoluteError(medianCents(b, 0.1, 0.5), hzToCents(220.0), 5.0f, "note 1 pitch kept");
    }

    void testFlattenRemovesVibrato()
    {
        beginTest("render: flatten=1 removes most of the vibrato, centre kept");
        const auto x = makeVoice(1.5, [](double t) { return 220.0 * std::pow(2.0, 0.40 / 12.0 * std::sin(kTwoPi * 5.5 * t)); });
        const auto a = vocalcore::analyze(x.data(), (std::int64_t) x.size(), kSr);
        std::vector<vocalcore::NoteEdit> e(a.notes.size());
        for (auto& ed : e) ed.flatten = 1.0f;
        const auto y = renderMono(x, a, e);
        const auto b = vocalcore::analyze(y.data(), (std::int64_t) y.size(), kSr);
        const float before = centsStdDev(a, 0.2, 1.3), after = centsStdDev(b, 0.2, 1.3);
        expect(after < before * 0.4f, "vibrato depth reduced by more than 60%");
        expectWithinAbsoluteError(medianCents(b, 0.2, 1.3), hzToCents(220.0), 8.0f, "centre pitch kept");
    }

    void testStereoAndCancel()
    {
        beginTest("render stereo uses the same marks per channel / analyze can be cancelled");
        const auto x = makeVoice(0.8, [](double) { return 196.0; });
        const auto a = vocalcore::analyze(x.data(), (std::int64_t) x.size(), kSr);
        std::vector<float> r(x.size());
        for (size_t i = 0; i < x.size(); ++i) r[i] = 0.5f * x[i];
        std::vector<float> ol(x.size()), orr(x.size());
        const float* ins[2] = { x.data(), r.data() };
        float* outs[2] = { ol.data(), orr.data() };
        std::vector<vocalcore::NoteEdit> e(a.notes.size());
        for (auto& ed : e) ed.shiftCents = 300.0f;
        vocalcore::render(ins, outs, 2, a, e);
        bool scaled = true;
        for (size_t i = 0; i < x.size(); ++i) scaled = scaled && std::abs(orr[i] - 0.5f * ol[i]) < 1.0e-5f;
        expect(scaled, "right channel = 0.5 x left channel (shared grains)");

        int calls = 0;
        const auto c = vocalcore::analyze(x.data(), (std::int64_t) x.size(), kSr,
                                          [&](float) { return ++calls < 1; });
        expect(c.frames.empty() && c.notes.empty(), "cancelled analysis returns empty result");
    }
};

static VocalCoreTests vocalCoreTests;
}
