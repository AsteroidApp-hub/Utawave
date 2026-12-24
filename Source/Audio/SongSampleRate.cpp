// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "SongSampleRate.h"
#include "AudioEngine.h"
#include "AudioFileImporter.h"
#include "KeyChange.h"
#include "SampleRateCheck.h"
#include "../AppSettings.h"
#include "../Localisation.h"
#include "../Tracks/TrackManager.h"
#include "../UI/Notice.h"
#include "../UI/ProgressJob.h"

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

// ── 調べる ──────────────────────────────────────────────────────────

double SongSampleRate::getDeviceRate() const
{
    if (auto* device = engine.getDeviceManager().getCurrentAudioDevice())
        if (const double rate = device->getCurrentSampleRate(); rate > 0.0) return rate;
    return settings.projectSampleRate;
}

std::vector<double> SongSampleRate::getMismatchedRates(double deviceRate)
{
    return SampleRateCheck::mismatchedRates(ratesOfClips(), deviceRate);
}

// クリップごとのレート (ファイルが無い / 読めないものは 0)
std::vector<double> SongSampleRate::ratesOfClips(FileRates* files)
{
    const auto rateOf = [this](const juce::File& f)
    {
        const auto path = f.getFullPathName();
        if (const auto known = knownRates.find(path); known != knownRates.end()) return known->second;
        if (! f.existsAsFile()) return 0.0;   // 覚えない (後から Audio フォルダに戻された時に拾えるように)
        const std::unique_ptr<juce::AudioFormatReader> reader { tracks.getFormatManager().createReaderFor(f) };
        return knownRates[path] = reader != nullptr ? juce::jmax(0.0, reader->sampleRate) : 0.0;   // 読めない形式も覚えて、毎秒開き直さない
    };
    FileRates found;
    std::vector<double> rates;
    tracks.forEachAudioClip([&](AudioClip& c)
    {
        const auto path = c.getFile().getFullPathName();
        auto it = found.find(path);
        if (it == found.end()) it = found.emplace(path, rateOf(c.getFile())).first;
        rates.push_back(it->second);
        return true;
    });
    if (files != nullptr) *files = std::move(found);
    return rates;
}

// ── 機器を合わせる ──────────────────────────────────────────────────

void SongSampleRate::matchDeviceToSong()
{
    auto& devices = engine.getDeviceManager();
    auto setup = devices.getAudioDeviceSetup();
    // 音声ファイルがあれば、そのレートを頼む。曲に保存されているレートは、以前に機器が別のレートで
    // 動いていた時のものに変わっていることがある (下で機器に合わせるため)
    const double inFiles = SampleRateCheck::dominantRate(ratesOfClips());
    const double wanted  = inFiles > 0.0 ? inFiles : settings.projectSampleRate;
    if (wanted > 0.0 && SampleRateCheck::differs(setup.sampleRate, wanted))   // 合っていれば触らない (設定し直すと一瞬途切れる)
    {
        setup.sampleRate = wanted;
        devices.setAudioDeviceSetup(setup, true);
    }

    // 頼んだレートで動けない機器もある (Windows の共有モードなど)。その時は曲のレートを機器に合わせる。
    // 録音 (機器のレート) と取り込み (曲のレートに変換) が食い違うと、音切れや速さのずれになるため
    double actual = devices.getAudioDeviceSetup().sampleRate;
    if (auto* device = devices.getCurrentAudioDevice(); device != nullptr && device->getCurrentSampleRate() > 0.0) actual = device->getCurrentSampleRate();
    if (actual > 0.0 && SampleRateCheck::differs(actual, settings.projectSampleRate))
    {
        settings.projectSampleRate = actual;
        engine.setAppSettings(settings);
    }
}

// ── 合わなかった時の案内 ────────────────────────────────────────────

