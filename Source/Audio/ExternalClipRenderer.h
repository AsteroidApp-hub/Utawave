// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

/**
    トラックのクリップ音声を Utawave の代わりに描くレンダラ (ARA プラグインの再生役)。
    AudioEngine は ARA を知らず、この interface だけを見る。

    スレッド:
      - renderBlock は audio thread (マルチコア描画ではそのトラックのワーカー 1 本) から呼ばれる。
        確保/ブロッキングロック禁止。準備中 (prepare / 再構成中) は false を返して何も足さない
      - それ以外は message thread (または書き出しスレッド) から呼ぶ
    寿命: Track が shared_ptr で所有し、再生スナップショットもトラック別に shared_ptr を握る。
    破棄は退役スナップショットの回収 (message thread) で起きるため audio thread で解放されない。
*/
class ExternalClipRenderer
{
public:
    virtual ~ExternalClipRenderer() = default;

    // 指定 SR/blockSize で未準備なら準備する (準備済みなら何もしない = 状態を壊さない)。
    virtual void prepareIfNeeded(double sampleRate, int maxBlockSize) = 0;

    // out (2ch) へ描画結果を **加算** する。描けなかったら false。
    virtual bool renderBlock(juce::AudioBuffer<float>& out, int numSamples,
                             juce::AudioPlayHead* playHead) noexcept = 0;

    // PDC 用の遅延 (サンプル)。
    virtual int getLatencySamples() const noexcept = 0;

    // 書き出し用: 非リアルタイムへ切り替えて指定サイズで準備し直す (false で realtime へ戻す)。
    // 書き出しスレッドから呼ぶ。audio thread はこの間 renderBlock を呼ばない (offlineRenderActive)。
    virtual void setOfflineRenderMode(bool /*offline*/, double /*sampleRate*/, int /*maxBlockSize*/) {}

    // 書き出しスレッド用の renderBlock (準備中の取りこぼし = 無音ブロックを作らないよう待つ)。
    virtual bool renderBlockOffline(juce::AudioBuffer<float>& out, int numSamples,
                                    juce::AudioPlayHead* playHead)
    {
        return renderBlock(out, numSamples, playHead);
    }
};
