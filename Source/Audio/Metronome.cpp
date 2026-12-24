// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "Metronome.h"
#include "EngineParts.h"

ClickSynth::Block Metronome::blockAt(double posSecs, const AppSettings* cfg) const
{
    // テンポはブロック単位で評価する。途中のテンポ変更があれば拍数を積分、無ければ単純な積
    const bool tempoMap = cfg != nullptr && ! cfg->bpmChanges.empty();
    ClickSynth::Block b;
    b.posSecs     = posSecs;
    b.beatsPerSec = (tempoMap ? cfg->bpmAtTime(posSecs) : bpm.load()) / 60.0;
    b.beats       = tempoMap ? cfg->beatsAtTime(posSecs) : posSecs * b.beatsPerSec;
    b.rateMul     = juce::jmax(0.01f, rateMul.load());
    b.beatsPerBar = juce::jmax(1, beatsPerBar.load());
    b.sound       = sound.load();
    b.accent      = accent.load();
    b.settings    = cfg;
    return b;
}

// プラグインの先読みがあるとトラックは遅れて鳴るので、クリックも同じだけ遅らせる。
// 遅らせている途中の音は、止めた後も最後まで出す
void Metronome::mix(float* const* out, int numOut, int numSamples, double sampleRate, double posSecs, const AppSettings* cfg,
                    Track* click, bool allowed, DelayLine& delay, juce::AudioPlayHead* head)
{
    const bool on = enabled.load(), sounding = on || synth.isRinging();
    if (sounding) tail = delay.delaySamples;
    else          tail = tail > 0 ? tail - numSamples : -numSamples;
    if (! sounding && tail <= -numSamples) return;

    if (resetPending.exchange(false, std::memory_order_relaxed)) synth.reset();

    buf.setSize(2, numSamples, false, false, true);
    synth.render(buf.getWritePointer(0), numSamples, sampleRate, blockAt(posSecs, cfg), /*allowNew*/ on && allowed);
    noMidi.clear();
    EngineParts::finishClick(click, buf, noMidi, head, delay, numSamples);

    buf.applyGain(volume.load());
    const auto g = numOut >= 2 ? balancePan(pan.load()) : PanGains{};
    for (int ch = 0; ch < juce::jmin(2, numOut); ++ch)
        juce::FloatVectorOperations::addWithMultiply(out[ch], buf.getReadPointer(ch), ch == 0 ? g.l : g.r, numSamples);
}
