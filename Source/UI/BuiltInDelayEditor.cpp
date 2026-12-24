// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "EffectEditor.h"
#include "../Audio/builtin/BuiltInDelay.h"

using namespace EffectGraph;

// ディレイの画面: 中央に、だんだん小さくなる繰り返しの音を並べる (ピンポンの時は左 = 上、右 = 下)。
// 曲のテンポに合わせる時 (SYNC) は音符の長さのボタン、合わせない時は時間のつまみで決める。右に出力のメーター。
class BuiltInDelayEditor : public EffectEditor
{
public:
    explicit BuiltInDelayEditor(BuiltInDelay& d)
        : EffectEditor(d, { BuiltInDelay::TimeMs, BuiltInDelay::Feedback, BuiltInDelay::Tone, BuiltInDelay::Mix }, "Delay", 190),
          dly(d)
    {
        knobForParam(BuiltInDelay::TimeMs)->textFromValueFunction = [this](double manual)
        {
            return isOn(BuiltInDelay::Sync) ? juce::String(dly.getDelaySeconds() * 1000.0f, 1)
                                            : juce::String(manual, 1);
        };
        addToggle(syncBtn, "SYNC",      BuiltInDelay::Sync);
        addToggle(pingBtn, "PING-PONG", BuiltInDelay::PingPong);
        for (int i = 0; i < BuiltInDelay::numDivisions(); ++i)
        {
            auto* b = divBtns.add(new juce::TextButton());
            styleToggle(*b, BuiltInDelay::divisionLabel(i), ember, muted, juce::Colours::black);
            b->onClick = [this, i] { setValue(BuiltInDelay::Division, (float) i); refreshControls(); };
            addAndMakeVisible(b);
        }
        refreshControls();
        resized();   // 土台を作る時の resized() では、ここの部品はまだ置かれない
    }

private:
    static constexpr float kMeterW   = 44.0f;
    static constexpr float kButtonsH = 40.0f;
    static constexpr Axis  kLevels { -48.0f, 6.0f };

    BuiltInDelay& dly;
    juce::TextButton syncBtn, pingBtn;
    juce::OwnedArray<juce::TextButton> divBtns;
    Needle out;

    bool isOn(int param) const { return dly.getP(param) > 0.5f; }
    int  division() const      { return juce::jlimit(0, BuiltInDelay::numDivisions() - 1, juce::roundToInt(dly.getP(BuiltInDelay::Division))); }

    void refreshControls() override
    {
        const bool sync = isOn(BuiltInDelay::Sync);
        syncBtn.setToggleState(sync, juce::dontSendNotification);
        pingBtn.setToggleState(isOn(BuiltInDelay::PingPong), juce::dontSendNotification);
        auto* time = knobForParam(BuiltInDelay::TimeMs);
        const bool modeChanged = time->isEnabled() == sync;
        time->setEnabled(! sync);
        if (modeChanged || sync) time->updateText();
        for (int i = 0; i < divBtns.size(); ++i)
        {
            divBtns[i]->setVisible(sync);
            divBtns[i]->setToggleState(i == division(), juce::dontSendNotification);
        }
    }

    void onTick() override { out.follow(dly.getOutputDb()); }

    void layoutOverlay(juce::Rectangle<int> g) override
    {
        const int x = g.getX() + 8, y = g.getY() + 6;
        syncBtn.setBounds(g.getRight() - 180, 16, 70, 30);
        pingBtn.setBounds(g.getRight() - 104, 16, 104, 30);
        for (int i = 0; i < divBtns.size(); ++i) divBtns[i]->setBounds(x + i * 53, y + 3, 49, 25);
    }

    void paintGraph(juce::Graphics& g, Area area) override
    {
        const juce::String note = isOn(BuiltInDelay::Sync) ? juce::String(BuiltInDelay::divisionLabel(division())) + "  ·  " : juce::String();
        g.setColour(ember);
        g.setFont(juce::FontOptions(15.0f, juce::Font::bold));
        g.drawText(note + juce::String(dly.getDelaySeconds() * 1000.0, 0) + " ms",
                   (int) (area.getRight() - kMeterW - 190), (int) (area.getY() + 8), 184, 18, juce::Justification::right);

        const auto meter  = area.removeFromRight(kMeterW);
        const auto echoes = area.withTrimmedTop(kButtonsH).reduced(8.0f, 6.0f);
        drawLevelBar(g, { meter.getCentreX() - 11.0f, echoes.getY(), 22.0f, echoes.getHeight() - 20.0f }, out.value, kLevels, mint, "OUT");
        drawEchoes(g, echoes);
    }

    void drawEchoes(juce::Graphics& g, Area r) const
    {
        const bool  pingPong = isOn(BuiltInDelay::PingPong);
        const float feedback = juce::jlimit(0.0f, 0.95f, dly.getP(BuiltInDelay::Feedback) * 0.01f);
        const float mix      = juce::jlimit(0.0f, 1.0f, dly.getP(BuiltInDelay::Mix) * 0.01f);
        const float delay    = juce::jmax(0.01f, dly.getDelaySeconds());
        const float shown    = juce::jmax(0.05f, delay * 5.5f);   // 横幅いっぱいの秒数
        const float cy = r.getCentreY(), half = r.getHeight() * 0.5f - 4.0f;

        g.setColour(AppColours::rulerLine.withAlpha(0.30f));
        g.drawHorizontalLine((int) cy, r.getX(), r.getRight());

        // 元の音 (白)
        g.setColour(juce::Colours::white.withAlpha(0.85f));
        g.fillRect(r.getX() - 1.5f, cy - half, 3.0f, half * 2.0f);
        g.setColour(juce::Colours::white.withAlpha(0.5f));
        g.fillEllipse(r.getX() - 3.0f, cy - half - 3.0f, 6.0f, 6.0f);

        for (int k = 1; k < 64; ++k)
        {
            const float amp = mix * std::pow(feedback, (float) (k - 1));
            const float x = r.getX() + ((float) k * delay / shown) * r.getWidth();
            if (amp < 0.012f || x > r.getRight()) break;

            const float h = juce::jlimit(2.0f, half, amp * half * 2.2f);
            const float glow = juce::jlimit(0.6f, 1.0f, amp * 4.0f);
            const auto drawEcho = [&](float top, float bottom, float tip)
            {
                const auto colour = tip < cy ? ember : mint;
                for (int j = 1; j <= 12; ++j)
                {
                    const float offset = (float) j * 2.5f;
                    const float tail = std::exp(-offset / 10.0f);
                    g.setColour(colour.withAlpha(glow * (0.4f + 0.5f * tail)));
                    g.drawVerticalLine((int) (x + offset), cy + (top - cy) * tail, cy + (bottom - cy) * tail);
                }
                g.setColour(colour.withAlpha(0.18f * glow));
                g.fillRect(x - 3.0f, top, 6.0f, bottom - top);
                g.setColour(colour.withAlpha(0.9f * glow));
                g.fillRect(x - 1.3f, top, 2.6f, bottom - top);
                g.setColour(colour.withAlpha(glow));
                g.fillEllipse(x - 3.0f, tip - 3.0f, 6.0f, 6.0f);
            };
            const bool left = k % 2 == 1;   // ピンポンは左 (上) から交互。ふつうは両方
            if (! pingPong || left)   drawEcho(cy - h, cy, cy - h);
            if (! pingPong || ! left) drawEcho(cy, cy + h, cy + h);
        }
    }
};

juce::AudioProcessorEditor* BuiltInDelay::createEditor() { return new BuiltInDelayEditor(*this); }
