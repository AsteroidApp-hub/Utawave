// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 機器と音声ファイルのサンプリングレートを合わせる。
// 再生/書き出しは音声ファイルを機器のレートでそのまま読むため、レートが違うと音程が変わり
// ブロックごとの不連続 (バリバリ音) が出る。機器を音声に合わせられなかった時 (機器の設定が
// 変わった・別の機器に替えた等) に警告し、変換はユーザーが選んだ時だけ行う

#include "MainComponent.h"
#include "Audio/KeyChange.h"
#include "Audio/SampleRateCheck.h"
#include "UI/Notice.h"
#include "UI/ProgressJob.h"
#include "Localisation.h"

namespace
{
juce::String hz(double rate) { return juce::String((int) std::llround(rate)) + " Hz"; }

// 機器側の直し方は OS と接続方式で操作場所が違うので、案内を出し分ける
struct DeviceFix
{
    juce::String steps;
    juce::String openLabel;            // 設定画面を開くボタン (空 = 開く画面が無い)
    bool         ownPanel { false };   // 機器に付いてくる設定画面 (ASIO) を開く
};

DeviceFix deviceFix([[maybe_unused]] juce::AudioDeviceManager& devices)
{
   #if JUCE_MAC
    return { tr(u8"直し方 (おすすめ・音声ファイルはそのまま使えます)\n"
                u8"1. 「Audio MIDI 設定を開く」を押す\n"
                u8"2. 左の一覧でお使いの機器を選び、「フォーマット」を {TARGET} にする (マイクとスピーカー/ヘッドホンの両方)\n"
                u8"3. Utawave を再起動して、このプロジェクトを開き直す\n\n"),
             tr(u8"Audio MIDI 設定を開く") };
   #else
    #if JUCE_WINDOWS
    if (devices.getCurrentAudioDeviceType() != "ASIO")
        return { tr(u8"直し方 (おすすめ・音声ファイルはそのまま使えます)\n"
                    u8"1. 「サウンド設定を開く」を押す\n"
                    u8"2. 「再生」タブでお使いの機器を選び、「プロパティ」→「詳細」→「既定の形式」を {TARGET} にする\n"
                    u8"3. 「録音」タブのマイク (オーディオインターフェース) も同じように {TARGET} にする\n"
                    u8"4. Utawave を再起動して、このプロジェクトを開き直す\n\n"),
                 tr(u8"サウンド設定を開く") };
    if (auto* device = devices.getCurrentAudioDevice(); device != nullptr && device->hasControlPanel())
        return { tr(u8"直し方 (おすすめ・音声ファイルはそのまま使えます)\n"
                    u8"1. 「機器の設定を開く」を押す (機器付属の設定画面が開きます)\n"
                    u8"2. サンプリングレートを {TARGET} にして、設定画面を閉じる\n"
                    u8"3. まだこの案内が出る場合は、Utawave を再起動して、このプロジェクトを開き直す\n\n"),
                 tr(u8"機器の設定を開く"), true };
    #endif
    return { tr(u8"直し方 (おすすめ・音声ファイルはそのまま使えます)\n"
                u8"1. 機器付属の設定画面で、サンプリングレートを {TARGET} にする\n"
                u8"2. Utawave を再起動して、このプロジェクトを開き直す\n\n"), {} };
   #endif
}

// 変換するファイルの一覧。キー変更したファイルは元の音のファイルも一緒に変換し、名前の対応 (<元>_pitch±N) を保つ。
// 対応が切れると、後からキーを変え直した時に「変更済みの音」をさらに変えることになり、元の音にも戻せない
class ConversionPlan
{
public:
    struct Item
    {
        juce::File file;
        juce::File original;          // キー変更したファイルなら、元の音のファイル (無ければ空)
        bool       usedByClip;        // false = 元の音を残すためだけに変換する (できなくても知らせない)
    };

    ConversionPlan(juce::AudioFormatManager& fm, double rate) : formats(fm), target(rate) {}

    // fileRates = クリップが使っているファイルとそのレート
    void addClipFiles(const std::map<juce::String, double>& fileRates)
    {
        for (auto& [path, rate] : fileRates) usedPaths.insert(path);
        for (auto& [path, rate] : fileRates)
            if (rate > 0.0 && SampleRateCheck::differs(rate, target)) add(juce::File(path));
    }
    // 伸縮したクリップの元の音 (倍率を変え直した時に、また元のレートの音が作られないように)
    void addSource(const juce::File& f) { if (needsConversion(f)) add(f); }

    const std::vector<Item>& getItems() const { return items; }

private:
    bool needsConversion(const juce::File& f) const
    {
        if (! f.existsAsFile()) return false;
        const std::unique_ptr<juce::AudioFormatReader> r { formats.createReaderFor(f) };
        return r != nullptr && r->sampleRate > 0.0 && SampleRateCheck::differs(r->sampleRate, target);
    }
    void add(const juce::File& f)
    {
        auto original = KeyChange::originOf(f).file;
        if (original == f || ! needsConversion(original)) original = juce::File();
        if (original != juce::File()) addOnce(original, {});   // 元の音が先 (変換後の名前を使うため)
        addOnce(f, original);
    }
    void addOnce(const juce::File& f, const juce::File& original)
    {
        if (planned.insert(f.getFullPathName()).second)
            items.push_back({ f, original, usedPaths.count(f.getFullPathName()) != 0 });
    }

