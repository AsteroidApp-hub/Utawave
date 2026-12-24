// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <functional>

class AudioClip;
class TrackManager;

/** 波形の絵は裏のスレッドで少しずつ作られる。その進み具合を受け取り、描き直す所と残りの数を知らせる。 */
class WaveformLoading : private juce::ChangeListener
{
public:
    explicit WaveformLoading(TrackManager& tm) : tracks(tm) {}

    std::function<void()>                       onRedrawAll;
    std::function<void(const AudioClip&)>       onClipGrew;      // このクリップの所だけ描き直す
    std::function<void(int pending, int total)> onProgress;
    std::function<void()>                       onAllLoaded;     // 読み込みが必要だった分が、全部そろった時

    // クリップが増えたり変わったりした後に呼ぶ (曲を開いた / 取り込んだ / 録音した / 元に戻した)
    void refresh();

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void report();

    TrackManager& tracks;
    bool          wasLoading { false };
};
