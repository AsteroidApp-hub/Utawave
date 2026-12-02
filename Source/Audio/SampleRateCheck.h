#pragma once
#include <cmath>
#include <map>
#include <vector>

// プロジェクト内の音声ファイルのサンプリングレートとオーディオ機器のレートの照合 (純関数)。
// 再生/書き出しは音声ファイルを機器のレートでそのまま読むため、レートが違うと音程が変わり、
// ブロックごとに不連続 (バリバリ音) が出る。読み込み時の機器レート選択と警告の判定に使う。
namespace SampleRateCheck
{
    inline bool differs(double a, double b) { return std::abs(a - b) >= 0.5; }

    // clipRates: クリップ 1 つにつき、そのファイルのレート (<= 0 は不明/欠損として無視)。
    // 最も多くのクリップが使っているレートを返す (同数なら高い方 = 情報を捨てない側)。無ければ 0
    inline double dominantRate(const std::vector<double>& clipRates)
    {
        std::map<long long, int> counts;
        for (double r : clipRates)
            if (r > 0.0) ++counts[std::llround(r)];
        long long best = 0;
        int bestN = 0;
        for (auto& [rate, n] : counts)
            if (n >= bestN) { best = rate; bestN = n; }   // map は昇順なので同数は高い方が残る
        return (double) best;
    }

    // 機器のレートと異なるレートの一覧 (重複なし・昇順)
    inline std::vector<double> mismatchedRates(const std::vector<double>& clipRates, double deviceSr)
    {
        std::map<long long, bool> seen;
        for (double r : clipRates)
            if (r > 0.0 && differs(r, deviceSr)) seen[std::llround(r)] = true;
        std::vector<double> out;
        for (auto& kv : seen) out.push_back((double) kv.first);
        return out;
    }
}
