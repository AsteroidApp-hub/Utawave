// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "TrackManager.h"
#include "ClipState.h"
#include "../Localisation.h"
#include <algorithm>
#include <set>

TrackManager::TrackManager(juce::AudioFormatManager& fmt)
    : formatManager(fmt)
{
    // 波形の作成を並行させるスレッド数 (コア数 - 2・最大 4)。2 未満なら本体のスレッドだけで作る
    const int n = juce::jlimit(0, 4, juce::SystemStats::getNumCpus() - 2);
    if (n >= 2)
    {
        std::vector<juce::AudioThumbnailCache*> ptrs;
        for (int i = 0; i < n; ++i)
        {
            thumbShards.push_back(std::make_unique<ThumbnailShardCache>(thumbnailCache));
            ptrs.push_back(thumbShards.back().get());
        }
        AudioClip::registerThumbnailShards(thumbnailCache, std::move(ptrs));
    }
}

TrackManager::~TrackManager()
{
    AudioClip::unregisterThumbnailShards(thumbnailCache);
}

juce::MemoryBlock TrackManager::usedThumbnailData()
{
    std::set<juce::String> files;
    forEachAudioClip([&](AudioClip& c) { files.insert(c.getFile().getFullPathName()); return true; });
    std::set<juce::int64> used;
    for (auto& f : files) used.insert(contentHashForFile(juce::File(f)));

    juce::MemoryBlock all;
    { juce::MemoryOutputStream out(all, false); thumbnailCache.writeToStream(out); }
    // 形式は isThumbnailCacheDataValid を参照: 見出し(4) 件数(4) { hash(8) 長さ(8) 波形データ }
    juce::MemoryInputStream in(all, false);
    juce::MemoryOutputStream kept;
    const int magic = in.readInt(), count = in.readInt();
    int n = 0;
    for (int i = 0; i < count; ++i)
    {
        const auto start = in.getPosition();
        const auto hash = in.readInt64(), length = in.readInt64();
        in.skipNextBytes(length);
        if (used.count(hash) == 0) continue;
        kept.write(static_cast<const char*>(all.getData()) + start, (size_t) (in.getPosition() - start));
        ++n;
    }
    juce::MemoryOutputStream out;
    out.preallocate(kept.getDataSize() + 8);
    out.writeInt(magic); out.writeInt(n);
    out.write(kept.getData(), kept.getDataSize());
    return out.getMemoryBlock();
}

// 新しいトラックを入れる位置。insertAfter の直後 (範囲外は末尾)。フォルダの子の間には割り込ませず、
// そのフォルダの最後の子の後ろにする (割り込むと、開き直した時に並びが変わる)
int TrackManager::newTrackIndex(int insertAfter) const
{
    const int n = (int) tracks.size();
    if (insertAfter < 0 || insertAfter >= n) return n;
    int i = insertAfter + 1;
    while (i < n && tracks[(size_t) i]->getFolderParent() != nullptr) ++i;
    return i;
}

Track* TrackManager::addTrack(const juce::String& name, bool stereo, int insertAfter, bool midi)
{
    juce::String n = name;
    if (n.isEmpty())
    {
        // 既存トラックを走査して "Track N" の最大 N + 1 を採番
        // (セッション横断のカウンタを持たないので、プロジェクトを開き直しても
        //  常に矛盾の無い番号が振られる)
        juce::int64 maxN = 0;   // 名前の番号が int を超えていても ("Track 9999999999") 次の番号で桁あふれしない
        for (auto& t : tracks)
        {
            const auto& tn = t->getName();
            if (tn.startsWith("Track "))
            {
                const juce::int64 v = tn.substring(6).getLargeIntValue();
                if (v > maxN && v < (juce::int64) 1 << 60) maxN = v;
            }
        }
        n = "Track " + juce::String(maxN + 1);
    }
    auto track = std::make_unique<Track>(n, formatManager, thumbnailCache,
                                          Track::paletteColour(nextColourIndex++));
    track->setStereo(stereo);
    // 新規トラックは既存トラックの INS スロット表示状態を引き継ぐ。
    // (INS 表示中に追加したトラックだけ INS が隠れる、という不整合を防ぐ)
    bool insVisible = false;
    for (auto& t : tracks)
        if (t->isInsertSlotsVisible()) { insVisible = true; break; }
    track->setInsertSlotsVisible(insVisible);
    Track* ptr = track.get();
    // ヘッダビューは onChanged() で isMidiTrack() を読んで作られるので、その前に確定させる。
    if (midi) ptr->setMidiTrack(true);
    tracks.insert(tracks.begin() + newTrackIndex(insertAfter), std::move(track));
    if (onChanged) onChanged();
    return ptr;
}

