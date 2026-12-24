// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <functional>

class MusicEditor;
struct AppSettings;

/** メトロノームの設定画面 (音量・パン・音色・アクセント) */
class MetronomeDialog
{
public:
    struct Click { float volume, pan; int sound; bool accent; };   // volume は音の倍率
    std::function<void(float)> onVolume, onPan;
    std::function<void(int)>   onSound;
    std::function<void(bool)>  onAccent;

    void open(const Click&);
    void show(const Click&);   // 開いていれば、値を合わせる (CLICK トラックのフェーダーを動かした時など)

private:
    juce::Component::SafePointer<juce::Component> shown;
};

// ルーラーのテンポと拍子の行から開く設定画面
namespace TempoDialogs
{
    void openBpm(MusicEditor&, const AppSettings&, double atSeconds);
    void openMeter(MusicEditor&, const AppSettings&, int bar);   // bar は 1 から
}
