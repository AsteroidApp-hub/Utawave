// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "EffectEditor.h"
#include "../Localisation.h"
#include "../Audio/builtin/BuiltInReverb.h"

using namespace EffectGraph;

// リバーブの画面: 響きが消えていく様子のグラフ (高い音は早く消えるので、細い線で別に描く)。右に出力のメーター。
class BuiltInReverbEditor : public EffectEditor
{
public:
    explicit BuiltInReverbEditor(BuiltInReverb& r)
        : EffectEditor(r, { BuiltInReverb::MixPct, BuiltInReverb::Size, BuiltInReverb::Damping, BuiltInReverb::Width }, 220, 560),
          rev(r) {}

private:
    static constexpr Axis kLevels { -60.0f, 0.0f };

    BuiltInReverb& rev;
    Needle out;

    void onTick() override { out.follow(rev.getOutputDb(), 0.2f); }

    void paintGraph(juce::Graphics& g, Area area) override
    {
        const auto p = plotArea(area);
        const float mix     = juce::jlimit(0.0f, 1.0f, rev.getP(BuiltInReverb::MixPct) * 0.01f);
        const float damping = juce::jlimit(0.0f, 1.0f, rev.getP(BuiltInReverb::Damping));
        const float seconds = juce::jmap(juce::jlimit(0.0f, 1.0f, rev.getP(BuiltInReverb::Size)), 0.25f, 5.0f);   // -60 dB まで下がる時間
        const float shown   = juce::jlimit(0.5f, 6.0f, seconds * 1.2f);                                           // 横幅いっぱいの秒数

        drawLevelScale(g, kLevels, p, area.getX() + 2.0f, 24.0f, -60, 0, 12, 0.20f);
        const float step = shown <= 1.0f ? 0.2f : shown <= 3.0f ? 0.5f : 1.0f;
        for (float t = 0.0f; t <= shown + 1.0e-3f; t += step)
            drawVerticalMark(g, p.getX() + (t / shown) * p.getWidth(), p, (int) p.getBottom() + 1,
                             juce::String(t, t < 1.0f || step < 1.0f ? 1 : 0) + "s", 0.20f);

        // 響きの量 (ミックス) の高さから、まっすぐ下がる
        const float start = 20.0f * std::log10(juce::jmax(mix, 0.001f));
        const auto decay = [&](float fallSeconds)
        {
            FilledLine line(p);
            const int w = (int) p.getWidth();
            for (int px = 0; px <= w; ++px)
            {
                const float t = (float) px / juce::jmax(1, w) * shown;
                line.add(p.getX() + (float) px, kLevels.toY(p, start - 60.0f * (t / juce::jmax(0.05f, fallSeconds))));
            }
            return line;
        };
        auto main = decay(seconds);
        main.fill(g, AppColours::fxBlue, 0.55f, 0.08f);
        decay(seconds * (1.0f - damping * 0.7f)).stroke(g, juce::Colours::white.withAlpha(0.30f), 1.2f);
        main.stroke(g, AppColours::fxCyan, 2.0f);

        g.setColour(AppColours::textDim);
        g.setFont(11.0f);
        g.drawText(tr(u8"残響") + " " + juce::String(seconds, 1) + "s",
                   (int) p.getRight() - 84, (int) p.getY() + 4, 80, 14, juce::Justification::right);

        drawLevelBar(g, sideBar(area, 20.0f), out.value, kLevels, AppColours::fxCyan, "OUT");
    }
};

juce::AudioProcessorEditor* BuiltInReverb::createEditor() { return new BuiltInReverbEditor(*this); }