Track* TrackManager::addClickTrack()
{
    if (hasClickTrack()) return nullptr;
    auto* t = new Track("Click", formatManager, thumbnailCache);
    t->setClickTrack(true);
    // 既存トラックの INS スロット表示状態を引き継ぐ (addTrack と同じ。CLICK にも EQ 等を
    // 挿せるよう INS スロットを出す。表示中に追加した CLICK だけ INS が隠れる不整合を防ぐ)
    bool insVisible = false;
    for (auto& tr : tracks)
        if (tr->isInsertSlotsVisible()) { insVisible = true; break; }
    t->setInsertSlotsVisible(insVisible);
    tracks.push_back(std::unique_ptr<Track>(t));
    if (onChanged) onChanged();
    return t;
}

bool TrackManager::hasClickTrack() const
{
    for (auto& t : tracks) if (t->isClickTrack()) return true;
    return false;
}

Track* TrackManager::getClickTrack() const
{
    for (auto& t : tracks) if (t->isClickTrack()) return t.get();
    return nullptr;
}

bool TrackManager::hasMidiTrack() const
{
    for (auto& t : tracks) if (t->isMidiTrack()) return true;
    return false;
}

double TrackManager::getAudibleEndSeconds() const
{
    double end = 0.0;
    for (auto& t : tracks)
    {
        if (t->isClickTrack()) continue;
        if (auto* lane = t->getLane(t->getPlayLaneIndex()))
            for (auto& c : lane->clips)
                if (c) end = juce::jmax(end, c->getEndPosition());
        for (int i = 0; i < t->getMidiClipCount(); ++i)
            if (auto* m = t->getMidiClip(i))
                end = juce::jmax(end, m->getEndPosition());
    }
    return end;
}

double TrackManager::getContentEndSeconds() const
{
    double end = 0.0;
    for (auto& t : tracks)
    {
        for (int li = 0; li < t->getLaneCount(); ++li)
            for (auto& c : t->getLane(li)->clips) end = juce::jmax(end, c->getEndPosition());
        for (int i = 0; i < t->getMidiClipCount(); ++i) end = juce::jmax(end, t->getMidiClip(i)->getEndPosition());
    }
    return end;
}

Track* TrackManager::addFolderTrack(int insertAfter)
{
    // "Folder N" 採番 (addTrack の "Track N" と同じ方式)
    juce::int64 maxN = 0;   // 名前の番号が int を超えていても ("Track 9999999999") 次の番号で桁あふれしない
    for (auto& t : tracks)
    {
        const auto& tn = t->getName();
        if (tn.startsWith("Folder "))
        {
            const juce::int64 v = tn.substring(7).getLargeIntValue();
            if (v > maxN && v < (juce::int64) 1 << 60) maxN = v;
        }
    }
    auto track = std::make_unique<Track>("Folder " + juce::String(maxN + 1),
                                         formatManager, thumbnailCache,
                                         Track::paletteColour(nextColourIndex++));
    track->setStereo(true);
    bool insVisible = false;
    for (auto& t : tracks)
        if (t->isInsertSlotsVisible()) { insVisible = true; break; }
    track->setInsertSlotsVisible(insVisible);
    Track* ptr = track.get();
    // ヘッダビューは onChanged() で isFolderTrack() を読んで作られるので、その前に確定させる
    ptr->setFolderTrack(true);
    tracks.insert(tracks.begin() + newTrackIndex(insertAfter), std::move(track));
    if (onChanged) onChanged();
    return ptr;
}

bool TrackManager::hasFolderTrack() const
{
    for (auto& t : tracks) if (t->isFolderTrack()) return true;
    return false;
}