    juce::AudioFormatManager& formats;
    const double              target;
    std::vector<Item>         items;
    std::set<juce::String>    planned, usedPaths;
};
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

std::vector<double> MainComponent::scanProjectAudioRates(std::map<juce::String, double>* fileRatesOut)
{
    // ステータスバー表示のため毎秒呼ばれるので、存在するファイルのレートは fileRateCache に覚える
    // (存在しないファイルは覚えない = 後から Audio/ に戻されたら次の照合で拾う)
    std::map<juce::String, double> cache;
    std::vector<double> rates;
    auto& fmt = trackManager.getFormatManager();
    trackManager.forEachAudioClip([&](AudioClip& c)
    {
        const auto path = c.getFile().getFullPathName();
        auto it = cache.find(path);
        if (it == cache.end())
        {
            double sr = 0.0;
            if (auto known = fileRateCache.find(path); known != fileRateCache.end())
                sr = known->second;
            else if (c.getFile().existsAsFile())
            {
                if (std::unique_ptr<juce::AudioFormatReader> r { fmt.createReaderFor(c.getFile()) })
                    sr = juce::jmax(0.0, r->sampleRate);
                fileRateCache[path] = sr;   // 読めない形式も 0 で覚えて毎秒開き直さない
            }
            it = cache.emplace(path, sr).first;
        }
        rates.push_back(it->second);
        return true;
    });
    if (fileRatesOut) *fileRatesOut = std::move(cache);
    return rates;
}

void MainComponent::checkAudioSampleRateMismatch()
{
    if (srMismatchPromptOpen) return;
    const double deviceSr = appSettings.projectSampleRate;   // applyProjectSampleRateToDevice で実機器レートに確定済み
    if (deviceSr <= 0.0) return;
    if (srMismatchDismissedFor > 0.0 && ! SampleRateCheck::differs(srMismatchDismissedFor, deviceSr)) return;

    const auto rates = scanProjectAudioRates();
    juce::StringArray fileRates;
    for (double r : SampleRateCheck::mismatchedRates(rates, deviceSr)) fileRates.add(hz(r));
    if (fileRates.isEmpty()) return;

    const auto fix = deviceFix(audioEngine.getDeviceManager());
    const auto text = (tr(u8"このプロジェクトの音声ファイル ({FILE}) と、オーディオ機器の設定 ({DEV}) のサンプリングレートが一致していません。"
                          u8"このまま再生・書き出しすると、音程が変わり「バリバリ」というノイズが出ます。\n\n")
                       + fix.steps
                       + tr(u8"「{DEV} に変換」を選ぶと、音声ファイルを {DEV} に変換したコピーを作り、プロジェクトをそちらに切り替えます。"
                            u8"元のファイルは削除されず、取り消し (Undo) もできます。"))
                          .replace("{FILE}", fileRates.joinIntoString(", "))
                          .replace("{TARGET}", hz(SampleRateCheck::dominantRate(rates)))   // 機器を合わせる先
                          .replace("{DEV}", hz(deviceSr));

    // 待っている間に曲や機器が変わることがあるので、選ばれた時に照合し直す
    const juce::Component::SafePointer<MainComponent> safe(this);
    const auto openSettings = [safe, ownPanel = fix.ownPanel]
    {
        if (safe == nullptr) return;
        safe->srMismatchPromptOpen = false;
        if (! ownPanel) { safe->openOsSoundSettings(); return; }
        // ASIO は設定画面を閉じた時にはレートが変わっていることが多いので、その場で照合し直す
        if (auto* dev = safe->audioEngine.getDeviceManager().getCurrentAudioDevice()) dev->showControlPanel();
        if (safe == nullptr) return;
        safe->applyProjectSampleRateToDevice();
        safe->checkAudioSampleRateMismatch();
    };
    const auto leaveAsIs = [safe, deviceSr]
    {
        if (safe == nullptr) return;
        safe->srMismatchPromptOpen   = false;
        safe->srMismatchDismissedFor = deviceSr;
    };
    const auto convert = [safe, deviceSr, leaveAsIs]
    {
        if (safe == nullptr) return;
        if (SampleRateCheck::differs(deviceSr, safe->appSettings.projectSampleRate)) { leaveAsIs(); return; }
        safe->srMismatchPromptOpen = false;
        safe->convertProjectAudioToSampleRate(deviceSr);
    };

    std::vector<Notice::Choice> choices;
    if (fix.openLabel.isNotEmpty()) choices.push_back({ fix.openLabel, openSettings });
    choices.push_back({ tr(u8"{DEV} に変換").replace("{DEV}", hz(deviceSr)), convert });
    choices.push_back({ tr(u8"変換しない"), leaveAsIs });
    const int last = (int) choices.size() - 1;
    srMismatchPromptOpen = true;
    Notice::choose(Notice::Icon::WarningIcon, tr(u8"サンプリングレートが一致していません"), text, std::move(choices), last);
}

void MainComponent::updateSampleRateStatus()
{
    double deviceSr = 0.0;
    if (auto* dev = audioEngine.getDeviceManager().getCurrentAudioDevice())
        deviceSr = dev->getCurrentSampleRate();
    if (deviceSr <= 0.0) deviceSr = appSettings.projectSampleRate;
    statusBar.setSampleRates(deviceSr, SampleRateCheck::mismatchedRates(scanProjectAudioRates(), deviceSr));
}

void MainComponent::openOsSoundSettings()
{
   #if JUCE_WINDOWS
    // 「再生」「録音」タブから既定の形式 (サンプリングレート) を変えられる従来のサウンド画面
    juce::File::getSpecialLocation(juce::File::windowsSystemDirectory)
        .getChildFile("control.exe").startAsProcess("mmsys.cpl");
   #elif JUCE_MAC
    for (auto path : { "/System/Applications/Utilities/Audio MIDI Setup.app",
                       "/Applications/Utilities/Audio MIDI Setup.app" })
    {
        juce::File app(path);
        if (app.exists()) { app.startAsProcess(); return; }
    }
   #endif
}

void MainComponent::convertProjectAudioToSampleRate(double targetSr)
{
    if (targetSr <= 0.0 || isRecording) return;
    if (isPlaying) stopTransport();

    std::map<juce::String, double> fileRates;
    scanProjectAudioRates(&fileRates);
    ConversionPlan plan(trackManager.getFormatManager(), targetSr);
    plan.addClipFiles(fileRates);
    if (plan.getItems().empty()) return;
    trackManager.forEachAudioClip([&](AudioClip& c)
    {
        if (const auto& st = c.getStretch(); st.isActive()) plan.addSource(st.source);
        return true;
    });

    // 変換 (ファイルの読み書きだけ) は別のスレッドで行い、クリップの差し替えはここに戻ってから 1 つの Undo にまとめる
    std::map<juce::String, juce::File> converted;   // 元のパス → 変換後
    juce::StringArray failed;
    const auto convertOne = [&](const ConversionPlan::Item& item, const std::function<bool(double)>& progress)
    {
        const auto r = fileImporter.importFile(item.file, targetSr, appSettings.resampleOutputBits, progress);
        if (r.cancelled) return true;
        if (! r.success || ! r.wasResampled || ! r.file.existsAsFile()) return false;

        auto name = item.file.getFileNameWithoutExtension() + "_" + juce::String((int) std::llround(targetSr)) + "Hz.wav";
        // キー変更したファイルは、変換後の元の音の名前に「_pitch±N」を付ける
        if (const auto o = converted.find(item.original.getFullPathName()); o != converted.end())
            name = KeyChange::fileFor(o->second, KeyChange::originOf(item.file).semitones).getFileName();
        auto dest = getProjectAudioFolder().getChildFile(juce::File::createLegalFileName(name));
        if (dest.existsAsFile()) dest = dest.getNonexistentSibling();
        if (! r.file.moveFileTo(dest) && ! (r.file.copyFileTo(dest) && r.file.deleteFile())) return false;
        converted[item.file.getFullPathName()] = dest;
        return true;
    };
    const auto result = ProgressJob::run(tr(u8"サンプリングレートを変換中..."), [&](ProgressJob& job)
    {
        const auto& items = plan.getItems();
        const int n = (int) items.size();
        for (int i = 0; i < n && ! job.cancelled(); ++i)
        {
            const auto& item = items[(size_t) i];
            job.status(tr(u8"変換中: ") + item.file.getFileName() + " (" + juce::String(i + 1) + "/" + juce::String(n) + ")");
            const bool ok = convertOne(item, [&job, i, n](double p) { return job.progress((i + juce::jlimit(0.0, 1.0, p)) / (double) n); });
            if (! ok && item.usedByClip) failed.add(item.file.getFileName());
        }
        return true;
    });
    if (result == ProgressJob::Result::cancelled)
    {
        // 途中まで作ったファイルは使わずに片付け、プロジェクトは変えない
        for (auto& [path, f] : converted) f.deleteFile();
        return;
    }

    const int changed = timelineView.replaceClipFilesUndoable(converted, tr(u8"サンプリングレートを変換"));
    audioEngine.invalidatePlayback();
    scheduleWaveformRefresh();
    if (changed > 0)
        statusBar.setMessage(tr(u8"音声を {DEV} に変換しました (元のファイルは残っています)").replace("{DEV}", hz(targetSr)), 6000);
    if (! failed.isEmpty())
        Notice::warn(tr(u8"変換できなかったファイル"), tr(u8"以下のファイルは変換できませんでした。\n\n") + Notice::list(failed));
}
