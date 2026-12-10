// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 波形の描画用画像のメモリ上限 (WaveformImageBudget::chooseEvictions) のテスト。

#include <JuceHeader.h>
#include "../Source/UI/WaveformImageBudget.h"

namespace
{
using WaveformImageBudget::Entry;
using WaveformImageBudget::chooseEvictions;

class WaveformImageBudgetTests : public juce::UnitTest
{
public:
    WaveformImageBudgetTests() : juce::UnitTest("WaveformImageBudget (waveform image memory cap)") {}

    void runTest() override
    {
        constexpr std::size_t MB = 1024 * 1024;

        beginTest("under the budget nothing is released");
        {
            std::vector<Entry> e { { 100, 10 * MB }, { 200, 20 * MB } };
            expect(chooseEvictions(e, 64 * MB, 10000).empty(), "30 MB of 64 MB -> keep all");
        }

        beginTest("over the budget: oldest first, down to 75% of the budget");
        {
            // 合計 100MB / 上限 64MB → 48MB 以下まで減らす。古い順に 30(t=100)+20(t=200) を捨てて 50 → まだ超 →
            // 次の 10(t=300) も捨てて 40MB
            std::vector<Entry> e { { 300, 10 * MB }, { 100, 30 * MB }, { 5000, 40 * MB }, { 200, 20 * MB } };
            auto out = chooseEvictions(e, 64 * MB, 10000);
            expectEquals((int) out.size(), 3, "three released");
            if (out.size() == 3)
            {
                expectEquals((int) out[0], 1, "oldest (t=100) first");
                expectEquals((int) out[1], 3, "then t=200");
                expectEquals((int) out[2], 0, "then t=300");
            }
        }

        beginTest("images drawn within the last second are never released");
        {
            // 全部 1 秒以内に描いた (= 画面に見えている) なら上限を超えていても捨てない
            std::vector<Entry> e { { 9500, 50 * MB }, { 9800, 50 * MB } };
            expect(chooseEvictions(e, 64 * MB, 10000).empty(), "visible images are protected");
            // 古いものだけ捨て、最近のものは残す (目標まで減らせなくても止まる)
            std::vector<Entry> e2 { { 1000, 30 * MB }, { 9900, 60 * MB } };
            auto out = chooseEvictions(e2, 64 * MB, 10000);
            expect(out.size() == 1 && out[0] == 0, "only the old one is released");
        }

        beginTest("empty entries are ignored and the millisecond counter may wrap");
        {
            std::vector<Entry> e { { 0, 0 }, { 0xFFFFFF00u, 80 * MB } };   // 画像なし + 折り返し直前に描いたもの
            auto out = chooseEvictions(e, 64 * MB, 0x00001000u);            // 折り返し後 4352ms
            expect(out.size() == 1 && out[0] == 1, "old image across the counter wrap is released");
        }
    }
};

static WaveformImageBudgetTests waveformImageBudgetTests;
}
