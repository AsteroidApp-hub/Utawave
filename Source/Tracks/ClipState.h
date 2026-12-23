// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <vector>
#include "AudioClip.h"
#include "Track.h"

// 波形クリップ 1 つの内容を値として控えたもの。元に戻す / コピー / 分割 / 複製のどれも、これで控えて
// これで作る。クリップに項目を足す時は、of / set / differsFrom の 3 か所だけに足せばよい。
struct ClipState
{
    AudioClip*   clip       { nullptr };   // 控えた相手。消えていることがあるので、比べる時だけに使う
    juce::int64  uid        { 0 };
    juce::File   file;                     // タイムストレッチ / キー変更で差し替わる
    double       startPos   { 0.0 };
    double       duration   { 0.0 };
    double       fileOffset { 0.0 };
    double       fadeIn     { 0.010 };
    double       fadeOut    { 0.010 };
    FadeCurve    fadeInCurve  { FadeCurve::Linear };
    FadeCurve    fadeOutCurve { FadeCurve::Linear };
    float        gain       { 1.0f };
    juce::String name;
    juce::Colour colour     { juce::Colour(0xff3a6ea5) };
    bool         customColour { false };   // false = トラックの色に従う (colour は使わない)
    ClipStretch  stretch;
    ClipAra      ara;
    std::vector<GainPoint> gainPoints;

    // ── 控える ──
    static ClipState of(AudioClip* c)
    {
        ClipState s;
        if (c == nullptr) return s;
        s.clip         = c;
        s.uid          = c->getUid();
        s.file         = c->getFile();
        s.startPos     = c->getStartPosition();
        s.duration     = c->getDuration();
        s.fileOffset   = c->getFileOffset();
        s.fadeIn       = c->getFadeInSecs();
        s.fadeOut      = c->getFadeOutSecs();
        s.fadeInCurve  = c->getFadeInCurve();
        s.fadeOutCurve = c->getFadeOutCurve();
        s.gain         = c->getGain();
        s.name         = c->getName();
        s.colour       = c->getColour();
        s.customColour = c->hasCustomColour();
        s.stretch      = c->getStretch();
        s.ara          = c->getAra();
        s.gainPoints   = c->getGainPoints();
        return s;
    }
    static std::vector<ClipState> allOf(const Lane* lane)
    {
        std::vector<ClipState> all;
        if (lane != nullptr) for (auto& c : lane->clips) all.push_back(of(c.get()));
        return all;
    }

    double end() const { return startPos + duration; }

    // 頭を by 秒詰める (負なら伸ばす)。音と音量の線の位置は動かさない
    void trimStart(double by)
    {
        gainPoints  = AudioClip::trimmedEnvelope(gainPoints, by);
        startPos   += by;
        fileOffset += by;
        duration   -= by;
    }

    // ── 戻す ──
    // 同じクリップの前の状態へ。
    // ARA (Melodyne 等) の有無は「元に戻す」の対象にしない (ユーザー決定 2026-12): ARA が外れると、
    // プラグイン側の編集が消えたように見えて危険なため。同じ音声ファイルなら今の ARA をそのまま保ち、
    // ファイルが入れ替わる操作 (レンダー) だけ記録どおりに戻す
    void restoreTo(AudioClip* target) const
    {
        if (target == nullptr) return;
        const bool sameFile = file == juce::File() || target->getFile() == file;
        const auto keep     = sameFile ? target->getAra() : ara;
        set(*target, keep);
    }
    void restore() const { restoreTo(clip); }

    // ── 新しいクリップとして作る ──
    std::unique_ptr<AudioClip> make(juce::AudioFormatManager& formats, juce::AudioThumbnailCache& cache) const
    {
        auto c = std::make_unique<AudioClip>(file, startPos, duration, formats, cache);
        set(*c, ara);
        return c;
    }
    AudioClip* addTo(Lane& lane, juce::AudioFormatManager& formats, juce::AudioThumbnailCache& cache) const
    {
        lane.clips.push_back(make(formats, cache));
        return lane.clips.back().get();
    }

    // 計算の端数 (1 サンプルの 1/100 未満) だけの差か。これだけの時は「変わっていない」とみなし、
    // 履歴に積まずに元の値へ戻す (kRounding を渡して判定する)
    static constexpr double kRounding = 2.0e-7;

    bool differsFrom(const ClipState& other, double tolerance = 0.0) const
    {
        auto differ = [tolerance](double a, double b) { return ! (std::abs(a - b) <= tolerance); };
        if (file != other.file || stretch != other.stretch || ara != other.ara
            || differ(startPos, other.startPos) || differ(duration, other.duration) || differ(fileOffset, other.fileOffset)
            || differ(fadeIn, other.fadeIn)     || differ(fadeOut, other.fadeOut)
            || fadeInCurve != other.fadeInCurve || fadeOutCurve != other.fadeOutCurve
            || gain != other.gain || name != other.name
            || customColour != other.customColour || (customColour && colour != other.colour)
            || gainPoints.size() != other.gainPoints.size()) return true;
        for (size_t i = 0; i < gainPoints.size(); ++i)
            if (differ(gainPoints[i].time, other.gainPoints[i].time) || gainPoints[i].dB != other.gainPoints[i].dB) return true;
        return false;
    }

private:
    void set(AudioClip& c, const ClipAra& araToSet) const
    {
        if (file != juce::File() && c.getFile() != file) c.replaceFile(file);
        c.setStretch(stretch);
        c.setAra(araToSet);
        c.setStartPosition(startPos);
        c.setDuration(duration);   // フェードは長さの半分までなので、長さを先に
        c.setFileOffset(fileOffset);
        c.setFadeInSecs(fadeIn);
        c.setFadeOutSecs(fadeOut);
        c.setFadeInCurve(fadeInCurve);
        c.setFadeOutCurve(fadeOutCurve);
        c.setGain(gain);
        if (name.isNotEmpty()) c.setName(name);
        c.restoreColour(colour, customColour);
        c.getGainPointsRW() = gainPoints;
    }
};
