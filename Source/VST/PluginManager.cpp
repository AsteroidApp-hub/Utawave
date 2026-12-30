// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "PluginManager.h"
#include "PluginScannerProcess.h"
#include "../Audio/builtin/BuiltInFactory.h"
#include "../Localisation.h"

// ─────────────────────────────────────────────────────────
// PluginManager::ScanThread
// ─────────────────────────────────────────────────────────
class PluginManager::ScanThread : public juce::Thread
{
public:
    ScanThread(PluginManager& pm,
               std::function<void(double, juce::String)> progress,
               std::function<void()> done)
        : juce::Thread("PluginScan"),
          owner(pm),
          progressCb(std::move(progress)),
          doneCb(std::move(done))
    {}

    ~ScanThread() override { stopThread(OutOfProcessPluginScanner::kStopTimeoutMs); }

    void run() override
    {
        auto& fmgr = owner.getFormatManager();

        // フォーマット毎にスキャン
        const int total = fmgr.getNumFormats();
        for (int fi = 0; fi < total && !threadShouldExit(); ++fi)
        {
            auto* fmt = fmgr.getFormat(fi);
            if (fmt == nullptr) continue;

            auto paths = owner.getSearchPathsForFormat(fmt->getName());
            juce::PluginDirectoryScanner scanner(owner.getKnownPluginListRW(),
                                                  *fmt,
                                                  paths,
                                                  /*recursive*/ true,
                                                  PluginManager::getDeadMansPedalFile());

            juce::String currentFile;
            while (!threadShouldExit())
            {
                if (progressCb)
                {
                    const double p = (double)fi / juce::jmax(1, total)
                                   + scanner.getProgress() / juce::jmax(1, total);
                    juce::MessageManager::callAsync(
                        [cb = progressCb, p, msg = scanner.getNextPluginFileThatWillBeScanned()]
                        { cb(p, msg); });
                }
                if (!scanner.scanNextFile(/*dontRescanIfAlreadyInList*/ true, currentFile))
                    break;
            }
        }

        owner.save();

        if (doneCb)
            juce::MessageManager::callAsync([cb = doneCb] { cb(); });
    }

private:
    PluginManager& owner;
    std::function<void(double, juce::String)> progressCb;
    std::function<void()>                     doneCb;
};

// ─────────────────────────────────────────────────────────
// PluginManager::AraRecheckThread
// ARA 対応の判定はこのバージョンから。以前のスキャンで登録済みの VST3 は全て「ARA 非対応」の
// 印のままなので、別プロセスで読み直して ARA 対応のものだけ印を付け直す (1 回だけ)。
// 通常スキャン (scanAndAddFile) と違い、読めなかったプラグインをブラックリストに入れない
// (以前は使えていたプラグインを消さない)。一覧の他の情報は変えない。
// ─────────────────────────────────────────────────────────
class PluginManager::AraRecheckThread : public juce::Thread
{
public:
    AraRecheckThread(PluginManager& pm, std::function<void(int, bool)> done)
        : juce::Thread("PluginAraRecheck"), owner(pm), doneCb(std::move(done)) {}
    ~AraRecheckThread() override { stopThread(OutOfProcessPluginScanner::kStopTimeoutMs); }

    void run() override
    {
        int found = 0;
        juce::AudioPluginFormat* vst3 = nullptr;
        auto& fmgr = owner.getFormatManager();
        for (int i = 0; i < fmgr.getNumFormats(); ++i)
            if (auto* f = fmgr.getFormat(i); f != nullptr && f->getName() == "VST3") vst3 = f;

        std::vector<juce::String> files;
        for (const auto& d : owner.getKnownPluginList().getTypes())
            if (d.pluginFormatName == "VST3" && ! d.hasARAExtension
                && std::find(files.begin(), files.end(), d.fileOrIdentifier) == files.end()
                && juce::File::isAbsolutePath(d.fileOrIdentifier)
                && juce::File(d.fileOrIdentifier).exists())
                files.push_back(d.fileOrIdentifier);

        for (const auto& file : files)
        {
            if (threadShouldExit() || vst3 == nullptr) break;
            juce::OwnedArray<juce::PluginDescription> result;
            if (owner.oopScanner != nullptr)
            {
                if (! owner.oopScanner->findPluginTypesFor(*vst3, result, file)) continue;
            }
            else
            {
                vst3->findAllTypesForFile(result, file);   // initialise 前 (テスト) はその場で読む
            }
            for (auto* r : result)
            {
                if (r == nullptr || ! r->hasARAExtension) continue;
                for (auto d : owner.getKnownPluginList().getTypes())
                    if (d.isDuplicateOf(*r) && ! d.hasARAExtension)
                    {
                        d.hasARAExtension = true;
                        owner.getKnownPluginListRW().addType(d);   // 同じ項目を置き換える
                        ++found;
                    }
            }
        }
        const bool completed = ! threadShouldExit() && vst3 != nullptr;
        if (owner.oopScanner) owner.oopScanner->scanFinished();   // 子プロセスを終了
        if (found > 0) owner.save();
        if (doneCb)
            juce::MessageManager::callAsync([cb = doneCb, found, completed] { cb(found, completed); });
    }

private:
    PluginManager& owner;
    std::function<void(int, bool)> doneCb;
};

