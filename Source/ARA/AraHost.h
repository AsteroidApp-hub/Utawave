// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <map>
#include "../AppSettings.h"

class PluginManager;
class TrackManager;
class Track;

/**
    ARA (Melodyne 等) をクリップ単位で使うためのホスト側管理 (message thread 専用)。

    モデル対応:
      - プラグイン種別ごとに DocumentController 1 つ (+ MusicalContext = テンポ/拍子)
      - ARA クリップを持つトラックごとに内部プラグインインスタンス 1 つ (INS には出さない) +
        RegionSequence。インスタンスは ExternalClipRenderer として Track に載せ、エンジンが鳴らす
      - ファイルごとに AudioSource、(トラック, ファイル) ごとに AudioModification
        (分割片・コピーは同じ修正を共有する)
      - 再生レーンの ARA クリップごとに PlaybackRegion

    同期は sync() が TrackManager と ARA 側の差分を合わせる (20Hz タイマーから呼ぶ想定・
    編集/Undo/読み込みの全経路を個別にフックしない)。UTAWAVE_ARA_ENABLED でない
    ビルドでは全メソッドが何もしない。
*/
class AraHost
{
public:
    AraHost(PluginManager& pluginManager, TrackManager& trackManager);
    ~AraHost();

    static bool isCompiledIn();

    struct PluginChoice { juce::String pluginId; juce::String name; };
    // スキャン済みで ARA 対応のプラグイン (KnownPluginList の hasARAExtension)。
    std::vector<PluginChoice> getAraPlugins() const;
    juce::String getPluginName(const juce::String& pluginId) const;

    // TrackManager → ARA の差分同期。トラックの再生役 (renderer) を付け外ししたら true
    // (呼び出し側は再生スナップショットを作り直す)。
    bool sync(const AppSettings& settings, double sampleRate, int blockSize);

    // そのトラックの ARA プラグインインスタンス (エディタ表示用)。未同期なら nullptr。
    juce::AudioPluginInstance* getEditorInstance(Track* track);
    // エディタを開く前に、そのトラックの ARA クリップを「選択」として伝える
    // (Melodyne は選択された範囲を表示する。focus を先頭にする)
    void selectForEditor(Track* track, class AudioClip* focus);
    // 切り分け用の状態 (読み込み回数・解析状況など)
    juce::String getDebugStatus();

    // 全 ARA オブジェクトを破棄する (プロジェクト遷移 / 終了時)。
    void clear();

    // 編集データ (ARA archive) の保存/読み込み。ファイルは araDir/<n>.araarchive。
    // load は次の sync でドキュメントを作った時に流し込むよう保留する。
    bool saveArchives(const juce::File& araDir);
    void loadArchives(const juce::File& araDir);
    // クリップの音声ファイルを別のフォルダへ移す (別名で保存) 直前に呼ぶ。編集データを保ったまま
    // 次の sync で新しい場所のファイルに付け直す
    void prepareForFileMove();

    // 再生に使う ARA クリップの元音声の解析が終わっていなければ true (書き出し前の確認用)
    bool isAnalysisPending();
    // 解析中の音声ファイル (絶対パス → 進み具合 0..1・プラグインが知らせてこなければ -1)
    std::map<juce::String, float> getAnalysingFiles();

    // 1 クリップの ARA の音 (修正済み) を 32bit float WAV に書き出す。sync 済みであること。
    // 失敗したら false + err (ユーザー向け文言)。message thread 専用
    bool renderClipToFile(Track* track, class AudioClip* clip, const juce::File& outFile,
                          double sampleRate, int blockSize, juce::String& err);

    // プラグイン (Melodyne の小節バー/再生ボタン等) からの再生操作の依頼。
    // どのスレッドから来ても message thread へ移してから呼ぶ。
    struct TransportRequests
    {
        std::function<void(double /*seconds*/)> seek;
        std::function<void()> play;
        std::function<void()> stop;
        std::function<void(double /*start*/, double /*end*/)> setLoopRange;
        std::function<void(bool)> enableLoop;
    };
    void setTransportRequests(TransportRequests r);

    // プラグインインスタンス破棄の直前 (エディタ窓を閉じる用)。
    std::function<void(juce::AudioPluginInstance*)> onInstanceWillBeDestroyed;
    // プラグインの画面で編集された (message thread)。解析の完了による変化は含めない
    std::function<void()> onEdited;
    // 音の処理中にエラーを起こして止めたプラグイン (「トラック名: プラグイン名」)。1 つにつき 1 回だけ返す
    juce::StringArray takeFailedPlugins();
    // 生成失敗などのユーザー向け通知 (プラグイン種別ごとに 1 回)。
    std::function<void(const juce::String& message)> onError;

    struct Impl;
private:
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE(AraHost)
};
