#pragma once

// 波形の描画用画像 (クリップごとのキャッシュ) のメモリ上限 (JUCE 非依存・純関数)。
// 画面外に出たクリップの画像も残り続けるため、トラックの多いプロジェクトを縦横にスクロールすると
// 数百 MB〜GB 単位まで溜まりうる (UtawaveBench で計測)。合計が上限を超えたら、しばらく描いていない
// ものから捨てる。捨てた画像は次に表示されたとき作り直される (1 クリップ数 ms)。

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace WaveformImageBudget
{
    struct Entry
    {
        std::uint32_t lastDrawnMs = 0;   // 最後に描いた時刻 (ms・単調増加のカウンタ)
        std::size_t   bytes       = 0;   // 持っている画像のバイト数
    };

    // 捨てる entries の添字を返す。合計が budget 以下なら何も捨てない。超えていたら、描いたのが古い
    // 順に keepFraction × budget まで減らす (毎回ぎりぎりで捨て直さないよう少し余裕を持たせる)。
    // 直近 protectMs 以内に描いたもの (= 画面に見えているもの) は捨てない
    inline std::vector<std::size_t> chooseEvictions(const std::vector<Entry>& entries, std::size_t budget,
                                                    std::uint32_t nowMs, std::uint32_t protectMs = 1000,
                                                    double keepFraction = 0.75)
    {
        std::size_t total = 0;
        for (const auto& e : entries) total += e.bytes;
        std::vector<std::size_t> out;
        if (total <= budget) return out;

        std::vector<std::size_t> order;
        for (std::size_t i = 0; i < entries.size(); ++i)
            if (entries[i].bytes > 0) order.push_back(i);
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b)
                  { return entries[a].lastDrawnMs < entries[b].lastDrawnMs; });

        const auto target = (std::size_t) ((double) budget * keepFraction);
        for (auto i : order)
        {
            if (total <= target) break;
            if (nowMs - entries[i].lastDrawnMs < protectMs) break;   // ここから先は最近描いたもの
            out.push_back(i);
            total -= entries[i].bytes;
        }
        return out;
    }
}
