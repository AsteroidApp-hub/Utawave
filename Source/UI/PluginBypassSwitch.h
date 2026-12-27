#pragma once

#include <JuceHeader.h>
#include "../AppColours.h"

// INS チップ左のワンクリック・バイパススイッチ (LED ランプ)。
// プラグイン名と同じ背景の左端に配置する。
// オン = 明るく点灯 / バイパス中 = 消灯 (dim)。クリックで onClick が発火する
// (トグルの実処理は所有側が onPluginBypassRequest 経由の Undo 対応パスで行う)。
// TrackHeaderView / MasterPanel で共用。
class PluginBypassSwitch : public juce::Button
{
public:
    PluginBypassSwitch() : juce::Button({}) { setWantsKeyboardFocus(false); }

    void setBypassed(bool b) { bypassed = b; repaint(); }

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override
    {
        const auto base = findColour(juce::TextButton::buttonColourId);
        g.fillAll(down ? base.darker() : highlighted ? base.brighter(0.12f) : base);
        const auto r = getLocalBounds().toFloat();

        // LED ランプ: 点灯 = オン / 消灯 (輪郭のみ) = バイパス中。
        // 特定 DAW の電源記号と被らない汎用のインジケータ表現にする (商標方針)。
        // 作業の邪魔にならないよう控えめに: グロー無し・小さめ・淡い色 (要望 2026-08)
        const auto c    = r.getCentre();
        const float rad = juce::jmin(r.getWidth(), r.getHeight()) * 0.16f;
        if (!bypassed)
        {
            g.setColour(juce::Colour(0xffaec8de).withAlpha(0.85f));
            g.fillEllipse(c.x - rad, c.y - rad, rad * 2.0f, rad * 2.0f);
        }
        else
        {
            g.setColour(AppColours::textDim.withAlpha(0.4f));
            g.drawEllipse(c.x - rad, c.y - rad, rad * 2.0f, rad * 2.0f, 1.1f);
        }
    }

private:
    bool bypassed { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginBypassSwitch)
};