Track* TrackManager::addAppCaptureTrack(int insertAfter)
{
    // "App N" 採番 (addFolderTrack の "Folder N" と同じ方式)
    juce::int64 maxN = 0;   // 名前の番号が int を超えていても ("Track 9999999999") 次の番号で桁あふれしない
    for (auto& t : tracks)
    {
        const auto& tn = t->getName();
        if (tn.startsWith("App "))
        {
            const juce::int64 v = tn.substring(4).getLargeIntValue();
            if (v > maxN && v < (juce::int64) 1 << 60) maxN = v;
        }
    }
    auto track = std::make_unique<Track>("App " + juce::String(maxN + 1),
                                         formatManager, thumbnailCache,
                                         Track::paletteColour(nextColourIndex++));
    track->setStereo(true);
    bool insVisible = false;
    for (auto& t : tracks)
        if (t->isInsertSlotsVisible()) { insVisible = true; break; }
    track->setInsertSlotsVisible(insVisible);
    Track* ptr = track.get();
    // ヘッダビューは onChanged() で isAppCaptureTrack() を読んで作られるので先に確定させる
    ptr->setAppCaptureTrack(true);
    tracks.insert(tracks.begin() + newTrackIndex(insertAfter), std::move(track));
    if (onChanged) onChanged();
    return ptr;
}

std::vector<Track*> TrackManager::getTracks() const
{
    std::vector<Track*> all;
    for (auto& t : tracks) all.push_back(t.get());
    return all;
}

Track* TrackManager::trackOf(const MidiClip* clip) const
{
    for (auto& t : tracks)
        for (int i = 0; i < t->getMidiClipCount(); ++i)
            if (t->getMidiClip(i) == clip) return t.get();
    return nullptr;
}

int TrackManager::folderRunEnd(int folderIdx) const
{
    if (folderIdx < 0 || folderIdx >= (int) tracks.size()) return folderIdx;
    auto* f = tracks[(size_t) folderIdx].get();
    if (!f || !f->isFolderTrack()) return folderIdx + 1;
    int i = folderIdx + 1;
    while (i < (int) tracks.size() && tracks[(size_t) i]->getFolderParent() == f)
        ++i;
    return i;
}

std::vector<Track*> TrackManager::getFolderChildren(const Track* folder) const
{
    std::vector<Track*> out;
    if (folder == nullptr) return out;
    for (auto& t : tracks)
        if (t && t->getFolderParent() == folder)
            out.push_back(t.get());
    return out;
}

bool TrackManager::normalizeFolderContiguity()
{
    // (1) 親参照の整合: 消えた親 / フォルダ自身・Click が親を持つ (非対応) を解消
    bool changedParents = false;
    for (auto& t : tracks)
    {
        if (!t) continue;
        auto* p = t->getFolderParent();
        if (p == nullptr) continue;
        const bool parentAlive = indexOf(p) >= 0 && p->isFolderTrack();
        if (!parentAlive || t->isFolderTrack() || t->isClickTrack() || t->isAppCaptureTrack())
        {
            t->setFolderParent(nullptr);
            changedParents = true;
        }
    }

    // (2) 並び: 子は親フォルダの直後に相対順のまま連続させる
    std::vector<Track*> desired;
    desired.reserve(tracks.size());
    for (auto& t : tracks)
    {
        if (!t) continue;
        if (t->getFolderParent() != nullptr) continue;   // 子は親の直後で emit する
        desired.push_back(t.get());
        if (t->isFolderTrack())
            for (auto& c : tracks)
                if (c && c->getFolderParent() == t.get())
                    desired.push_back(c.get());
    }

    bool same = desired.size() == tracks.size();
    if (same)
        for (size_t i = 0; i < tracks.size(); ++i)
            if (tracks[i].get() != desired[i]) { same = false; break; }
    if (same)
        return changedParents;

    reorderTo(desired);   // onChanged() は reorderTo が発火する
    return true;
}

void TrackManager::moveTrack(int from, int to)
{
    if (from < 0 || from >= (int) tracks.size()) return;
    to = juce::jlimit(0, (int) tracks.size() - 1, to);
    if (from == to) return;
    auto t = std::move(tracks[(size_t) from]);
    tracks.erase(tracks.begin() + from);
    tracks.insert(tracks.begin() + to, std::move(t));
    if (onChanged) onChanged();
}

bool TrackManager::reorderTo(const std::vector<Track*>& desired)
{
    // desired が現在のトラック集合の純粋な並べ替えであることを、move する前に検証する
    // (数一致 + 現在の各トラックが desired に含まれる → 重複なしの permutation)。
    if (desired.size() != tracks.size()) return false;
    for (auto& up : tracks)
        if (std::find(desired.begin(), desired.end(), up.get()) == desired.end())
            return false;

    std::vector<std::unique_ptr<Track>> rebuilt;
    rebuilt.reserve(tracks.size());
    for (auto* want : desired)
        for (auto& up : tracks)
            if (up && up.get() == want) { rebuilt.push_back(std::move(up)); break; }

    tracks = std::move(rebuilt);
    if (onChanged) onChanged();
    return true;
}

