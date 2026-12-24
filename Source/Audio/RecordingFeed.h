// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "SharedWithAudio.h"
#include "../Recording/LiveRecordingBuffer.h"
#include <array>
#include <limits>

/** 録音の書き込み。入力の音 (FX を通さない生の音) を、録るトラックそれぞれのファイルと、遡及録音のファイルへ渡す。
    ファイルを開く / 閉じる / クリップを置くのは RecordingManager。 */
class RecordingFeed
{
public:
    using Writer = juce::AudioFormatWriter::ThreadedWriter;
    struct Target
    {
        Writer*              writer     { nullptr };
        LiveRecordingBuffer* liveBuffer { nullptr };   // 録っている途中の波形
        int                  inputCh    { 0 };
        bool                 stereo     { false };     // inputCh と次の ch の 2 つを録る
    };

    // ── 書き込み先 (画面から) ──
    // 必ず全部まとめて渡す。1 つずつ渡すと、間に音の処理が挟まったトラックだけ書き始めが遅れて位置がずれる。
    // 空で呼ぶと録音をやめる。戻った後は、前の書き込み先を閉じてよい
    void setTargets(std::vector<Target>);
    // 遡及録音: 再生している間ずっと裏で録る。writer が無ければやめる (戻った後は閉じてよい)
    void setRetrospective(const Target&);
    void setRetrospectiveLiveBuffer(LiveRecordingBuffer*);

    // ── 録音の始めと終わり ──
    // startSecs = ここから先は、録るトラックに元からあったクリップを鳴らさない。
    // writeFromSecs = ファイルに書き始める位置。カウントインの間も録っておき、クリップの左端を伸ばせば
    // 出てくるように、startSecs より手前を渡せる (負 = 同じ)
    void setActive(bool, double startSecs = 0.0, double writeFromSecs = -1.0);
    bool   isActive() const                          { return active.load(); }
    double getMuteFrom() const                       { return active.load() ? startAt.load() : std::numeric_limits<double>::infinity(); }

    // ── 録れたもの ──
    juce::int64 getSampleCount() const               { return samples.load(); }        // ループ録音の長さをサンプルで求める
    float getPeak() const                            { return peak.load(); }           // 入力に来た音の最大値 (無音のまま録ったことを知らせる)
    int   getDroppedBlocks() const                   { return dropped.load(); }        // ディスクが追いつかず捨てた数。増えるだけの累計
    int   getRetroDroppedBlocks() const              { return retroDropped.load(); }
    // ファイルの先頭がタイムラインのどこか。再生中に始めた録音では、書き込み先を渡し終えるまでの数ブロックが
    // 書かれないので、始めた位置ではなく、実際に最初に書いた位置を使う。まだ書いていなければ fallback
    double getFirstWritePos(double fallback) const      { const double v = firstWrite.load();      return v >= 0.0 ? v : fallback; }
    double getRetroFirstWritePos(double fallback) const { const double v = retroFirstWrite.load(); return v >= 0.0 ? v : fallback; }
    // 書き始めてからの、ループの周回。R を押してから書き始めるまでに折り返した分は数えない
    int   getLoopWraps(int wrapsNow) const           { return firstWrite.load() >= 0.0 ? wrapsNow - wrapsAtFirstWrite.load() : 0; }

    // ── 音のスレッドから ──
    struct Config
    {
        std::vector<Target> targets;
        Target              retro;
    };
    std::shared_ptr<const Config> getConfig() const  { return config.get(); }
    void write(const Config&, const float* const* in, int numIn, int numSamples, double posSecs, int loopWraps);
    void loopWrapped(const Config&, double loopStart);

private:
    static std::array<const float*, 2> channelsFor(const Target&, const float* const* in, int numIn);

    SharedWithAudio<const Config> config    { std::make_shared<const Config>() };
    std::atomic<bool>        active         { false };
    std::atomic<double>      startAt        { 0.0 }, writeFrom { 0.0 };
    // −1 = まだ書いていない。戻すのは新しい書き込み先を渡す前 (止めた後も、クリップを置く時に読む)
    std::atomic<double>      firstWrite     { -1.0 }, retroFirstWrite { -1.0 };
    std::atomic<int>         wrapsAtFirstWrite { 0 };
    std::atomic<juce::int64> samples        { 0 };
    std::atomic<float>       peak           { 0.0f };
    std::atomic<int>         dropped        { 0 }, retroDropped { 0 };
};
