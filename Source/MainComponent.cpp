// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "MainComponent.h"
#include "Audio/LufsMeter.h"
#include "Audio/SampleRateCheck.h"

void MainComponent::applyTooltipVisibility()
{
    // ツールチップ用 LnF は TooltipWindow より長生きする必要があるため関数ローカル static。
    static UtawaveLookAndFeel tooltipLnF;
    if (appPrefs.showTooltips)
    {
        if (tooltipWindow == nullptr)
        {
            tooltipWindow = std::make_unique<juce::TooltipWindow>(this);
            tooltipWindow->setLookAndFeel(&tooltipLnF);
        }
    }
    else
    {
        tooltipWindow.reset();   // 破棄するとアプリ全体でツールチップが出なくなる
    }

    // ピアノロールは独立ウィンドウ (別ピア) で、メインの TooltipWindow ではチップが出ない
    // ため、各エディタが持つ専用 TooltipWindow の生成/破棄も揃えて切替える
    for (auto* w : pianoRollWindows)
        if (w)
            if (auto* ed = w->getEditor())
                ed->setTooltipsEnabled(appPrefs.showTooltips);
}

// MainComponent::~MainComponent() は MainComponent_Plugins.cpp に移動。
// (OwnedArray<PluginEditorWindow / PianoRollWindow> の解体には完全型が必要なため、
//  これらクラス定義が見える .cpp に置く必要がある)

void MainComponent::scheduleWaveformRefresh()
{
    // AudioThumbnail はバックグラウンドで非同期にロードされ、進捗ごとに
    // ChangeBroadcaster::sendChangeMessage() を発火するので、その通知を購読する。
    // (ポーリング不要 → CPU/バッテリを浪費しない)
    trackManager.forEachAudioClip([&](AudioClip& c)
    {
        auto& thumb = c.getThumbnail();
        // 波形描画キャッシュ (Image) は常に破棄する。録音直後の退避クリップなどは、
        // 確定前の fileOffset (= 0) で一度キャッシュされた古い波形画像が残り、その後
        // 正しい fileOffset を入れても再描画されず「テイクだけ違う領域の波形が出る」
        // ことがある。ここで全クリップのキャッシュを捨てれば、次の repaint で必ず
        // 現在の fileOffset / gain で描き直される (再構築コストは録音停止/読込/Undo 等の
        // ユーザー操作時のみで、毎フレームではないため軽微)。
        c.invalidateWaveformCache();
        if (!thumb.isFullyLoaded())
        {
            // 重複登録を防ぐため一度外してから付け直す。
            // (AudioThumbnail 破棄時には ChangeBroadcaster::~ で自動解除される)
            thumb.removeChangeListener(this);
            thumb.addChangeListener(this);
        }
        return true;
    });
    // キャッシュを破棄したので必ず描き直す (ロード済みクリップも現在の fileOffset で再構築)。
    timelineView.repaint();

    updateWaveformLoadingStatus();
}

void MainComponent::updateWaveformLoadingStatus()
{
    int pending = 0, total = 0;
    trackManager.forEachAudioClip([&](AudioClip& c)
    {
        ++total;
        if (!c.getThumbnail().isFullyLoaded()) ++pending;
        return true;
    });

    statusBar.setWaveformProgress(pending, total);

    if (pending > 0)
    {
        waveformWasLoading = true;
    }
    else
    {
        if (waveformWasLoading)
        {
            // ロード中 → 全完了に切り替わった瞬間だけ完了メッセージを出す
            statusBar.setMessage(tr(u8"波形の読み込みが完了しました"), 3000);
            // 波形デコードが走って全クリップのサムネイルが揃った瞬間に、その完全な
            // キャッシュをディスクへ永続化する (次回読み込みが爆速になる)。
            // force=true で音声署名スキップを無効化する: 既存 thumbnails.bin が
            // 「デコード未完了のまま保存された空/部分キャッシュ」でも、署名が同じでも必ず
            // 上書きする (空キャッシュが署名スキップで永久に残り毎回再デコードになる不具合の修正)。
            // load / import / 録音 / undo いずれの完了でも、保存済みプロジェクトなら保存する。
            if (currentProjectFile.existsAsFile())
                trackManager.saveThumbnailCache(getProjectCacheFolder().getChildFile("thumbnails.bin"),
                                                getProjectAudioFolder(), /*force=*/true);
        }
        // 完了 (即時キャッシュヒット / デコード後どちらでも) でフラグをクリア。
        waveformWasLoading = false;
    }
}

void MainComponent::changeListenerCallback(juce::ChangeBroadcaster* src)
{
    // どのクリップのサムネイルか特定し、波形キャッシュを破棄して repaint。
    // ロード完了したらリスナーを外す。
    trackManager.forEachAudioClip([&](AudioClip& c)
    {
        if (&c.getThumbnail() != src) return true;  // 続行
        c.invalidateWaveformCache();
        // 全面 repaint をやめ、変わったクリップの時間範囲だけを部分 repaint する。
        // 全面だと画面内の巨大クリップ全体を drawClipWaveform→fillPath で描き直し、
        // デコード進捗ごと (数秒おき) に約 250ms メッセージスレッドが固まる (再生バーが一瞬停止)。
        timelineView.repaintTimeRange(c.getStartPosition(),
                                      c.getStartPosition() + c.getDuration());
        if (c.getThumbnail().isFullyLoaded())
            c.getThumbnail().removeChangeListener(this);
        // ロード残数の進捗を更新 (完了で「完了」メッセージ)
        updateWaveformLoadingStatus();
        return false;  // 見つけたので終了
    });
}

