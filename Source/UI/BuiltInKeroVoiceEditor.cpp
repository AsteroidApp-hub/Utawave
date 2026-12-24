// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "EffectEditor.h"
#include "../Audio/builtin/BuiltInKeroVoice.h"

// ケロケロボイスの画面: 音程の流れるグラフ (灰 = 歌った音程、水色 = そろえた後)。右に今の音名。
// 音階とキーは出さない (常に半音階)。音楽の用語が初心者に分かりにくいため。値としては残してある。
class BuiltInKeroVoiceEditor : public EffectEditor
{
public:
    explicit BuiltInKeroVoiceEditor(BuiltInKeroVoice& k)
        : EffectEditor(k, { BuiltInKeroVoice::Speed, BuiltInKeroVoice::Amount, BuiltInKeroVoice::Transpose,
                            BuiltInKeroVoice::Sens, BuiltInKeroVoice::Mix }, 236, 640),
          kero(k)
    {
        histIn.fill(-1.0f);
        histOut.fill(-1.0f);
    }

private:
    static constexpr int   kHist = 220;
    static constexpr float kNoteW = 88.0f;

    BuiltInKeroVoice& kero;
    std::array<float, (size_t) kHist> histIn, histOut;   // 音程 (声が無ければ負)
    int   histPos { 0 };
    float viewCenter { 60.0f };

    static juce::String noteNameFor(float midi)
    {
        const int m = juce::roundToInt(midi);
        int pc = m % 12; if (pc < 0) pc += 12;
        return juce::String(BuiltInKeroVoice::keyLabel(pc)) + juce::String(m / 12 - 1);
    }

    void onTick() override
    {
        histIn [(size_t) histPos] = kero.getUiInputMidi();
        histOut[(size_t) histPos] = kero.getUiTargetMidi();
        histPos = (histPos + 1) % kHist;
        const float out = kero.getUiTargetMidi();
        if (out >= 0.0f) viewCenter += (out - viewCenter) * 0.10f;
    }

    void paintGraph(juce::Graphics& g, Area area) override
    {
        const juce::Colour cyan { AppColours::fxCyan };

        auto noteCol = area.removeFromRight(kNoteW);
        auto trace = area.reduced(8.0f, 6.0f);

        const float semiSpan = 8.0f;   // 表示レンジ ±8 半音
        const float pxPerSemi = trace.getHeight() / (semiSpan * 2.0f);
        auto yFor = [&] (float midi) { return trace.getCentreY() - (midi - viewCenter) * pxPerSemi; };

        // ── 半音グリッド (C はラベル + 強調) ──
        g.setFont(10.0f);
        for (int m = (int) std::ceil(viewCenter - semiSpan); m <= (int) std::floor(viewCenter + semiSpan); ++m)
        {
            int pc = m % 12; if (pc < 0) pc += 12;
            const float y = yFor((float) m);
            g.setColour(AppColours::rulerLine.withAlpha(pc == 0 ? 0.45f : 0.16f));
            g.drawHorizontalLine((int) y, trace.getX(), trace.getRight());
            if (pc == 0)
            {
                g.setColour(AppColours::textDim);
                g.drawText(noteNameFor((float) m), (int) trace.getX() + 2, (int) y - 12, 34, 11,
                           juce::Justification::left);
            }
        }

        // ── トレース (古い → 新しい を左 → 右へ) ──
        const float dx = trace.getWidth() / (float) (kHist - 1);
        auto drawTrace = [&] (const auto& hist, juce::Colour col, float thickness)
        {
            juce::Path p;
            bool pen = false;
            for (int j = 0; j < kHist; ++j)
            {
                const float v = hist[(size_t) ((histPos + j) % kHist)];
                if (v < 0.0f) { pen = false; continue; }
                const float x = trace.getX() + dx * (float) j;
                const float y = juce::jlimit(trace.getY(), trace.getBottom(), yFor(v));
                if (! pen) { p.startNewSubPath(x, y); pen = true; }
                else         p.lineTo(x, y);
            }
            g.setColour(col);
            g.strokePath(p, juce::PathStrokeType(thickness, juce::PathStrokeType::curved,
                                                 juce::PathStrokeType::rounded));
        };
        drawTrace(histIn, juce::Colours::white.withAlpha(0.35f), 1.2f);
        // 出力はネオン風に 2 度描き (グロー + 本線)
        drawTrace(histOut, cyan.withAlpha(0.22f), 5.0f);
        drawTrace(histOut, cyan, 2.2f);

        // ── 現在のターゲットノート (右端・大きく) ──
        const float outMidi = kero.getUiTargetMidi();
        const float inHz    = kero.getUiInputHz();
        auto nc = juce::Rectangle<float>(noteCol.getX(), trace.getY(), noteCol.getWidth() - 6.0f, trace.getHeight());
        if (outMidi >= 0.0f)
        {
            g.setColour(cyan.withAlpha(0.14f));
            g.fillRoundedRectangle(nc.getX(), nc.getCentreY() - 26.0f, nc.getWidth(), 52.0f, 6.0f);
            g.setColour(cyan);
            g.setFont(juce::FontOptions(26.0f, juce::Font::bold));
            g.drawText(noteNameFor(outMidi), nc.toNearestInt().withHeight((int) nc.getHeight() - 20),
                       juce::Justification::centred);
            g.setColour(AppColours::textDim);
            g.setFont(11.0f);
            g.drawText(juce::String((int) std::lround(inHz)) + " Hz",
                       (int) nc.getX(), (int) (nc.getCentreY() + 28.0f), (int) nc.getWidth(), 14,
                       juce::Justification::centred);
        }
        else
        {
            g.setColour(AppColours::textDim.withAlpha(0.6f));
            g.setFont(juce::FontOptions(22.0f, juce::Font::bold));
            g.drawText("--", nc.toNearestInt(), juce::Justification::centred);
        }
    }
};

juce::AudioProcessorEditor* BuiltInKeroVoice::createEditor() { return new BuiltInKeroVoiceEditor(*this); }