// ─────────────────────────────────────────────────────────
// PluginManager
// ─────────────────────────────────────────────────────────
PluginManager::PluginManager() = default;
PluginManager::~PluginManager() { cancelScan(); }

void PluginManager::initialise()
{
    // VST3 のみ登録 (AU は JUCE_PLUGINHOST_AU=0 のためビルドに含まれない)。
    juce::addDefaultFormatsToManager(formatManager);

    settings();   // スキャンスレッドから読む前に、ここ (message thread) で作っておく
    load();

    // スキャン中のプラグイン読み込みを別プロセスへ隔離する (クラッシュ耐性)。
    // クラッシュ/ハングしたプラグインは KnownPluginList のブラックリストに入り
    // plugin_list.xml に永続化される (以後のスキャンでスキップ)
    auto scanner = std::make_unique<OutOfProcessPluginScanner>();
    oopScanner = scanner.get();
    knownList.setCustomScanner(std::move(scanner));
}

void PluginManager::startScan(std::function<void(double, juce::String)> progress,
                              std::function<void()> done)
{
    cancelScan();
    if (oopScanner) oopScanner->resetAbortFlag();
    scanThread = std::make_unique<ScanThread>(*this, std::move(progress), std::move(done));
    scanThread->startThread();
}

bool PluginManager::isScanning() const
{
    return scanThread != nullptr || externalScanActive.load()
        || (araRecheckThread != nullptr && araRecheckThread->isThreadRunning());
}

void PluginManager::startAraRecheck(std::function<void(int, bool)> done)
{
    cancelScan();
    if (oopScanner) oopScanner->resetAbortFlag();
    araRecheckThread = std::make_unique<AraRecheckThread>(*this, std::move(done));
    araRecheckThread->startThread(juce::Thread::Priority::background);
}

void PluginManager::cancelScan()
{
    if (araRecheckThread)
    {
        araRecheckThread->signalThreadShouldExit();
        if (oopScanner) oopScanner->abortScan();
        araRecheckThread->stopThread(OutOfProcessPluginScanner::kStopTimeoutMs);
        araRecheckThread.reset();
        if (oopScanner) { oopScanner->scanFinished(); oopScanner->resetAbortFlag(); }
    }
    if (scanThread)
    {
        scanThread->signalThreadShouldExit();
        // 別プロセススキャナの応答待ちブロックを起こす (50ms 以内に空結果で抜ける)。
        // これをしないと子プロセスのスキャンが終わるまで stopThread が待たされる
        if (oopScanner) oopScanner->abortScan();
        scanThread->stopThread(OutOfProcessPluginScanner::kStopTimeoutMs);
        scanThread.reset();
        if (oopScanner) oopScanner->scanFinished();
    }
}

void PluginManager::abortOutOfProcessScan()
{
    if (oopScanner) oopScanner->abortScan();
}

void PluginManager::resetOutOfProcessScanAbortFlag()
{
    if (oopScanner) oopScanner->resetAbortFlag();
}

void PluginManager::prepareFullRescan()
{
    knownList.clearBlacklistedFiles();
    getDeadMansPedalFile().deleteFile();   // 残っていると、スキャンの始めにまた除外へ入る
    for (const auto& d : knownList.getTypes())
        if (juce::File::isAbsolutePath(d.fileOrIdentifier) && ! juce::File(d.fileOrIdentifier).exists())
            knownList.removeType(d);
}

juce::StringArray PluginManager::getSkippedPluginNames() const
{
    juce::StringArray names;
    for (const auto& id : knownList.getBlacklistedFiles())
        if (juce::File::isAbsolutePath(id) && juce::File(id).exists())
            names.add(juce::File(id).getFileNameWithoutExtension());
    return names;
}

