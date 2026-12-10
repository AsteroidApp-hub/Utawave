#include "VocalCore.h"

#include <algorithm>
#include <cmath>

namespace vocalcore
{
namespace
{
    constexpr double kPi            = 3.14159265358979323846;
    constexpr double kMinHz         = 60.0;
    constexpr double kMaxHz         = 1000.0;
    constexpr double kHopSec        = 0.005;
    constexpr float  kYinThreshold  = 0.15f;
    constexpr float  kVoicedMaxCmndf = 0.35f;
    constexpr double kGateDb        = -50.0;   // これより小さい音は無声扱い
    constexpr int    kMinRunFrames  = 6;       // 30ms 未満の有声区間は捨てる
    constexpr float  kNoteSplitCents = 80.0f;  // 音符を分ける音程差
    constexpr int    kNoteSplitFrames = 10;    // 分けるのに必要な持続 (50ms)
    constexpr int    kMinNoteFrames = 16;      // 80ms 未満の音符 (音の移り変わり) は近い音程の隣へ併合
    constexpr double kBlendFadeSec  = 0.005;

    float hzToCents(double hz) { return (float) (6900.0 + 1200.0 * std::log2(hz / 440.0)); }

    // ゼロ位相 2 次ローパス (ピッチマークの山探し用。前後 2 回掛けて位相ずれを消す)
    std::vector<float> zeroPhaseLowpass(const float* x, std::int64_t n, double sr, double fc)
    {
        std::vector<float> y(x, x + n);
        const double w0 = 2.0 * kPi * fc / sr;
        const double cw = std::cos(w0), alpha = std::sin(w0) / (2.0 * 0.7071);
        const double a0 = 1.0 + alpha;
        const double b0 = (1.0 - cw) * 0.5 / a0, b1 = (1.0 - cw) / a0, b2 = b0;
        const double a1 = -2.0 * cw / a0, a2 = (1.0 - alpha) / a0;
        auto pass = [&](bool reverse)
        {
            double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
            for (std::int64_t k = 0; k < n; ++k)
            {
                const std::int64_t i = reverse ? n - 1 - k : k;
                const double xi = y[(size_t) i];
                const double yi = b0 * xi + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
                x2 = x1; x1 = xi; y2 = y1; y1 = yi;
                y[(size_t) i] = (float) yi;
            }
        };
        pass(false);
        pass(true);
        return y;
    }

    // 1/decim へ間引く (窓付き sinc ローパス)
    std::vector<float> decimate(const float* x, std::int64_t n, int decim)
    {
        if (decim <= 1) return std::vector<float>(x, x + n);
        const int half = 4 * decim;
        const double fc = 0.4 / decim;
        std::vector<double> h((size_t) (2 * half + 1));
        double sum = 0.0;
        for (int k = -half; k <= half; ++k)
        {
            const double t = 2.0 * fc * k;
            const double s = (k == 0) ? 1.0 : std::sin(kPi * t) / (kPi * t);
            const double w = 0.5 * (1.0 + std::cos(kPi * k / (half + 1)));
            h[(size_t) (k + half)] = 2.0 * fc * s * w;
            sum += h[(size_t) (k + half)];
        }
        for (auto& v : h) v /= sum;

        const std::int64_t m = n / decim;
        std::vector<float> y((size_t) m);
        for (std::int64_t j = 0; j < m; ++j)
        {
            const std::int64_t c = j * decim;
            double acc = 0.0;
            for (int k = -half; k <= half; ++k)
            {
                const std::int64_t i = c + k;
                if (i >= 0 && i < n) acc += h[(size_t) (k + half)] * x[i];
            }
            y[(size_t) j] = (float) acc;
        }
        return y;
    }

    float medianOf(std::vector<float> v)
    {
        if (v.empty()) return 0.0f;
        const size_t mid = v.size() / 2;
        std::nth_element(v.begin(), v.begin() + (std::ptrdiff_t) mid, v.end());
        return v[mid];
    }

    // 有声フレームの連続区間 [first, last] を列挙
    std::vector<std::pair<int, int>> voicedFrameRuns(const std::vector<Frame>& f)
    {
        std::vector<std::pair<int, int>> out;
        const int nf = (int) f.size();
        for (int i = 0; i < nf;)
        {
            if (!f[(size_t) i].voiced) { ++i; continue; }
            int j = i;
            while (j + 1 < nf && f[(size_t) (j + 1)].voiced) ++j;
            out.push_back({ i, j });
            i = j + 1;
        }
        return out;
    }

