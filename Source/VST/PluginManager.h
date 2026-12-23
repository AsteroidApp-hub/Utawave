// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <atomic>
#include <JuceHeader.h>

class OutOfProcessPluginScanner;

/**
    VST3 プラグインのスキャンとリスト管理を担当するクラス。
    KnownPluginList をユーザデータ領域に永続化する。
    実際のプラグイン読み込みは別プロセス (OutOfProcessPluginScanner) で行い、
    クラッシュするプラグインがあっても本体を巻き込まない。
*/
class PluginManager
{
public:
    PluginManager();
    ~PluginManager();

    // 初期化: フォーマットマネージャに VST3 を登録し、保存済みリストを読み込み
    void initialise();

    // バックグラウンドスレッドでスキャンを開始（既存のリストはマージ）
    // progress 0..1, statusText は現在処理中のファイル
    void startScan(std::function<void(double, juce::String)> progress = {},
                   std::function<void()> done = {});

    // 以前のバージョンでスキャンした VST3 の ARA 対応を、別プロセスで読み直して付け直す
    // (裏で 1 回だけ走らせる用)。done(付け直した数, 最後まで終わったか) は message thread で呼ぶ。
    // 読めなかったプラグインはブラックリストに入れない
    void startAraRecheck(std::function<void(int /*found*/, bool /*completed*/)> done);

    // スキャン中なら true
    bool isScanning() const;
    // プラグイン管理の画面が自前のスレッドでスキャンしている間は true にする (isScanning に含める)。
    // 起動後の ARA の確かめ直しが、画面のスキャンと同じ別プロセススキャナを同時に使わないように
    void setExternalScanActive(bool b) { externalScanActive.store(b); }
    // スキャン (ARA の読み直しを含む) の中止
    void cancelScan();

    // 別プロセススキャナの応答待ちを中断 / 再開する (PluginManagerDialog の停止・破棄用)。
    // abort でブロック中の findPluginTypesFor が 50ms 以内に「空結果の成功」で抜けるため、
    // スキャンスレッドを自然終了させられる。これを呼ばずにスレッドを破棄すると、応答待ち中の
    // Subprocess (mutex/condvar) が先に解放されて UAF クラッシュになる (クラッシュレポート id19/id32)。
    // abort したまま次のスキャンを始めると全プラグインが空結果になるので、開始側は必ず reset を呼ぶ
    void abortOutOfProcessScan();
    void resetOutOfProcessScanAbortFlag();

    // 既知のプラグイン一覧
    const juce::KnownPluginList& getKnownPluginList() const { return knownList; }
    juce::KnownPluginList&        getKnownPluginListRW()    { return knownList; }

    juce::AudioPluginFormatManager& getFormatManager() { return formatManager; }

    // プラグイン (内蔵も可) を 1 つ作り、state があれば設定を戻す。作れない時は nullptr で error に理由。
    // プラグインが投げる例外もここで受け止めるので、作る時は必ずこれを使う
    std::unique_ptr<juce::AudioPluginInstance> createInstance(const juce::PluginDescription& desc, double sampleRate, int blockSize,
                                                              juce::String& error, const juce::MemoryBlock* state = nullptr);

    // 「全て再スキャン」の前準備: 前に落ちた・応答が無かったプラグインの除外を解いて、もう一度試す
    // (除外は保存されるので、解かないとプラグインを更新しても二度と使えない)。無くなったものは一覧から外す
    void prepareFullRescan();
    // スキャン中に落ちた・応答が無かったため、一覧に入れていないプラグインの名前 (今もあるものだけ)
    juce::StringArray getSkippedPluginNames() const;

    // 永続化
    void save();
    void load();

    // 検索パス
    juce::FileSearchPath getDefaultSearchPathsForFormat(const juce::String& formatName) const;
    juce::FileSearchPath getSearchPathsForFormat(const juce::String& formatName) const;
    void setSearchPathsForFormat(const juce::String& formatName, const juce::FileSearchPath& p);

    static juce::File getStoreFile();
    // テスト用: 一覧の保存先を一時ファイルへ向ける (実ユーザーの一覧を触らない)。空で解除
    static void setStoreFileOverrideForTests(const juce::File& f);
    static juce::File getDeadMansPedalFile();

private:
    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList          knownList;

    juce::PropertiesFile& settings() const;
    mutable std::unique_ptr<juce::PropertiesFile> props;

    // バックグラウンドスキャン用
    class ScanThread;
    std::unique_ptr<ScanThread> scanThread;
    class AraRecheckThread;
    std::unique_ptr<AraRecheckThread> araRecheckThread;
    std::atomic<bool> externalScanActive { false };

    // 別プロセススキャナ (所有は knownList の CustomScanner。abort 連携用の生ポインタ)
    OutOfProcessPluginScanner* oopScanner { nullptr };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginManager)
};
