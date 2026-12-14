// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "BuiltInEQ.h"
#include "../../Localisation.h"

BuiltInEQ::BuiltInEQ()
{
    // id は言語非依存で固定 (シリアライズキー)。label は tr() で英訳される表示名。
    // 周波数レンジはピーク/シェルフとも**全域 (20Hz〜20kHz)** にして、各ポイントが他のバンドを
    // 横断して自由に動かせるようにする (HPF だけは低域カット用途なので 20〜2000Hz)。
    // 低/低中/中/高中は**ピーク (ベル)** で Q を持つ。両端 (HPF/高シェルフ) は Q 無し。
    addParam({ "hpfHz",   u8"ローカット", "Hz",   20.0f,  2000.0f,    80.0f, 0.35f });
    addParam({ "lowHz",   u8"低域 Hz",    "Hz",   20.0f, 20000.0f,   200.0f, 0.5f  });
    addParam({ "lowDb",   u8"低域",       "dB",  -12.0f,    12.0f,     0.0f, 1.0f  });
    addParam({ "lowQ",    u8"低域 Q",     "",     0.3f,     8.0f,     0.7f, 0.4f  });
    addParam({ "loMidHz", u8"低中域 Hz",  "Hz",   20.0f, 20000.0f,   350.0f, 0.5f  });
    addParam({ "loMidDb", u8"低中域",     "dB",  -12.0f,    12.0f,     0.0f, 1.0f  });
    addParam({ "loMidQ",  u8"低中域 Q",   "",     0.3f,     8.0f,     1.0f, 0.4f  });
    addParam({ "midHz",   u8"中域 Hz",    "Hz",   20.0f, 20000.0f,  2800.0f, 0.4f  });
    addParam({ "midDb",   u8"中域",       "dB",  -12.0f,    12.0f,     0.0f, 1.0f  });
    addParam({ "midQ",    u8"中域 Q",     "",     0.3f,     8.0f,     1.0f, 0.4f  });
    addParam({ "hiMidHz", u8"高中域 Hz",  "Hz",   20.0f, 20000.0f,  5000.0f, 0.5f  });
    addParam({ "hiMidDb", u8"高中域",     "dB",  -12.0f,    12.0f,     0.0f, 1.0f  });
    addParam({ "hiMidQ",  u8"高中域 Q",   "",     0.3f,     8.0f,     1.0f, 0.4f  });
    addParam({ "airHz",   u8"高域 Hz",    "Hz",   20.0f, 20000.0f, 10000.0f, 0.5f  });
    addParam({ "airDb",   u8"高域",       "dB",  -12.0f,    12.0f,     0.0f, 1.0f  });

    //          hpf    low(Hz,dB,Q)        loMid(Hz,dB,Q)       mid(Hz,dB,Q)          hiMid(Hz,dB,Q)        air(Hz,dB)
    addPreset(u8"フラット",     {  20.0f, 200.0f,  0.0f,0.7f, 350.0f,  0.0f,1.0f, 2800.0f,  0.0f,1.0f, 5000.0f,  0.0f,1.0f, 10000.0f,  0.0f });
    addPreset(u8"ボーカル明瞭", {  90.0f, 200.0f, -1.0f,0.7f, 350.0f, -2.0f,1.2f, 3000.0f,  2.0f,1.0f, 5000.0f,  2.0f,1.0f, 12000.0f,  2.5f });
    addPreset(u8"低域すっきり", { 120.0f, 180.0f, -3.0f,0.8f, 300.0f, -2.0f,1.2f, 2500.0f,  1.0f,1.0f, 4000.0f,  1.0f,1.0f, 11000.0f,  1.0f });
    addPreset(u8"温かみ",       {  80.0f, 180.0f,  2.0f,0.7f, 400.0f,  1.0f,1.0f, 1500.0f,  0.0f,1.0f, 5000.0f, -1.0f,1.0f,  9000.0f, -1.5f });
    addPreset(u8"ラジオ風",     { 220.0f, 200.0f, -6.0f,0.7f, 500.0f,  2.0f,1.5f, 1800.0f,  4.0f,1.5f, 4000.0f,  3.0f,1.5f,  8000.0f, -5.0f });
}

const juce::String BuiltInEQ::getName() const { return tr(u8"EQ"); }

void BuiltInEQ::prepareToPlay(double sampleRate, int)
{
    sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    hpf.reset(); low.reset(); loMid.reset(); mid.reset(); hiMid.reset(); air.reset();
}