void MainComponent::syncSnapLabelToSettings()
{
    // ラベル表は SnapMode の並び (AppSettings.h) と一致させること
    static const char* labels[] = {
        "Off", "1/1", "1/2", "1/4", "1/8", "1/16", "1/32",
        "1/4 T", "1/8 T", "1/16 T"
    };
    const int mode = (int) appSettings.snapMode;
    if (mode >= 0 && mode < (int)(sizeof(labels) / sizeof(labels[0])))
        toolbar.setSnapLabel(labels[mode], mode != 0);
}

bool MainComponent::computeLoudnessTargetVol(const juce::File& file, double fileOffset,
                                             double duration, float& outVolDb,
                                             const std::function<bool(double)>& onProgress)
{
    // クリップのゲインは触らず、ファイル単体のラウドネスを測定 (gain=1.0)
    const double measuredLufs = LufsMeter::measureFileSegment(
        file, trackManager.getFormatManager(), fileOffset, duration, /*gain*/ 1.0f, onProgress);
    if (!std::isfinite(measuredLufs)) return false;

    // 出力ラウドネス = measured + trackVol となるように trackVol を決定
    const double targetLufs = (double) appSettings.loudnessTargetLufs;
    outVolDb = (float) juce::jlimit(-60.0, 6.0, targetLufs - measuredLufs);
    return true;
}

void MainComponent::applyProjectSampleRateToDevice()
{
    auto& dm = audioEngine.getDeviceManager();
    auto setup = dm.getAudioDeviceSetup();
    // 録音/取り込み済みの音声があれば、そのレートを優先して機器へ要求する。保存されている
    // projectSampleRate は、過去に機器が別レートで動いていた時に下で機器側へ書き換えられて
    // いることがあり、それを信じると機器が音声と違うレートへ切り替わってしまう
    const double audioSr = SampleRateCheck::dominantRate(scanProjectAudioRates());
    const double targetSr = audioSr > 0.0 ? audioSr : appSettings.projectSampleRate;

    // プロジェクト SR をデバイスへ要求する (既に一致していれば触らない)。デバイスを再設定すると
    // 一瞬途切れるため、不要な設定変更は避ける。失敗しても続行 — 下でデバイスが実際に動いている
    // SR を projectSampleRate に採用する。
    if (targetSr > 0.0 && std::abs(setup.sampleRate - targetSr) >= 0.5)
    {
        setup.sampleRate = targetSr;
        dm.setAudioDeviceSetup(setup, true);
    }

    // 【肝】プロジェクト SR を「デバイスが実際に動いている SR」に確定する。Windows (WASAPI 共有
    // モード等) では要求 SR を出せず別 SR のままになることがあるが、その場合でも
    // projectSampleRate == 実デバイス SR に揃えることで、録音 (デバイス SR) とインポート
    // (projectSampleRate へリサンプル) の不一致 = 音切れ/再生速度ずれを構造的に防ぐ。
    double actualSr = dm.getAudioDeviceSetup().sampleRate;
    if (auto* dev = dm.getCurrentAudioDevice())
        if (dev->getCurrentSampleRate() > 0.0) actualSr = dev->getCurrentSampleRate();

    if (actualSr > 0.0 && std::abs(actualSr - appSettings.projectSampleRate) >= 0.5)
    {
        appSettings.projectSampleRate = actualSr;
        audioEngine.setAppSettings(appSettings);
    }
    statusBar.setSampleRate((int) appSettings.projectSampleRate);
}

void MainComponent::mouseDown(const juce::MouseEvent&)
{
    // どこをクリックしてもキーボードフォーカスをメインに戻す
    grabKeyboardFocus();
}

void MainComponent::paint(juce::Graphics& g)
{
    g.fillAll(AppColours::background);
}

void MainComponent::resized()
{
    auto b = getLocalBounds();
   #if ! JUCE_MAC
    if (menuBar) menuBar->setBounds(b.removeFromTop(24));
   #endif
    toolbar.setBounds(b.removeFromTop(toolbarHeight));
    statusBar.setBounds(b.removeFromBottom(statusBarHeight));
    const int mpW = masterPanel.isCollapsed() ? MasterPanel::kCollapsedWidth : masterPanelWidth;
    masterPanel.setBounds(b.removeFromRight(mpW));

    // どれかのトラックで INS スロットを開いていれば、トラック欄を広げる
    const auto tracks = trackManager.getTracks();
    const bool inserts = std::any_of(tracks.begin(), tracks.end(), [](const Track* t) { return t->isInsertSlotsVisible(); });
    trackHeaderPanel.setBounds(b.removeFromLeft(trackHeaderWidth + (inserts ? Track::insertAreaWidth : 0)));
    timelineView.setBounds(b);
}