void SongSampleRate::warnIfMismatched()
{
    if (asking) return;
    const double deviceRate = settings.projectSampleRate;   // matchDeviceToSong で、実際に動いているレートになっている
    if (deviceRate <= 0.0) return;
    if (leftAsIsAt > 0.0 && ! SampleRateCheck::differs(leftAsIsAt, deviceRate)) return;

    const auto rates = ratesOfClips();
    juce::StringArray fileRates;
    for (double r : SampleRateCheck::mismatchedRates(rates, deviceRate)) fileRates.add(hz(r));
    if (fileRates.isEmpty()) return;

    const auto fix = deviceFix(engine.getDeviceManager());
    const auto text = (tr(u8"このプロジェクトの音声ファイル ({FILE}) と、オーディオ機器の設定 ({DEV}) のサンプリングレートが一致していません。"
                          u8"このまま再生・書き出しすると、音程が変わり「バリバリ」というノイズが出ます。\n\n")
                       + fix.steps
                       + tr(u8"「{DEV} に変換」を選ぶと、音声ファイルを {DEV} に変換したコピーを作り、プロジェクトをそちらに切り替えます。"
                            u8"元のファイルは削除されず、取り消し (Undo) もできます。"))
                          .replace("{FILE}", fileRates.joinIntoString(", "))
                          .replace("{TARGET}", hz(SampleRateCheck::dominantRate(rates)))   // 機器を合わせる先
                          .replace("{DEV}", hz(deviceRate));

    // 待っている間に曲や機器が変わることがあるので、選ばれた時に照合し直す
    const juce::WeakReference<SongSampleRate> safe(this);
    const auto openSettings = [safe, ownPanel = fix.ownPanel]
    {
        if (safe == nullptr) return;
        safe->asking = false;
        if (! ownPanel) { openSystemSoundSettings(); return; }
        // ASIO は設定画面を閉じた時にはレートが変わっていることが多いので、その場で照合し直す
        if (auto* device = safe->engine.getDeviceManager().getCurrentAudioDevice()) device->showControlPanel();
        if (safe == nullptr) return;
        safe->matchDeviceToSong();
        safe->warnIfMismatched();
    };
    const auto leaveAsIs = [safe, deviceRate]
    {
        if (safe == nullptr) return;
        safe->asking     = false;
        safe->leftAsIsAt = deviceRate;
    };
    const auto convert = [safe, deviceRate, leaveAsIs]
    {
        if (safe == nullptr) return;
        if (SampleRateCheck::differs(deviceRate, safe->settings.projectSampleRate)) { leaveAsIs(); return; }
        safe->asking = false;
        safe->convertTo(deviceRate);
    };

    std::vector<Notice::Choice> choices;
    if (fix.openLabel.isNotEmpty()) choices.push_back({ fix.openLabel, openSettings });
    choices.push_back({ tr(u8"{DEV} に変換").replace("{DEV}", hz(deviceRate)), convert });
    choices.push_back({ tr(u8"変換しない"), leaveAsIs });
    const int last = (int) choices.size() - 1;
    asking = true;
    Notice::choose(Notice::Icon::WarningIcon, tr(u8"サンプリングレートが一致していません"), text, std::move(choices), last);
}

void SongSampleRate::openSystemSoundSettings()
{
   #if JUCE_WINDOWS
    // 「再生」「録音」タブから既定の形式 (サンプリングレート) を変えられる、従来のサウンドの画面
    juce::File::getSpecialLocation(juce::File::windowsSystemDirectory)
        .getChildFile("control.exe").startAsProcess("mmsys.cpl");
   #elif JUCE_MAC
    for (auto path : { "/System/Applications/Utilities/Audio MIDI Setup.app",
                       "/Applications/Utilities/Audio MIDI Setup.app" })
        if (const juce::File app(path); app.exists()) { app.startAsProcess(); return; }
   #endif
}

// ── 音声ファイルを変換する ──────────────────────────────────────────

void SongSampleRate::convertTo(double rate)
{
    if (rate <= 0.0 || ! prepareToConvert()) return;

    FileRates files;
    ratesOfClips(&files);
    ConversionPlan plan(tracks.getFormatManager(), rate);
    plan.addClipFiles(files);
    if (plan.getItems().empty()) return;
    tracks.forEachAudioClip([&](AudioClip& c)
    {
        if (const auto& stretch = c.getStretch(); stretch.isActive()) plan.addSource(stretch.source);
        return true;
    });

    // 変換 (ファイルの読み書きだけ) は別のスレッドで行い、クリップの差し替えはここに戻ってから 1 つの Undo にまとめる
    std::map<juce::String, juce::File> converted;   // 元のパス → 変換後
    juce::StringArray failed;
    const auto convertOne = [&](const ConversionPlan::Item& item, const std::function<bool(double)>& progress)
    {
        const auto r = importer.importFile(item.file, rate, settings.resampleOutputBits, progress);
        if (r.cancelled) return true;
        if (! r.success || ! r.wasResampled || ! r.file.existsAsFile()) return false;

        auto name = item.file.getFileNameWithoutExtension() + "_" + juce::String((int) std::llround(rate)) + "Hz.wav";
        // キー変更したファイルは、変換後の元の音の名前に「_pitch±N」を付ける
        if (const auto o = converted.find(item.original.getFullPathName()); o != converted.end())
            name = KeyChange::fileFor(o->second, KeyChange::originOf(item.file).semitones).getFileName();
        auto dest = audioFolder().getChildFile(juce::File::createLegalFileName(name));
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
        for (auto& [path, f] : converted) f.deleteFile();   // 途中まで作ったファイルは使わない。曲は変えない
        return;
    }

    if (replaceFiles(converted) > 0 && onStatus)
        onStatus(tr(u8"音声を {DEV} に変換しました (元のファイルは残っています)").replace("{DEV}", hz(rate)), 6000);
    if (! failed.isEmpty())
        Notice::warn(tr(u8"変換できなかったファイル"), tr(u8"以下のファイルは変換できませんでした。\n\n") + Notice::list(failed));
}