void BuiltInEQ::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    // NaN/Inf がフィルタ状態に入ると以降ずっと出力を汚染するため、混入を検知したら全段リセット
    // (ScopedNoDenormals は NaN を救わない)。代表として各段の z1[0] を点検する。
    auto stageFinite = [] (const Biquad& b) {
        return std::isfinite(b.z1[0]) && std::isfinite(b.z1[1]) && std::isfinite(b.z2[0]) && std::isfinite(b.z2[1]);
    };
    if (! (stageFinite(hpf) && stageFinite(low) && stageFinite(loMid)
        && stageFinite(mid) && stageFinite(hiMid) && stageFinite(air)))
    {
        hpf.reset(); low.reset(); loMid.reset(); mid.reset(); hiMid.reset(); air.reset();
    }

    // 係数はブロック先頭で 1 回算出 (ノブ操作は低頻度)。低/低中/中/高中はピーク (Q 可変)。
    hpf.setHighpass  (sr, getP(HpfHz),   0.707);
    low.setPeak      (sr, getP(LowHz),   getP(LowDb),   getP(LowQ));
    loMid.setPeak    (sr, getP(LoMidHz), getP(LoMidDb), getP(LoMidQ));
    mid.setPeak      (sr, getP(MidHz),   getP(MidDb),   getP(MidQ));
    hiMid.setPeak    (sr, getP(HiMidHz), getP(HiMidDb), getP(HiMidQ));
    air.setHighShelf (sr, getP(AirHz),   getP(AirDb),   0.9);

    const int numCh = juce::jmin(2, buffer.getNumChannels());
    const int n     = buffer.getNumSamples();

    // アナライザー (UI 表示中のみ): 入力 (pre-EQ) のモノ和をリングへ。フィルタ前に読む。
    if (analyzerActive.load(std::memory_order_relaxed) && numCh > 0)
    {
        int pos = analyzerWritePos.load(std::memory_order_relaxed);
        const float* l = buffer.getReadPointer(0);
        const float* r = numCh > 1 ? buffer.getReadPointer(1) : l;
        for (int i = 0; i < n; ++i)
        {
            analyzerRing[(size_t) pos].store(0.5f * (l[i] + r[i]), std::memory_order_relaxed);
            pos = (pos + 1) & (kAnalyzerSize - 1);
        }
        analyzerWritePos.store(pos, std::memory_order_relaxed);
    }

    for (int ch = 0; ch < numCh; ++ch)
    {
        float* d = buffer.getWritePointer(ch);
        for (int i = 0; i < n; ++i)
        {
            float x = d[i];
            x = hpf.process(ch, x);
            x = low.process(ch, x);
            x = loMid.process(ch, x);
            x = mid.process(ch, x);
            x = hiMid.process(ch, x);
            x = air.process(ch, x);
            d[i] = x;
        }
    }
}

int BuiltInEQ::readAnalyzerSamples(float* dest, int maxN) const
{
    const int count = juce::jmin(maxN, kAnalyzerSize);
    const int pos = analyzerWritePos.load(std::memory_order_relaxed);
    const int start = pos - count;
    for (int i = 0; i < count; ++i)
    {
        int idx = (start + i) % kAnalyzerSize;
        if (idx < 0) idx += kAnalyzerSize;
        dest[i] = analyzerRing[(size_t) idx].load(std::memory_order_relaxed);
    }
    return count;
}

void BuiltInEQ::getMagnitudeResponse(const double* freqHz, double* outDb, int count) const
{
    // ライブの hpf/low/mid/air は audio thread が使うので触らない。ローカル biquad で計算する。
    const double s = sr > 0.0 ? sr : 48000.0;
    Biquad h, l, lm, m, hm, a;
    h.setHighpass  (s, getP(HpfHz),   0.707);
    l.setPeak      (s, getP(LowHz),   getP(LowDb),   getP(LowQ));
    lm.setPeak     (s, getP(LoMidHz), getP(LoMidDb), getP(LoMidQ));
    m.setPeak      (s, getP(MidHz),   getP(MidDb),   getP(MidQ));
    hm.setPeak     (s, getP(HiMidHz), getP(HiMidDb), getP(HiMidQ));
    a.setHighShelf (s, getP(AirHz),   getP(AirDb),   0.9);

    const double twoPiOverSr = 2.0 * juce::MathConstants<double>::pi / s;
    const double nyq = s * 0.5;
    for (int i = 0; i < count; ++i)
    {
        // ナイキストを超える周波数 (低 SR で表示軸が nyquist を超える場合) は折返しの偽カーブに
        // なるため、ナイキスト直下にクランプして評価する。
        const double w = juce::jmin(freqHz[i], nyq * 0.999) * twoPiOverSr;
        const double mag = h.magnitudeAt(w) * l.magnitudeAt(w) * lm.magnitudeAt(w)
                         * m.magnitudeAt(w) * hm.magnitudeAt(w) * a.magnitudeAt(w);
        outDb[i] = 20.0 * std::log10(juce::jmax(mag, 1.0e-6));
    }
}
