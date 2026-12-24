// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <functional>
#include <map>
#include <vector>

class AudioEngine;
class AudioFileImporter;
class TrackManager;
struct AppSettings;

/** 機器と音声ファイルのサンプリングレートを合わせる。
    再生と書き出しは音声ファイルを機器のレートでそのまま読むので、レートが違うと音程が変わり、
    バリバリというノイズが出る。機器を音声に合わせられなかった時に知らせ、変換は利用者が選んだ時だけ行う
    (頼まれたレートの素材を作ることがあるため、音声ファイルを勝手に変えない)。 */
class SongSampleRate
{
public:
    SongSampleRate(AudioEngine& e, TrackManager& t, AppSettings& s, AudioFileImporter& i) : engine(e), tracks(t), settings(s), importer(i) {}

    // ── 使う側が用意するもの ──
    std::function<juce::File()> audioFolder;      // 変換したファイルを置く所
    std::function<bool()>       prepareToConvert;  // 再生を止める。今は変換できないなら false
    std::function<int(const std::map<juce::String, juce::File>&)> replaceFiles;   // 元のパス → 変換後。変わったクリップの数を返す
    std::function<void(const juce::String& text, int ms)>         onStatus;       // 下の帯に出す文

    void matchDeviceToSong();        // 機器を曲に合わせる。合わせられなければ、曲の設定を機器に合わせる
    void warnIfMismatched();         // 音声ファイルと機器が合っていなければ、直し方を案内する
    void askAgain()                  { leftAsIsAt = 0.0; }                        // 「変換しない」を取り消す
    void forgetSong()                { knownRates.clear(); leftAsIsAt = 0.0; }    // 別の曲へ移る時

    double getDeviceRate() const;                                  // 分からなければ曲のレート
    std::vector<double> getMismatchedRates(double deviceRate);     // 機器と違う、音声ファイルのレート

private:
    using FileRates = std::map<juce::String, double>;   // パス → レート (読めなければ 0)
    std::vector<double> ratesOfClips(FileRates* files = nullptr);
    void convertTo(double rate);
    static void openSystemSoundSettings();

    AudioEngine&       engine;
    TrackManager&      tracks;
    AppSettings&       settings;
    AudioFileImporter& importer;
    FileRates          knownRates;                // 毎秒調べるので、一度読んだものは覚えておく
    bool               asking     { false };
    double             leftAsIsAt { 0.0 };        // 「変換しない」を選んだ時の機器のレート
    JUCE_DECLARE_WEAK_REFERENCEABLE(SongSampleRate)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SongSampleRate)
};
