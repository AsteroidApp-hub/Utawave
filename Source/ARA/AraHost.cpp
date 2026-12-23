// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "AraHost.h"

#if UTAWAVE_ARA_ENABLED && JUCE_PLUGINHOST_ARA
#include "AraDocument.h"
#include "../Localisation.h"
#include "../Tracks/Track.h"
#include "../Tracks/TrackManager.h"
#include "../VST/PluginManager.h"
#include <optional>

//==============================================================================
struct AraHost::Impl
{
    using Clips = std::map<juce::String, std::map<Track*, AraDocument::ClipList>>;   // プラグイン → トラック → クリップ

    AraHost&       owner;
    PluginManager& pm;
    TrackManager&  tm;
    std::map<juce::String, std::unique_ptr<AraDocument>> docs;             // プラグインごとに 1 つ
    std::map<juce::String, AraArchiveFile::Contents>     pendingEdits;     // 読み込んだ保存データ。docs ができた時に渡す
    std::set<juce::String> failedPlugins;                                  // 失敗を知らせたプラグイン (同期のたびに試さない)
    std::shared_ptr<TransportRequests> transport = std::make_shared<TransportRequests>();

    Impl(AraHost& o, PluginManager& p, TrackManager& t) : owner(o), pm(p), tm(t) {}
    ~Impl() { closeAll(); }

    void closeAll()
    {
        auto closing = std::move(docs);   // 片付けの途中で呼び戻されても、消えかけのものに触れない
        docs.clear();
        failedPlugins.clear();
        closing.clear();
    }

    std::optional<juce::PluginDescription> find(const juce::String& pluginId) const
    {
        for (const auto& d : pm.getKnownPluginList().getTypes())
            if (d.createIdentifierString() == pluginId) return d;
        return std::nullopt;
    }

    void fail(const juce::String& pluginId, const juce::String& why)
    {
        if (failedPlugins.insert(pluginId).second && owner.onError) owner.onError(why);
    }

    std::unique_ptr<juce::AudioPluginInstance> load(const juce::PluginDescription& desc, double sampleRate, int blockSize, juce::String& error)
    {
        juce::String detail;
        auto instance = pm.createInstance(desc, sampleRate, blockSize, detail);
        if (instance == nullptr) error = tr(u8"ARA プラグインを読み込めませんでした: ") + desc.name;
        return instance;
    }

    // ── 同期 ──
    // 今鳴らしているレーンの ARA クリップ。1 つのトラックで使えるプラグインは 1 種類 (最初に見つかったもの)
    Clips wantedClips() const
    {
        Clips out;
        for (int i = 0; i < tm.getTrackCount(); ++i)
        {
            auto* t = tm.getTrack(i);
            if (t == nullptr || ! t->isAudioTrack()) continue;
            const auto* lane = t->getLane(t->getPlayLaneIndex());
            if (lane == nullptr) continue;
            juce::String plugin;
            for (auto& c : lane->clips)
            {
                const auto& ara = c->getAra();
                if (! ara.isActive()) continue;
                if (plugin.isEmpty()) plugin = ara.pluginId;
                if (ara.pluginId == plugin) out[plugin][t].push_back(c.get());
            }
        }
        return out;
    }

    // このプラグインの AraDocument。初めてなら作る (作るのに使ったプラグインは、最初のトラックで使うよう first へ返す)
    AraDocument* documentFor(const juce::String& pluginId, double sampleRate, int blockSize, std::unique_ptr<juce::AudioPluginInstance>& first)
    {
        if (auto it = docs.find(pluginId); it != docs.end()) return it->second.get();
        if (failedPlugins.count(pluginId) != 0) return nullptr;

        const auto desc = find(pluginId);
        juce::String error = desc.has_value() ? juce::String()
                                              : tr(u8"ARA プラグインが見つかりません。プラグインの管理で「全て再スキャン」してください。");
        if (desc.has_value()) first = load(*desc, sampleRate, blockSize, error);
        std::unique_ptr<AraDocument> doc;
        if (first != nullptr)
            doc = AraDocument::create(tm, *desc, *first,
                                      { [this](auto* p) { if (owner.onInstanceWillBeDestroyed) owner.onInstanceWillBeDestroyed(p); },
                                        [this] { if (owner.onEdited) owner.onEdited(); } },
                                      transport, error);
        if (doc == nullptr)
        {
            first.reset();
            fail(pluginId, error);
            return nullptr;
        }
        if (auto it = pendingEdits.find(pluginId); it != pendingEdits.end())
        {
            doc->setSavedEdits(std::move(it->second));
            pendingEdits.erase(it);
        }
        return docs.emplace(pluginId, std::move(doc)).first->second.get();
    }