void TrackManager::removeTrack(int index)
{
    if (index >= 0 && index < (int)tracks.size())
    {
        // フォルダを消すなら、残る子の参照を先に外す (onChanged の再描画が破棄済みのフォルダを読む)
        for (auto& t : tracks)
            if (t->getFolderParent() == tracks[(size_t)index].get()) t->setFolderParent(nullptr);
        tracks.erase(tracks.begin() + index);
        if (onChanged) onChanged();
    }
}

std::unique_ptr<Track> TrackManager::extractTrack(int index)
{
    if (index < 0 || index >= (int)tracks.size()) return nullptr;
    auto t = std::move(tracks[(size_t)index]);
    tracks.erase(tracks.begin() + index);
    if (onChanged) onChanged();
    return t;
}

void TrackManager::insertTrack(int index, std::unique_ptr<Track> track)
{
    if (!track) return;
    const int idx = juce::jlimit(0, (int)tracks.size(), index);
    tracks.insert(tracks.begin() + idx, std::move(track));
    if (onChanged) onChanged();
}

int TrackManager::indexOf(const Track* t) const
{
    for (size_t i = 0; i < tracks.size(); ++i)
        if (tracks[i].get() == t) return (int)i;
    return -1;
}

// 複製の名前: 末尾に "(1)" "(2)" … (空いている一番小さい番号)。元が "名前 (3)" なら "名前" から数える
juce::String TrackManager::nameForCopy(const juce::String& name) const
{
    auto base = name.trimEnd();
    if (const auto number = base.fromLastOccurrenceOf(" (", false, false).upToLastOccurrenceOf(")", false, false);
        base.endsWithChar(')') && number.isNotEmpty() && number.containsOnly("0123456789") && base.endsWith(" (" + number + ")"))
        base = base.upToLastOccurrenceOf(" (", false, false).trimEnd();
    else
        base = name;
    for (int n = 1;; ++n)
    {
        const auto candidate = base + " (" + juce::String(n) + ")";
        if (std::none_of(tracks.begin(), tracks.end(), [&](const auto& t) { return t->getName() == candidate; })) return candidate;
    }
}

Track* TrackManager::duplicateTrack(int sourceIdx, bool includeTakeLanes)
{
    auto* const source = getTrack(sourceIdx);
    // CLICK は 1 本だけ・フォルダは中のトラックごとは複製できない・アプリの音は二重に取り込んでしまう
    if (source == nullptr || source->isClickTrack() || source->isFolderTrack() || source->isAppCaptureTrack()) return nullptr;

    auto copy = std::make_unique<Track>(nameForCopy(source->getName()), formatManager, thumbnailCache);
    copy->copySettingsFrom(*source);
    for (int i = 0; i < (includeTakeLanes ? source->getLaneCount() : 1); ++i)
    {
        auto& from = *source->getLane(i);
        auto& to   = *copy->ensureLane(i);
        to.muted  = from.muted.load();
        to.soloed = from.soloed.load();
        for (auto& clip : from.clips) ClipState::of(clip.get()).addTo(to, formatManager, thumbnailCache);
    }
    for (int i = 0; i < source->getMidiClipCount(); ++i) copy->insertMidiClip(source->getMidiClip(i)->createCopy());

    auto* const added = copy.get();
    tracks.insert(tracks.begin() + sourceIdx + 1, std::move(copy));   // フォルダの中なら、同じフォルダの中に入る
    if (onChanged) onChanged();
    return added;
}

int TrackManager::getTrackY(int index) const
{
    int y = 0;
    for (int i = 0; i < index && i < (int)tracks.size(); ++i)
        y += tracks[(size_t)i]->getTotalHeight();
    return y;
}

int TrackManager::getTotalHeight() const
{
    int h = 0;
    for (auto& t : tracks)
        h += t->getTotalHeight();
    return h;
}

int TrackManager::trackAtY(int y) const
{
    int cur = 0;
    for (int i = 0; i < (int)tracks.size(); ++i)
    {
        cur += tracks[(size_t)i]->getTotalHeight();
        if (y < cur) return i;
    }
    return -1;
}
