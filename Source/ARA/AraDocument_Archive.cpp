// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 編集データの出し入れ: 保存データを作る / 戻す / 別のトラックへ移したクリップに編集を引き継ぐ

#include "AraDocument.h"

#if UTAWAVE_ARA_ENABLED && JUCE_PLUGINHOST_ARA
#include "../Tracks/Track.h"
#include "../Tracks/TrackManager.h"
#include <optional>

namespace
{
// プラグインから取り出す範囲 (渡した一覧を指すので、使い終わるまで一覧を残しておく。下の restoreFilter も同じ)
ARA::ARAStoreObjectsFilter storeFilter(bool wholeSong, const std::vector<ARA::ARAAudioSourceRef>& sources,
                                       const std::vector<ARA::ARAAudioModificationRef>& mods)
{
    auto f = juce::makeARASizedStruct(&ARA::ARAStoreObjectsFilter::audioModificationRefs);
    f.documentData = wholeSong ? ARA::kARATrue : ARA::kARAFalse;
    f.audioSourceRefsCount       = (ARA::ARASize) sources.size();
    f.audioSourceRefs            = sources.empty() ? nullptr : sources.data();
    f.audioModificationRefsCount = (ARA::ARASize) mods.size();
    f.audioModificationRefs      = mods.empty() ? nullptr : mods.data();
    return f;
}

// プラグインへ戻す範囲。修正は、保存した時と別の名前のものへも戻せる
using Names = std::vector<const char*>;
ARA::ARARestoreObjectsFilter restoreFilter(bool wholeSong, const Names& sources, const Names& savedMods, const Names& currentMods)
{
    auto f = juce::makeARASizedStruct(&ARA::ARARestoreObjectsFilter::audioModificationCurrentIDs);
    f.documentData = wholeSong ? ARA::kARATrue : ARA::kARAFalse;
    f.audioSourceIDsCount         = (ARA::ARASize) sources.size();
    f.audioSourceArchiveIDs       = sources.empty() ? nullptr : sources.data();
    f.audioSourceCurrentIDs       = f.audioSourceArchiveIDs;
    f.audioModificationIDsCount   = (ARA::ARASize) savedMods.size();
    f.audioModificationArchiveIDs = savedMods.empty() ? nullptr : savedMods.data();
    f.audioModificationCurrentIDs = currentMods.empty() ? nullptr : currentMods.data();
    return f;
}
}

void forEachAraClip(TrackManager& tm, const juce::String& pluginId, const std::function<void(Track&, AudioClip&)>& fn)
{
    for (int ti = 0; ti < tm.getTrackCount(); ++ti)
        if (auto* t = tm.getTrack(ti))
            for (int li = 0; li < t->getLaneCount(); ++li)
                if (auto* lane = t->getLane(li))
                    for (auto& c : lane->clips)
                        if (c->getAra().pluginId == pluginId) fn(*t, *c);
}

// 曲にあるクリップが使う修正 (modKey → 保存データに書く名前)。鳴らしていないレーンの編集も保存から
// 漏らさないため、プラグインへ渡した範囲ではなくクリップを見る
std::map<juce::String, std::string> AraDocument::modsInProject() const
{
    std::map<juce::String, std::string> out;
    forEachAraClip(tm, desc.createIdentifierString(), [&](Track& t, AudioClip& c)
    {
        if (t.getAraUid().isNotEmpty()) out[modKey(t.getAraUid(), c.getFile())] = modPid(t.getAraUid(), c.getFile());
    });
    return out;
}

void AraDocument::setSavedEdits(AraArchiveFile::Contents&& c)
{
    saved         = std::move(c.entries);
    untouchedFile = std::move(c.raw);
}

// この修正を戻せる保存データが、まだ残っているか
bool AraDocument::hasSavedEdit(const std::string& pid) const
{
    return handledMods.count(pid) == 0
        && std::any_of(saved.begin(), saved.end(), [&](const auto& e) { return ! e.hasMeta || e.modIds.count(pid) != 0; });
}

//==============================================================================
// 曲全体の保存データを、一度に渡して戻す (編集の外で呼ぶ)。プラグインは名前の合うものをすべて戻すので、
// 戻さないものは、その間だけ別の名前にしておく。
// 戻す音声を使っているのに、ここで戻さない修正は、編集が消えて初めの状態になる (addModsOfHiddenTakes で全部そろえておく)
void AraDocument::restoreAtOnce(juce::MemoryBlock& data, const std::set<Modification*>& wanted)
{
    std::set<AraAudioFile*> wantedSources;
    for (auto* m : wanted) wantedSources.insert(m->source);

    const auto hideOthers = [&](bool hide)
    {
        const std::string prefix = hide ? "-" : "";
        const juce::ARAEditGuard g(controller());
        for (auto& [path, s] : sources)
            if (wantedSources.count(s.get()) == 0) s->source->update(sourceProperties(*s, prefix + s->pid));
        for (auto& [key, m] : mods)
            if (wanted.count(m.get()) == 0) m->mod->update(modProperties(*m, prefix + m->pid));
    };
    hideOthers(true);
    const auto from = AraRef::to<ARA::ARAArchiveReaderHostRef>(&data);
    if (controller().beginRestoringDocumentFromArchive(from)) controller().endRestoringDocumentFromArchive(from);
    hideOthers(false);
}