    void segmentNotes(Analysis& a)
    {
        auto& f = a.frames;
        for (auto& fr : f) fr.note = -1;
        a.notes.clear();

        for (auto [first, last] : voicedFrameRuns(f))
        {
            std::vector<std::pair<int, int>> spans;   // 音符のフレーム範囲
            int noteStart = first;
            double sum = 0.0; int cnt = 0;
            int pending = 0;
            for (int i = first; i <= last; ++i)
            {
                const float c = f[(size_t) i].cents;
                if (cnt > 0 && std::abs(c - (float) (sum / cnt)) > kNoteSplitCents)
                {
                    if (++pending >= kNoteSplitFrames)
                    {
                        const int splitAt = i - kNoteSplitFrames + 1;
                        spans.push_back({ noteStart, splitAt - 1 });
                        noteStart = splitAt;
                        sum = 0.0; cnt = 0;
                        for (int k = splitAt; k <= i; ++k) { sum += f[(size_t) k].cents; ++cnt; }
                        pending = 0;
                    }
                    continue;
                }
                // 分割候補だったフレームも、戻ってきたら今の音符に含める
                for (int k = i - pending; k <= i; ++k) { sum += f[(size_t) k].cents; ++cnt; }
                pending = 0;
            }
            spans.push_back({ noteStart, last });

            // 短すぎる音符 (音の移り変わり) は中心音程の近い隣へ併合する。短いものから順に
            auto centreOf = [&](std::pair<int, int> sp)
            {
                std::vector<float> cs;
                for (int k = sp.first; k <= sp.second; ++k) cs.push_back(f[(size_t) k].cents);
                return medianOf(cs);
            };
            while (spans.size() > 1)
            {
                size_t shortest = 0;
                for (size_t s = 1; s < spans.size(); ++s)
                    if (spans[s].second - spans[s].first < spans[shortest].second - spans[shortest].first)
                        shortest = s;
                if (spans[shortest].second - spans[shortest].first + 1 >= kMinNoteFrames) break;
                const float c = centreOf(spans[shortest]);
                bool toPrev = shortest > 0;
                if (shortest > 0 && shortest + 1 < spans.size())
                    toPrev = std::abs(centreOf(spans[shortest - 1]) - c) <= std::abs(centreOf(spans[shortest + 1]) - c);
                if (toPrev) spans[shortest - 1].second = spans[shortest].second;
                else        spans[shortest + 1].first  = spans[shortest].first;
                spans.erase(spans.begin() + (std::ptrdiff_t) shortest);
            }

            for (auto [s0, s1] : spans)
            {
                Note nt;
                nt.firstFrame = s0;
                nt.lastFrame  = s1;
                const double halfHop = 0.5 * a.hop / a.sampleRate;
                nt.startSec = std::max(0.0, f[(size_t) s0].timeSec - halfHop);
                nt.endSec   = f[(size_t) s1].timeSec + halfHop;
                std::vector<float> cs;
                for (int k = s0; k <= s1; ++k) cs.push_back(f[(size_t) k].cents);
                nt.centerCents = medianOf(cs);
                const int idx = (int) a.notes.size();
                for (int k = s0; k <= s1; ++k) f[(size_t) k].note = idx;
                a.notes.push_back(nt);
            }
        }
    }