    bool addTrack(const juce::String& pluginId, AraDocument& doc, Track* track, std::unique_ptr<juce::AudioPluginInstance> instance,
                  double sampleRate, int blockSize)
    {
        if (failedPlugins.count(pluginId) != 0) return false;
        juce::String error;
        if (instance == nullptr) instance = load(doc.getDescription(), sampleRate, blockSize, error);
        if (instance != nullptr)
        {
            if (doc.addTrack(track, std::move(instance))) return true;
            error = tr(u8"ARA の初期化に失敗しました: ") + doc.getDescription().name;
        }
        fail(pluginId, error);
        return false;
    }

    bool sync(const AppSettings& settings, double sampleRate, int blockSize)
    {
        const auto wanted = wantedClips();
        bool changed = false;
        for (auto& [id, doc] : docs)
        {
            const auto it = wanted.find(id);
            if (doc->removeTracksExcept(it != wanted.end() ? it->second : std::map<Track*, AraDocument::ClipList>())) changed = true;
        }
        for (auto& [id, clipsOf] : wanted)
        {
            std::unique_ptr<juce::AudioPluginInstance> first;
            auto* doc = documentFor(id, sampleRate, blockSize, first);
            if (doc == nullptr) continue;
            doc->beginSync(settings);
            for (auto& [track, clips] : clipsOf)
            {
                if (! doc->hasTrack(track))
                {
                    if (! addTrack(id, *doc, track, std::move(first), sampleRate, blockSize)) continue;
                    changed = true;
                }
                if (doc->syncTrack(track, clips)) changed = true;
            }
            doc->endSync();
        }
        return changed;
    }

    // ── 保存 ──
    bool isUsed(const juce::String& pluginId) const
    {
        bool used = false;
        forEachAraClip(tm, pluginId, [&](Track&, AudioClip&) { used = true; });
        return used;
    }

    bool save(const juce::File& dir)
    {
        AraArchiveFile::Folder folder(dir);
        for (auto& [id, doc] : docs)
        {
            juce::MemoryBlock bytes;
            if (! doc->store(bytes))   folder.failed(id);
            else if (! bytes.isEmpty()) folder.write(id, bytes);
        }
        // プラグインを読み込めなかった等で、まだ渡していない保存データも、使うクリップがある限り書き戻す
        for (auto& [id, c] : pendingEdits)
            if (! folder.has(id) && ! c.raw.isEmpty() && isUsed(id)) folder.write(id, c.raw);
        return folder.finish();
    }

    void prepareForFileMove()
    {
        std::map<juce::String, AraArchiveFile::Contents> edits;
        for (auto& [id, doc] : docs)
        {
            juce::MemoryBlock bytes;
            AraArchiveFile::Contents c;
            if (doc->store(bytes) && AraArchiveFile::parse(bytes, c)) edits[id] = std::move(c);
        }
        if (docs.empty()) return;
        closeAll();
        for (auto& [id, c] : edits) pendingEdits[id] = std::move(c);
    }

    // ── 1 クリップの書き出し ──
    bool render(Track* t, AudioClip* c, const juce::File& file, double sampleRate, int blockSize, juce::String& error)
    {
        const auto it = std::find_if(docs.begin(), docs.end(), [&](const auto& d) { return d.second->hasClip(t, c); });
        if (it == docs.end())
        {
            error = tr(u8"ARA の準備ができていません。少し待ってからもう一度お試しください。");
            return false;
        }
        auto& doc = *it->second;
        if (doc.isAnalysisPending(t, c))
        {
            error = tr(u8"ARA プラグインの解析が終わっていません。少し待ってからもう一度お試しください。");
            return false;
        }
        const auto plugin = load(doc.getDescription(), sampleRate, blockSize, error);
        return plugin != nullptr && doc.render(t, c, *plugin, file, sampleRate, blockSize, error);
    }
};

//==============================================================================
namespace
{
// 音の機器が止まっている間は、レートなどが 0 で来る
double usableRate(double sr) { return sr > 0.0 ? sr : 48000.0; }
int    usableBlock(int n)    { return n > 0 ? n : 512; }
}

AraHost::AraHost(PluginManager& p, TrackManager& t) : impl(std::make_unique<Impl>(*this, p, t)) {}
AraHost::~AraHost() = default;
bool AraHost::isCompiledIn() { return true; }