// 載せた音声を使う、鳴らしていないテイクの修正も作っておく。後から 1 つだけ戻すと、同じ音声のほかの編集が消えるため
void AraDocument::addModsOfHiddenTakes()
{
    const juce::ARAEditGuard g(controller());
    forEachAraClip(tm, desc.createIdentifierString(), [&](Track& t, AudioClip& c)
    {
        const auto source = sources.find(c.getFile().getFullPathName());
        if (source != sources.end() && t.getAraUid().isNotEmpty() && hasSavedEdit(modPid(t.getAraUid(), c.getFile())))
            modificationFor(t.getAraUid(), *source->second);
    });
}

//==============================================================================
// 曲のクリップが使う編集だけを、ファイルの形にする (消したクリップの分は書かない = ファイルが膨らまない)。
// プラグインに載っていない編集 (鳴らしていないテイク・音声が見つからないクリップ) は、読み込んだ保存データを
// 預かり分として一緒に残す
bool AraDocument::store(juce::MemoryBlock& out)
{
    out.reset();
    const auto wanted = modsInProject();
    if (wanted.empty()) return true;
    if (! untouchedFile.isEmpty()) { out = untouchedFile; return true; }   // 読み込んだばかりで、まだ渡していない

    std::vector<ARA::ARAAudioModificationRef> modRefs;
    std::vector<ARA::ARAAudioSourceRef>       sourceRefs;
    std::map<std::string, juce::int64>        signatures;
    std::set<std::string>   modIds, missing;
    std::set<AraAudioFile*> seen;
    for (auto& [key, pid] : wanted)
    {
        const auto it = mods.find(key);
        if (it == mods.end())
        {
            if (handledMods.count(pid) == 0) missing.insert(pid);
            continue;
        }
        const auto& m = *it->second;
        modRefs.push_back(m.mod->getPluginRef());
        modIds.insert(m.pid);
        signatures[m.source->pid] = m.source->signature;
        if (seen.insert(m.source).second) sourceRefs.push_back(m.source->source->getPluginRef());
    }

    std::vector<juce::MemoryBlock> cores;
    if (! modRefs.empty())
    {
        const auto filter = storeFilter(true, sourceRefs, modRefs);
        juce::MemoryOutputStream data;
        const auto to = AraRef::to<ARA::ARAArchiveWriterHostRef>(&data);
        if (! (canStoreParts() ? controller().storeObjectsToArchive(to, &filter) : controller().storeDocumentToArchive(to))) return false;
        cores.push_back(AraArchiveFile::writeCore(desc.createIdentifierString(), archiveIdOfPlugin(), signatures, modIds, data.getMemoryBlock()));
    }
    for (auto& c : AraArchiveFile::coresToKeep(saved, missing)) cores.push_back(c);
    out = AraArchiveFile::combine(cores);
    return true;
}

std::vector<AraDocument::Modification*> AraDocument::modsWaitingForEdits()
{
    std::vector<Modification*> waiting;
    for (auto& [key, m] : mods)
        if (handledMods.count(m->pid) == 0) waiting.push_back(m.get());
    return waiting;
}