    // 有声区間にピッチマーク (正のピーク) を 1 周期ごとに置く
    std::vector<std::int64_t> placeMarks(const Analysis& a, const std::vector<float>& lp,
                                         std::int64_t start, std::int64_t end)
    {
        std::vector<std::int64_t> marks;
        auto periodAt = [&](std::int64_t p)
        {
            const float hz = a.f0AtSample((double) p);
            return hz > 0.0f ? a.sampleRate / hz : a.sampleRate / 200.0;
        };
        auto peakIn = [&](std::int64_t lo, std::int64_t hi)
        {
            lo = std::max<std::int64_t>(lo, 0);
            hi = std::min<std::int64_t>(hi, a.numSamples - 1);
            std::int64_t best = lo;
            for (std::int64_t i = lo; i <= hi; ++i)
                if (lp[(size_t) i] > lp[(size_t) best]) best = i;
            return best;
        };

        const double p0 = periodAt(start);
        std::int64_t m = peakIn(start, start + (std::int64_t) p0);
        while (m < end)
        {
            marks.push_back(m);
            const double p = periodAt(m);
            const double expect = (double) m + p;
            if (expect >= (double) end) break;
            const std::int64_t lo = std::max<std::int64_t>(m + (std::int64_t) (0.5 * p),
                                                            (std::int64_t) (expect - 0.25 * p));
            const std::int64_t hi = (std::int64_t) (expect + 0.25 * p);
            const std::int64_t next = peakIn(lo, hi);
            if (next <= m) break;
            m = next;
        }
        return marks;
    }
}

float Analysis::f0AtSample(double samplePos) const
{
    if (frames.empty() || hop <= 0) return 0.0f;
    const double fi = samplePos / hop;
    const int i0 = std::clamp((int) std::floor(fi), 0, (int) frames.size() - 1);
    const int i1 = std::min(i0 + 1, (int) frames.size() - 1);
    const auto& a = frames[(size_t) i0];
    const auto& b = frames[(size_t) i1];
    if (a.voiced && b.voiced)
    {
        const double t = std::clamp(fi - i0, 0.0, 1.0);
        return (float) (a.f0Hz + (b.f0Hz - a.f0Hz) * t);
    }
    if (a.voiced) return a.f0Hz;
    if (b.voiced) return b.f0Hz;
    return 0.0f;
}

Analysis analyze(const float* mono, std::int64_t numSamples, double sampleRate, const ProgressFn& onProgress)
{
    Analysis a;
    a.sampleRate = sampleRate;
    a.numSamples = numSamples;
    a.hop = std::max(1, (int) std::lround(sampleRate * kHopSec));
    if (mono == nullptr || numSamples <= 0 || !(sampleRate > 0.0)) return a;

    const int decim = std::max(1, (int) std::lround(sampleRate / 12000.0));
    const double decSr = sampleRate / decim;
    const std::vector<float> xd = decimate(mono, numSamples, decim);
    const std::int64_t nd = (std::int64_t) xd.size();
    const int minLag = std::max(2, (int) std::floor(decSr / kMaxHz));
    const int maxLag = (int) std::ceil(decSr / kMinHz);
    const int win = maxLag;
    const double gate = std::pow(10.0, kGateDb / 20.0);

    const int numFrames = (int) (numSamples / a.hop) + 1;
    a.frames.resize((size_t) numFrames);
    std::vector<float> seg((size_t) (win + maxLag + 1));
    std::vector<float> cmndf((size_t) (maxLag + 1));

    for (int fi = 0; fi < numFrames; ++fi)
    {
        if (onProgress && (fi & 255) == 0 && !onProgress(0.9f * (float) fi / (float) numFrames))
            return Analysis{};

        Frame& fr = a.frames[(size_t) fi];
        const std::int64_t centre = (std::int64_t) fi * a.hop;
        fr.timeSec = (double) centre / sampleRate;

        const std::int64_t cd = centre / decim;
        const std::int64_t s0 = cd - (win + maxLag) / 2;
        double energy = 0.0;
        for (int k = 0; k < (int) seg.size(); ++k)
        {
            const std::int64_t i = s0 + k;
            seg[(size_t) k] = (i >= 0 && i < nd) ? xd[(size_t) i] : 0.0f;
            if (k < win) energy += (double) seg[(size_t) k] * seg[(size_t) k];
        }
        if (std::sqrt(energy / win) < gate) continue;

        double cum = 0.0;
        cmndf[0] = 1.0f;
        for (int tau = 1; tau <= maxLag; ++tau)
        {
            double s = 0.0;
            for (int i = 0; i < win; ++i)
            {
                const double d = (double) seg[(size_t) i] - (double) seg[(size_t) (i + tau)];
                s += d * d;
            }
            cum += s;
            cmndf[(size_t) tau] = cum > 0.0 ? (float) (s * tau / cum) : 1.0f;
        }
        int best = -1;
        for (int tau = minLag; tau <= maxLag; ++tau)
        {
            if (cmndf[(size_t) tau] < kYinThreshold)
            {
                while (tau + 1 <= maxLag && cmndf[(size_t) (tau + 1)] < cmndf[(size_t) tau]) ++tau;
                best = tau;
                break;
            }
        }
        if (best < 0)
        {
            float bv = 1.0e9f;
            for (int tau = minLag; tau <= maxLag; ++tau)
                if (cmndf[(size_t) tau] < bv) { bv = cmndf[(size_t) tau]; best = tau; }
        }
        fr.periodicity = cmndf[(size_t) best];
        if (fr.periodicity > kVoicedMaxCmndf) continue;

        double tauF = best;
        if (best > minLag && best < maxLag)
        {
            const double p = cmndf[(size_t) (best - 1)], q = cmndf[(size_t) best], r = cmndf[(size_t) (best + 1)];
            const double den = p - 2.0 * q + r;
            if (std::abs(den) > 1.0e-12) tauF += std::clamp(0.5 * (p - r) / den, -0.5, 0.5);
        }
        const double hz = decSr / tauF;
        if (!std::isfinite(hz) || hz < kMinHz * 0.9 || hz > kMaxHz * 1.1) continue;
        fr.voiced = true;
        fr.f0Hz = (float) hz;
        fr.cents = hzToCents(hz);
    }

    auto& f = a.frames;
    // 1 フレームだけの無声の穴は前後から補間して埋める
    for (int i = 1; i + 1 < numFrames; ++i)
        if (!f[(size_t) i].voiced && f[(size_t) (i - 1)].voiced && f[(size_t) (i + 1)].voiced)
        {
            f[(size_t) i].voiced = true;
            f[(size_t) i].cents = 0.5f * (f[(size_t) (i - 1)].cents + f[(size_t) (i + 1)].cents);
            f[(size_t) i].f0Hz  = 0.5f * (f[(size_t) (i - 1)].f0Hz + f[(size_t) (i + 1)].f0Hz);
        }
    // 中央値フィルタ (5 フレーム・同じ有声区間内) でオクターブ飛び等の外れ値を除く
    {
        std::vector<float> filtered((size_t) numFrames, 0.0f);
        for (auto [first, last] : voicedFrameRuns(f))
            for (int i = first; i <= last; ++i)
            {
                std::vector<float> w;
                for (int k = std::max(first, i - 2); k <= std::min(last, i + 2); ++k)
                    w.push_back(f[(size_t) k].cents);
                filtered[(size_t) i] = medianOf(w);
            }
        for (int i = 0; i < numFrames; ++i)
            if (f[(size_t) i].voiced)
            {
                f[(size_t) i].cents = filtered[(size_t) i];
                f[(size_t) i].f0Hz = (float) (440.0 * std::pow(2.0, (filtered[(size_t) i] - 6900.0) / 1200.0));
            }
    }
    // 短すぎる有声区間は捨てる
    for (auto [first, last] : voicedFrameRuns(f))
        if (last - first + 1 < kMinRunFrames)
            for (int i = first; i <= last; ++i) { f[(size_t) i].voiced = false; f[(size_t) i].f0Hz = 0; f[(size_t) i].cents = 0; }

    segmentNotes(a);

    const std::vector<float> lp = zeroPhaseLowpass(mono, numSamples, sampleRate, 1200.0);
    for (auto [first, last] : voicedFrameRuns(f))
    {
        VoicedRun run;
        run.start = std::max<std::int64_t>(0, (std::int64_t) first * a.hop - a.hop / 2);
        run.end   = std::min<std::int64_t>(numSamples, (std::int64_t) last * a.hop + a.hop / 2 + 1);
        run.marks = placeMarks(a, lp, run.start, run.end);
        if (run.marks.size() >= 2) a.runs.push_back(std::move(run));
    }
    if (onProgress) onProgress(1.0f);
    return a;
}

std::vector<float> targetDeltaCents(const Analysis& a, const std::vector<NoteEdit>& edits)
{
    const int nf = (int) a.frames.size();
    std::vector<float> raw((size_t) nf, 0.0f);
    for (int i = 0; i < nf; ++i)
    {
        const auto& fr = a.frames[(size_t) i];
        if (!fr.voiced || fr.note < 0 || fr.note >= (int) edits.size()) continue;
        const auto& e = edits[(size_t) fr.note];
        const float centre = a.notes[(size_t) fr.note].centerCents;
        raw[(size_t) i] = e.shiftCents + (centre - fr.cents) * std::clamp(e.flatten, 0.0f, 1.0f);
    }
    // 音符の境界で段差にならないよう、同じ有声区間の中で ±2 フレームの三角平滑
    std::vector<float> out((size_t) nf, 0.0f);
    for (auto [first, last] : voicedFrameRuns(a.frames))
        for (int i = first; i <= last; ++i)
        {
            double acc = 0.0, wsum = 0.0;
            for (int k = -2; k <= 2; ++k)
            {
                const int j = i + k;
                if (j < first || j > last) continue;
                const double w = 3.0 - std::abs(k);
                acc += w * raw[(size_t) j];
                wsum += w;
            }
            out[(size_t) i] = (float) (acc / wsum);
        }
    return out;
}

void render(const float* const* in, float* const* out, int numChannels, const Analysis& a,
            const std::vector<NoteEdit>& edits)
{
    const std::int64_t n = a.numSamples;
    for (int ch = 0; ch < numChannels; ++ch)
        if (out[ch] != in[ch]) std::copy(in[ch], in[ch] + n, out[ch]);
    if (a.frames.empty() || a.runs.empty()) return;

    const std::vector<float> delta = targetDeltaCents(a, edits);
    const int nf = (int) delta.size();
    auto deltaAt = [&](double samplePos)
    {
        const double fi = samplePos / a.hop;
        const int i0 = std::clamp((int) std::floor(fi), 0, nf - 1);
        const int i1 = std::min(i0 + 1, nf - 1);
        const double t = std::clamp(fi - i0, 0.0, 1.0);
        return delta[(size_t) i0] + (delta[(size_t) i1] - delta[(size_t) i0]) * (float) t;
    };
    const double fadeStep = 1.0 / std::max(1.0, a.sampleRate * kBlendFadeSec);

    for (const auto& run : a.runs)
    {
        const std::int64_t L = run.end - run.start;
        const auto& m = run.marks;
        const int K = (int) m.size();

        // 編集の効いているフレーム (±3 フレーム広げる) だけを合成音へ差し替える
        std::vector<float> active((size_t) L, 0.0f);
        bool any = false;
        for (std::int64_t i = 0; i < L; ++i)
        {
            const std::int64_t p = run.start + i;
            const int f0 = std::max(0, (int) (p / a.hop) - 3), f1 = std::min(nf - 1, (int) (p / a.hop) + 3);
            for (int k = f0; k <= f1; ++k)
                if (std::abs(delta[(size_t) k]) > 0.5f) { active[(size_t) i] = 1.0f; any = true; break; }
        }
        if (!any) continue;
        // 立ち上がり/立ち下がりを 5ms のランプに (区間の端は 0 から始まる)
        for (std::int64_t i = 0; i < L; ++i)
            active[(size_t) i] = (float) std::min<double>(active[(size_t) i], (i == 0 ? 0.0 : active[(size_t) (i - 1)]) + fadeStep);
        for (std::int64_t i = L - 1; i >= 0; --i)
            active[(size_t) i] = (float) std::min<double>(active[(size_t) i], (i == L - 1 ? 0.0 : active[(size_t) (i + 1)]) + fadeStep);

        std::vector<std::vector<double>> y((size_t) numChannels, std::vector<double>((size_t) L, 0.0));
        std::vector<double> wsum((size_t) L, 0.0);

        double ts = (double) m[0];
        while (ts < (double) run.end)
        {
            const std::int64_t c = (std::int64_t) std::llround(ts);
            const int k = (int) (std::lower_bound(m.begin(), m.end(), c) - m.begin());
            int kk = std::clamp(k, 0, K - 1);
            if (kk > 0 && (c - m[(size_t) (kk - 1)]) < (m[(size_t) kk] - c)) --kk;

            const std::int64_t pl = kk > 0     ? m[(size_t) kk] - m[(size_t) (kk - 1)] : m[1] - m[0];
            const std::int64_t pr = kk < K - 1 ? m[(size_t) (kk + 1)] - m[(size_t) kk] : pl;
            for (std::int64_t j = -pl; j <= pr; ++j)
            {
                const std::int64_t src = m[(size_t) kk] + j;
                const std::int64_t dst = c + j - run.start;
                if (src < 0 || src >= n || dst < 0 || dst >= L) continue;
                const double w = j < 0 ? 0.5 * (1.0 + std::cos(kPi * (double) j / (double) pl))
                                       : 0.5 * (1.0 + std::cos(kPi * (double) j / (double) pr));
                for (int ch = 0; ch < numChannels; ++ch)
                    y[(size_t) ch][(size_t) dst] += w * in[ch][src];
                wsum[(size_t) dst] += w;
            }
            const double ratio = std::pow(2.0, deltaAt(ts) / 1200.0);
            ts += (double) pr / std::clamp(ratio, 0.25, 4.0);
        }

        for (std::int64_t i = 0; i < L; ++i)
        {
            const double alpha = active[(size_t) i] * std::min(1.0, wsum[(size_t) i] / 0.5);
            if (alpha <= 0.0) continue;
            const std::int64_t p = run.start + i;
            for (int ch = 0; ch < numChannels; ++ch)
            {
                const double syn = y[(size_t) ch][(size_t) i] / std::max(wsum[(size_t) i], 1.0e-9);
                out[ch][p] = (float) (in[ch][p] * (1.0 - alpha) + syn * alpha);
            }
        }
    }
}
}