std::vector<AraHost::PluginChoice> AraHost::getAraPlugins() const
{
    std::vector<PluginChoice> out;
    for (const auto& d : impl->pm.getKnownPluginList().getTypes())
        if (d.hasARAExtension)
            out.push_back({ d.createIdentifierString(), d.name });
    return out;
}

juce::String AraHost::getPluginName(const juce::String& pluginId) const
{
    const auto d = impl->find(pluginId);
    return d.has_value() ? d->name : juce::String("ARA");
}

bool AraHost::sync(const AppSettings& s, double sr, int bs) { return impl->sync(s, usableRate(sr), usableBlock(bs)); }
void AraHost::setTransportRequests(TransportRequests r)     { *impl->transport = std::move(r); }
void AraHost::clear()                                       { impl->closeAll(); impl->pendingEdits.clear(); }
bool AraHost::saveArchives(const juce::File& d)             { return impl->save(d); }
void AraHost::loadArchives(const juce::File& d)             { impl->pendingEdits = AraArchiveFile::Folder(d).load(); }
void AraHost::prepareForFileMove()                          { impl->prepareForFileMove(); }

juce::AudioPluginInstance* AraHost::getEditorInstance(Track* t)
{
    for (auto& [id, doc] : impl->docs)
        if (auto* p = doc->getInstance(t)) return p;
    return nullptr;
}

void AraHost::selectForEditor(Track* t, AudioClip* c)
{
    for (auto& [id, doc] : impl->docs) doc->selectForEditor(t, c);
}

bool AraHost::isAnalysisPending()
{
    return std::any_of(impl->docs.begin(), impl->docs.end(), [](const auto& d) { return d.second->isAnalysisPending(); });
}

std::map<juce::String, float> AraHost::getAnalysingFiles()
{
    std::map<juce::String, float> out;
    for (auto& [id, doc] : impl->docs) doc->addAnalysingFiles(out);
    return out;
}

juce::StringArray AraHost::takeFailedPlugins()
{
    juce::StringArray out;
    for (auto& [id, doc] : impl->docs) doc->addFailedTracks(out);
    return out;
}

bool AraHost::renderClipToFile(Track* t, AudioClip* c, const juce::File& f, double sr, int bs, juce::String& err)
{
    return impl->render(t, c, f, usableRate(sr), usableBlock(bs), err);
}

juce::String AraHost::getDebugStatus()
{
    const auto& st = AraStats::get();
    juce::String out;
    out << "readers=" << st.readersCreated.load() << " openFail=" << st.readerOpenFailures.load()
        << " reads=" << st.reads.load() << " readFail=" << st.readFailures.load()
        << " clonesStored=" << st.clonesStored.load() << " clonesRestored=" << st.clonesRestored.load()
        << " cloneFail=" << st.cloneFailures.load()
        << " archiveRestores=" << st.archiveRestores.load() << " staleSkipped=" << st.staleSourcesSkipped.load();
    for (auto& [id, doc] : impl->docs) out << doc->describe();
    return out;
}

#else // ── ARA 無しビルド ──────────────────────────────────────────────────

struct AraHost::Impl {};
AraHost::AraHost(PluginManager&, TrackManager&) {}
AraHost::~AraHost() = default;
bool AraHost::isCompiledIn() { return false; }
std::vector<AraHost::PluginChoice> AraHost::getAraPlugins() const { return {}; }
juce::String AraHost::getPluginName(const juce::String&) const { return {}; }
bool AraHost::sync(const AppSettings&, double, int) { return false; }
void AraHost::setTransportRequests(TransportRequests) {}
juce::AudioPluginInstance* AraHost::getEditorInstance(Track*) { return nullptr; }
void AraHost::selectForEditor(Track*, AudioClip*) {}
juce::String AraHost::getDebugStatus() { return {}; }
void AraHost::clear() {}
bool AraHost::saveArchives(const juce::File&) { return true; }
void AraHost::prepareForFileMove() {}
void AraHost::loadArchives(const juce::File&) {}
bool AraHost::isAnalysisPending() { return false; }
std::map<juce::String, float> AraHost::getAnalysingFiles() { return {}; }
juce::StringArray AraHost::takeFailedPlugins() { return {}; }
bool AraHost::renderClipToFile(Track*, AudioClip*, const juce::File&, double, int, juce::String& err)
{
    err = "ARA is not available in this build";
    return false;
}

#endif