//==============================================================================
// 保存データをプラグインへ戻す。対象は、まだ渡していない修正だけ (渡し終えた修正に古い内容を重ねない)。
// 音声の中身が保存した時と違うものは戻さない (上書きされたファイルに、古い解析と編集を当てない)
void AraDocument::restoreSavedEdits()
{
    if (saved.empty() || modsWaitingForEdits().empty()) return;
    if (! canStoreParts()) addModsOfHiddenTakes();
    const auto waiting = modsWaitingForEdits();

    const bool first = ! untouchedFile.isEmpty();
    bool stale = false;
    {
        std::optional<juce::ARAEditGuard> editing;
        if (canStoreParts()) editing.emplace(controller());
        auto left = waiting;
        for (auto& entry : saved)
        {
            const bool isMain = first && &entry == &saved.front();   // 開いた直後の本体は、曲全体のデータも渡す
            if (! entry.hasMeta && ! first) continue;                // 中身の一覧が無い古い形式は、最初の 1 回だけ

            bool complete = true;
            Names sourceNames, modNames;
            std::set<AraAudioFile*> seen;
            std::set<Modification*> modsHere;
            std::vector<Modification*> rest;
            for (auto* m : left)
            {
                const bool inEntry = ! entry.hasMeta || entry.modIds.count(m->pid) != 0;
                const auto sig     = entry.sourceSigs.find(m->source->pid);
                const bool sameSound = ! entry.hasMeta || (sig != entry.sourceSigs.end() && sig->second == m->source->signature);
                if (inEntry && ! sameSound) complete = false;
                if (! inEntry || ! sameSound) { rest.push_back(m); continue; }

                modNames.push_back(m->pid.c_str());
                modsHere.insert(m);
                if (handledSources.count(m->source->pid) == 0 && seen.insert(m->source).second)
                    sourceNames.push_back(m->source->pid.c_str());
            }
            stale = stale || ! complete;
            if (modNames.empty() && ! isMain) continue;

            const auto filter = restoreFilter(isMain, sourceNames, modNames, modNames);
            archiving->archiveId = entry.archiveId;
            if (canStoreParts())
                controller().restoreObjectsFromArchive(AraRef::to<ARA::ARAArchiveReaderHostRef>(&entry.data),
                                                       isMain && complete ? nullptr : &filter);
            else if (! modsHere.empty())
                restoreAtOnce(entry.data, modsHere);
            AraStats::get().archiveRestores++;
            left = std::move(rest);
        }
    }
    archiving->archiveId.clear();
    if (stale) AraStats::get().staleSourcesSkipped++;

    for (auto* m : waiting)
    {
        handledMods.insert(m->pid);
        handledSources.insert(m->source->pid);
    }
    untouchedFile.reset();
    // 全部渡し終えた保存データは手放す (中身の一覧が無い古い形式も)
    saved.erase(std::remove_if(saved.begin(), saved.end(), [&](const auto& e)
    {
        return std::all_of(e.modIds.begin(), e.modIds.end(), [&](const auto& id) { return handledMods.count(id) != 0; });
    }), saved.end());
}

//==============================================================================
// 別のトラックから移した / コピーしたクリップ: 元のトラックの同じファイルの修正を引き継ぐ (以後は別々に直せる)。
// syncRegions の前 (編集の外) に取り出しておき、modificationFor が applyCopiedEdit で渡す
void AraDocument::copyEditsFromOtherTracks(TrackState& ts, const ClipList& clips)
{
    if (! canStoreParts()) return;   // modificationFor が modToClone から複製する
    for (auto* c : clips)
    {
        const auto key = modKey(ts.uid, c->getFile());
        if (mods.count(key) != 0 || copiedEdits.count(key) != 0) continue;
        if (hasSavedEdit(modPid(ts.uid, c->getFile()))) continue;   // 保存データから戻す方に任せる
        const auto from = std::find_if(mods.begin(), mods.end(), [&](const auto& m) { return m.second->source->file == c->getFile(); });
        if (from == mods.end()) continue;

        const std::vector<ARA::ARAAudioModificationRef> ref { from->second->mod->getPluginRef() };
        const auto filter = storeFilter(false, {}, ref);
        juce::MemoryOutputStream out;
        if (! controller().storeObjectsToArchive(AraRef::to<ARA::ARAArchiveWriterHostRef>(&out), &filter) || out.getDataSize() == 0)
        {
            AraStats::get().cloneFailures++;
            continue;
        }
        AraStats::get().clonesStored++;
        copiedEdits[key] = { out.getMemoryBlock(), from->second->pid };
    }
}

void AraDocument::applyCopiedEdit(const juce::String& key, Modification& to)
{
    const auto it = copiedEdits.find(key);
    if (it == copiedEdits.end()) return;
    const Names from { it->second.fromPid.c_str() }, now { to.pid.c_str() };
    const auto filter = restoreFilter(false, {}, from, now);
    archiving->archiveId = archiveIdOfPlugin().toStdString();
    const bool ok = controller().restoreObjectsFromArchive(AraRef::to<ARA::ARAArchiveReaderHostRef>(&it->second.data), &filter);
    archiving->archiveId.clear();
    (ok ? AraStats::get().clonesRestored : AraStats::get().cloneFailures)++;
    copiedEdits.erase(it);
}

// 部分ごとの保存ができないプラグインで、別のトラックから移した / コピーしたクリップが引き継ぐ修正
AraDocument::Modification* AraDocument::modToClone(const std::string& pid, const AraAudioFile& source)
{
    if (canStoreParts() || hasSavedEdit(pid)) return nullptr;
    const auto from = std::find_if(mods.begin(), mods.end(), [&](const auto& m) { return m.second->source == &source; });
    return from != mods.end() ? from->second.get() : nullptr;
}
#endif