std::unique_ptr<juce::AudioPluginInstance> PluginManager::createInstance(const juce::PluginDescription& desc, double sampleRate,
                                                                        int blockSize, juce::String& error, const juce::MemoryBlock* state)
{
    // 作成や設定の読み込みで C++ 例外を投げるプラグインがある。受け止めないとアプリごと終了し、
    // その曲を開くたびに落ちる
    try
    {
        auto plugin = BuiltInFactory::isBuiltInFormat(desc.pluginFormatName) ? BuiltInFactory::create(desc.fileOrIdentifier)
                                                                             : formatManager.createPluginInstance(desc, sampleRate, blockSize, error);
        if (plugin != nullptr && state != nullptr && state->getSize() > 0)
            plugin->setStateInformation(state->getData(), (int) state->getSize());
        return plugin;
    }
    catch (...) { error = tr(u8"プラグイン内部でエラーが発生しました"); }
    return nullptr;
}

void PluginManager::save()
{
    auto xml = knownList.createXml();
    if (!xml) return;

    // アトミック保存: tmp に書いてから replaceFileIn で差し替える。
    // 書き込み中クラッシュで plugin_list.xml が破損して次回起動時に
    // 全プラグイン再スキャンになるのを防ぐ。
    const auto dst = getStoreFile();
    auto tmp = dst.getSiblingFile(dst.getFileName() + ".tmp");
    tmp.deleteFile();
    if (!xml->writeTo(tmp))
    {
        tmp.deleteFile();
        return;
    }
    if (dst.existsAsFile())
    {
        if (!tmp.replaceFileIn(dst))
            tmp.deleteFile();
    }
    else
    {
        if (!tmp.moveFileTo(dst))
            tmp.deleteFile();
    }
}

void PluginManager::load()
{
    auto xml = juce::XmlDocument::parse(getStoreFile());
    if (xml != nullptr)
        knownList.recreateFromXml(*xml);
}

juce::FileSearchPath PluginManager::getDefaultSearchPathsForFormat(const juce::String& formatName) const
{
    for (int i = 0; i < formatManager.getNumFormats(); ++i)
    {
        if (auto* fmt = formatManager.getFormat(i); fmt && fmt->getName() == formatName)
            return fmt->getDefaultLocationsToSearch();
    }
    return {};
}

juce::FileSearchPath PluginManager::getSearchPathsForFormat(const juce::String& formatName) const
{
    const auto stored = settings().getValue("scanPaths." + formatName);
    if (stored.isNotEmpty())
        return juce::FileSearchPath(stored);
    return getDefaultSearchPathsForFormat(formatName);
}

void PluginManager::setSearchPathsForFormat(const juce::String& formatName, const juce::FileSearchPath& p)
{
    settings().setValue("scanPaths." + formatName, p.toString());
    settings().saveIfNeeded();
}

// スキャンする場所の設定。プラグイン一覧 (plugin_list.xml) とは別のファイルに置く。以前は同じファイルに
// 書いていて、場所を追加すると一覧が消え、次のスキャンで一覧を保存すると追加した場所が消えていた
juce::PropertiesFile& PluginManager::settings() const
{
    if (props == nullptr)
    {
        const auto file = getStoreFile().getSiblingFile("plugin_settings.xml");
        // 以前の版で一覧のファイルが設定で上書きされたままなら、追加した場所を引き継ぐ
        if (! file.existsAsFile())
            if (auto xml = juce::XmlDocument::parse(getStoreFile()); xml != nullptr && xml->hasTagName("PROPERTIES"))
                getStoreFile().copyFileTo(file);
        juce::PropertiesFile::Options o;
        o.applicationName     = "Utawave";
        o.filenameSuffix      = "xml";
        o.folderName          = "Utawave";
        o.osxLibrarySubFolder = "Application Support";
        props = std::make_unique<juce::PropertiesFile>(file, o);
    }
    return *props;
}

namespace { juce::File& storeOverride() { static juce::File f; return f; } }
void PluginManager::setStoreFileOverrideForTests(const juce::File& f) { storeOverride() = f; }

juce::File PluginManager::getStoreFile()
{
    if (storeOverride() != juce::File()) return storeOverride();
    auto root = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                    .getChildFile("Utawave");
    root.createDirectory();
    return root.getChildFile("plugin_list.xml");
}

juce::File PluginManager::getDeadMansPedalFile()
{
    return getStoreFile().getSiblingFile("plugin_crash.txt");
}
