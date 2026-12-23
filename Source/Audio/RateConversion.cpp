// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "RateConversion.h"
#include "CDSPResampler.h"  // r8brain (header-only)

bool RateConversion::run(juce::int64 length, const Read& read, const Write& write) const
{
    constexpr int block = 4096;
    std::vector<std::unique_ptr<r8b::CDSPResampler24>> converters;
    for (int ch = 0; ch < channels; ++ch)
        converters.push_back(std::make_unique<r8b::CDSPResampler24>(fromRate, toRate, block));

    juce::AudioBuffer<float> in(channels, block), out;
    std::vector<double>      samples((size_t) block);
    const auto total = convertedLength(length);
    for (juce::int64 position = 0, written = 0; written < total; position += block)
    {
        // 終わりの後は 0 を送って、変換器の中に残っている分を取り出す
        const int available = (int) juce::jlimit((juce::int64) 0, (juce::int64) block, length - position);
        const int feed      = available > 0 ? available : block;
        in.clear();
        if (available > 0) read(in, position, available);

        int made = 0;
        for (int ch = 0; ch < channels; ++ch)
        {
            std::copy_n(in.getReadPointer(ch), feed, samples.begin());
            double* result = nullptr;
            const int count = converters[(size_t) ch]->process(samples.data(), feed, result);
            if (ch == 0)   // できる数はどのチャンネルも同じ
            {
                made = (int) juce::jmin((juce::int64) count, total - written);
                out.setSize(channels, juce::jmax(0, made), false, false, true);
            }
            for (int i = 0; i < made; ++i) out.setSample(ch, i, (float) result[i]);
        }
        if (made <= 0 && available <= 0) break;   // もう出てこない
        if (made > 0 && ! write(out)) return false;
        written += juce::jmax(0, made);
    }
    return true;
}
