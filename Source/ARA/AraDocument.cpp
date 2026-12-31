// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "AraDocument.h"

#if UTAWAVE_ARA_ENABLED && JUCE_PLUGINHOST_ARA
#include "../Localisation.h"
#include "../Tracks/Track.h"
#include "../Tracks/TrackManager.h"

namespace AHM = juce::ARAHostModel;

namespace
{
// 音声ファイルの中身の指紋 (サイズ + 先頭/中央/末尾 64KB ずつの中身)。更新日時は使わない
// (別名で保存のコピーで日時が変わっても、中身が同じなら同じ指紋 = 解析と編集を戻せる)
juce::int64 contentSignature(const juce::File& f)
{
    const juce::int64 size = f.getSize();
    if (size <= 0) return 0;
    juce::FileInputStream in(f);
    if (! in.openedOk()) return 0;
    constexpr juce::int64 kChunk = 64 * 1024;
    std::vector<char> buf((size_t) kChunk);
    juce::uint64 h = 1469598103934665603ULL ^ (juce::uint64) size;   // FNV-1a
    for (const auto pos : { (juce::int64) 0, size / 2 - kChunk / 2, size - kChunk })
    {
        if (! in.setPosition(juce::jlimit((juce::int64) 0, juce::jmax((juce::int64) 0, size - kChunk), pos))) continue;
        const int got = in.read(buf.data(), (int) kChunk);
        for (int i = 0; i < got; ++i) { h ^= (juce::uint8) buf[(size_t) i]; h *= 1099511628211ULL; }
    }
    return (juce::int64) h;
}

// 選択を伝える先 (EditorView) は JUCE が公開していないので、中のポインタを取り出して作る
std::unique_ptr<ARA::Host::EditorView> makeEditorView(const AHM::PlugInExtensionInstance& ext)
{
    static_assert(sizeof(AHM::PlugInExtensionInstance) == sizeof(const ARA::ARAPlugInExtensionInstance*),
                  "PlugInExtensionInstance layout changed");
    const ARA::ARAPlugInExtensionInstance* raw = nullptr;
    std::memcpy(&raw, &ext, sizeof(raw));
    if (raw == nullptr || raw->editorViewInterface == nullptr) return nullptr;
    return std::make_unique<ARA::Host::EditorView>(raw);
}

template <typename Map, typename T>
void eraseFrom(Map& map, const std::set<T*>& items)
{
    for (auto it = map.begin(); it != map.end();)
        it = items.count(it->second.get()) != 0 ? map.erase(it) : std::next(it);
}
}

//==============================================================================
std::unique_ptr<AraDocument> AraDocument::create(TrackManager& tm, const juce::PluginDescription& desc,
                                                 juce::AudioPluginInstance& instance, Callbacks callbacks,
                                                 std::weak_ptr<AraHost::TransportRequests> transport, juce::String& error)
{
    std::unique_ptr<AraDocument> doc(new AraDocument(tm, desc, std::move(callbacks)));
    juce::createARAFactoryAsync(instance, [&doc](juce::ARAFactoryWrapper f) { doc->factory = std::move(f); });
    if (doc->factory.get() == nullptr)
    {
        error = tr(u8"このプラグインは ARA に対応していません: ") + desc.name;
        return nullptr;
    }

    auto archiving = std::make_unique<AraArchiving>();
    auto music     = std::make_unique<AraMusicContent>();
    doc->archiving = archiving.get();
    doc->music     = music.get();
    doc->dc = juce::ARAHostDocumentController::create(doc->factory, "Utawave", std::make_unique<AraAudioAccess>(),
                                                      std::move(archiving), std::move(music),
                                                      std::make_unique<AraModelUpdates>(doc->callbacks.edited),
                                                      std::make_unique<AraPlaybackRequests>(std::move(transport),
                                                                                            AraPlaybackRequests::stopsBeforeMoving(desc)));
    if (doc->dc == nullptr)
    {
        error = tr(u8"ARA の初期化に失敗しました: ") + desc.name;
        return nullptr;
    }

    const juce::ARAEditGuard g(doc->controller());
    auto props = AHM::MusicalContext::getEmptyProperties();
    props.name = "Utawave";
    props.orderIndex = 0;
    props.color = nullptr;
    doc->context = std::make_unique<AHM::MusicalContext>(AraRef::to<ARA::ARAMusicalContextHostRef>(doc.get()), doc->controller(), props);
    return doc;
}

AraDocument::~AraDocument()
{
    if (dc == nullptr) return;
    while (! tracks.empty()) removeTrack(tracks.begin());
    for (auto& [path, s] : sources) s->source->enableAudioSourceSamplesAccess(false);
    const juce::ARAEditGuard g(controller());
    mods.clear();
    sources.clear();
    context.reset();
}

juce::String AraDocument::archiveIdOfPlugin() const
{
    const auto* f = factory.get();
    return f != nullptr && f->documentArchiveID != nullptr ? f->documentArchiveID : "";
}

//==============================================================================
void AraDocument::beginSync(const AppSettings& settings)
{
    if (music->setMusic(settings))
    {
        const juce::ARAEditGuard g(controller());   // 内容が変わった知らせは、編集の中で送る決まり
        controller().updateMusicalContextContent(context->getPluginRef(), nullptr,
                                                 ARA::ContentUpdateScopes::timelineIsAffected());
    }
    dropChangedSources();
}

void AraDocument::endSync()
{
    copiedEdits.clear();   // 使われなかった分 (ファイルを読めなかった等) は捨てる
    pruneMissingSources();
    // プラグインが溜めた知らせ (解析の進み具合など) を受け取る。ホストが message thread で定期的に呼ぶ決まり
    controller().notifyModelUpdates();
    restoreSavedEdits();
}

bool AraDocument::removeTracksExcept(const std::map<Track*, ClipList>& wanted)
{
    bool removed = false;
    for (auto it = tracks.begin(); it != tracks.end();)
    {
        const auto current = it++;
        if (tm.indexOf(current->first) >= 0 && wanted.count(current->first) != 0) continue;
        removeTrack(current);
        removed = true;
    }
    return removed;
}

bool AraDocument::addTrack(Track* track, std::unique_ptr<juce::AudioPluginInstance> instance)
{
    const auto roles = ARA::kARAPlaybackRendererRole | ARA::kARAEditorRendererRole | ARA::kARAEditorViewRole;
    auto ext = dc->bindDocumentToPluginInstance(*instance, roles, roles);
    if (! ext.isValid()) return false;

    auto ts = std::make_unique<TrackState>();
    ts->uid        = track->ensureAraUid();
    ts->playback   = ext.getPlaybackRendererInterface();
    ts->editor     = ext.getEditorRendererInterface();
    ts->editorView = makeEditorView(ext);
    ts->renderer   = std::make_shared<AraTrackRenderer>(std::move(instance));
    ts->name       = track->getName().toStdString();
    ts->order      = tm.indexOf(track);
    {
        const juce::ARAEditGuard g(controller());
        ts->sequence = std::make_unique<AHM::RegionSequence>(AraRef::to<ARA::ARARegionSequenceHostRef>(ts.get()),
                                                             controller(), sequenceProperties(*ts));
    }
    ts->renderer->deactivate();   // クリップを足し終えるまで止めておく (syncRegions の最後に動かす)
    track->setClipRenderer(ts->renderer);
    tracks.emplace(track, std::move(ts));
    return true;
}

void AraDocument::removeTrack(std::map<Track*, std::unique_ptr<TrackState>>::iterator it)
{
    auto& ts = *it->second;
    if (auto* inst = ts.renderer->getInstance())
        if (callbacks.instanceWillBeDestroyed) callbacks.instanceWillBeDestroyed(inst);
    ts.editorView.reset();
    {
        const juce::ARAEditGuard g(controller());
        ts.renderer->deactivate();
        ts.regions.clear();
        ts.playback = {};
        ts.editor   = {};
        ts.sequence.reset();
    }
    ts.renderer->releaseInstance();
    if (tm.indexOf(it->first) >= 0) it->first->setClipRenderer(nullptr);
    tracks.erase(it);
}

bool AraDocument::syncTrack(Track* track, const ClipList& clips)
{
    auto& ts = *tracks.at(track);

    // トラックの名前と並びを、プラグインの画面にも伝える
    const auto name  = track->getName().toStdString();
    const int  order = tm.indexOf(track);
    if (name != ts.name || order != ts.order)
    {
        ts.name  = name;
        ts.order = order;
        const juce::ARAEditGuard g(controller());
        ts.sequence->update(sequenceProperties(ts));
    }

    copyEditsFromOtherTracks(ts, clips);
    syncRegions(ts, clips);

    if (track->getClipRenderer() == ts.renderer) return false;
    track->setClipRenderer(ts.renderer);   // 外れていた (トラックの削除を取り消した時など)
    return true;
}

ARA::ARARegionSequenceProperties AraDocument::sequenceProperties(const TrackState& ts) const
{
    auto props = AHM::RegionSequence::getEmptyProperties();
    props.name = ts.name.c_str();
    props.orderIndex = ts.order;
    props.musicalContextRef = context->getPluginRef();
    props.color = nullptr;
    return props;
}

//==============================================================================
AraDocument::Region::Span AraDocument::Region::Span::of(const AudioClip& c)
{
    return { c.getStartPosition(), c.getDuration(), c.getFileOffset() };
}
bool AraDocument::Region::Span::operator==(const Span& o) const
{
    return juce::exactlyEqual(start, o.start) && juce::exactlyEqual(duration, o.duration) && juce::exactlyEqual(offset, o.offset);
}

ARA::ARAPlaybackRegionProperties AraDocument::regionProperties(const TrackState& ts, const Region& r) const
{
    auto props = AHM::PlaybackRegion::getEmptyProperties();
    props.transformationFlags = ARA::kARAPlaybackTransformationNoChanges;
    props.startInModificationTime    = r.span.offset;
    props.durationInModificationTime = r.span.duration;
    props.startInPlaybackTime        = r.span.start;
    props.durationInPlaybackTime     = r.span.duration;
    props.musicalContextRef = context->getPluginRef();
    props.regionSequenceRef = ts.sequence->getPluginRef();
    props.name  = nullptr;
    props.color = nullptr;
    return props;
}

std::unique_ptr<AraDocument::Region> AraDocument::makeRegion(TrackState& ts, const AudioClip& clip)
{
    auto* source = sourceFor(clip.getFile());
    if (source == nullptr) return nullptr;
    auto r = std::make_unique<Region>();
    r->file = clip.getFile();
    r->mod  = modificationFor(ts.uid, *source);
    r->span = Region::Span::of(clip);
    r->region = std::make_unique<AHM::PlaybackRegion>(AraRef::to<ARA::ARAPlaybackRegionHostRef>(r.get()),
                                                      controller(), *r->mod->mod, regionProperties(ts, *r));
    ts.renderer->deactivate();
    ts.editor.add(*r->region);
    return r;
}

// 1 トラックの範囲をクリップに合わせる。足したり外したりする間だけ、鳴らす役を止める
void AraDocument::syncRegions(TrackState& ts, const ClipList& clips)
{
    const juce::ARAEditGuard g(controller());

    // 消えたクリップと、音声ファイルの替わったクリップの分を外す
    for (auto it = ts.regions.begin(); it != ts.regions.end();)
    {
        const bool wanted = std::find(clips.begin(), clips.end(), it->first) != clips.end();
        if (wanted && it->first->getFile() == it->second->file) { ++it; continue; }
        ts.renderer->deactivate();
        it = ts.regions.erase(it);
    }

    int playing = 0;
    for (auto* c : clips)
    {
        auto& r = ts.regions[c];
        if (r == nullptr) r = makeRegion(ts, *c);
        if (r == nullptr) { ts.regions.erase(c); continue; }   // 音声を読めない

        if (const auto span = Region::Span::of(*c); ! (span == r->span))
        {
            r->span = span;
            r->region->update(regionProperties(ts, *r));
        }
        if (const bool play = c->getAra().isRendered(); play != r->playing)
        {
            ts.renderer->deactivate();
            if (play) ts.playback.add(*r->region);
            else      ts.playback.remove(*r->region);
            r->playing = play;
        }
        playing += r->playing ? 1 : 0;
    }
    ts.renderer->setClipsToPlay(playing);
    ts.renderer->reactivate();
}

//==============================================================================
// pid を指しているので、使い終わるまで残しておくこと
ARA::ARAAudioSourceProperties AraDocument::sourceProperties(const AraAudioFile& s, const std::string& pid)
{
    auto props = AHM::AudioSource::getEmptyProperties();
    props.name = s.name.c_str();
    props.persistentID = pid.c_str();
    props.sampleCount = s.length;
    props.sampleRate = s.sampleRate;
    props.channelCount = s.channels;
    props.merits64BitSamples = false;
    return props;
}

ARA::ARAAudioModificationProperties AraDocument::modProperties(const Modification& m, const std::string& pid)
{
    auto props = AHM::AudioModification::getEmptyProperties();
    props.name = m.source->name.c_str();
    props.persistentID = pid.c_str();
    return props;
}

AraAudioFile* AraDocument::sourceFor(const juce::File& file)
{
    const auto key = file.getFullPathName();
    if (auto it = sources.find(key); it != sources.end()) return it->second.get();

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(file));
    if (r == nullptr || r->lengthInSamples <= 0 || r->numChannels <= 0 || r->numChannels > 64) return nullptr;

    auto s = std::make_unique<AraAudioFile>();
    s->file       = file;
    s->signature  = contentSignature(file);
    s->stamp      = AraAudioFile::Stamp::of(file);
    s->pid        = ("src:" + file.getFileName()).toStdString();
    s->name       = file.getFileNameWithoutExtension().toStdString();
    s->length     = r->lengthInSamples;
    s->sampleRate = r->sampleRate;
    s->channels   = (int) r->numChannels;

    s->source = std::make_unique<AHM::AudioSource>(AraRef::to<ARA::ARAAudioSourceHostRef>(s.get()), controller(), sourceProperties(*s, s->pid));
    s->source->enableAudioSourceSamplesAccess(true);
    return sources.emplace(key, std::move(s)).first->second.get();
}

AraDocument::Modification* AraDocument::modificationFor(const juce::String& uid, AraAudioFile& source)
{
    const auto key = modKey(uid, source.file);
    if (auto it = mods.find(key); it != mods.end()) return it->second.get();

    auto m = std::make_unique<Modification>();
    m->pid    = modPid(uid, source.file);
    m->source = &source;
    const auto ref   = AraRef::to<ARA::ARAAudioModificationHostRef>(m.get());
    const auto props = modProperties(*m, m->pid);
    if (auto* from = modToClone(m->pid, source))
    {
        const auto cloned = controller().cloneAudioModification(from->mod->getPluginRef(), ref, &props);
        m->mod = std::make_unique<AHM::AudioModification>(controller(), cloned, *source.source);
        AraStats::get().clonesStored++;
        AraStats::get().clonesRestored++;
    }
    else m->mod = std::make_unique<AHM::AudioModification>(ref, controller(), *source.source, props);
    applyCopiedEdit(key, *m);
    return mods.emplace(key, std::move(m)).first->second.get();
}

// 開いている間に中身が変わった音声ファイル (同じ名前で上書きされた等): 古い解析と修正を外し、
// 次の syncRegions で新しいファイルとして作り直させる (プラグインが解析し直す)。
// 外さないと、古い解析と編集が新しい音声に当てられてしまう
void AraDocument::dropChangedSources()
{
    std::set<AraAudioFile*> changed;
    for (auto& [path, s] : sources)
    {
        if (! s->file.existsAsFile()) continue;   // 消えたファイルは pruneMissingSources の担当
        const auto now = AraAudioFile::Stamp::of(s->file);
        if (now == s->stamp) continue;
        if (contentSignature(s->file) == s->signature) s->stamp = now;   // 触られただけで中身は同じ
        else                                           changed.insert(s.get());
    }
    if (changed.empty()) return;

    for (auto& [t, ts] : tracks)
    {
        for (auto it = ts->regions.begin(); it != ts->regions.end();)
        {
            if (changed.count(it->second->mod->source) == 0) { ++it; continue; }
            ts->renderer->deactivate();
            const juce::ARAEditGuard g(controller());
            it = ts->regions.erase(it);
        }
        ts->renderer->reactivate();
    }
    std::set<Modification*> oldMods;
    for (auto& [key, m] : mods)
        if (changed.count(m->source) != 0) oldMods.insert(m.get());
    for (auto* s : changed) s->source->enableAudioSourceSamplesAccess(false);
    const juce::ARAEditGuard g(controller());
    eraseFrom(mods, oldMods);
    eraseFrom(sources, changed);
}

// ファイルが無くなり、同じ名前の別の場所のファイルに置き換わったもののうち、使っていない分を外す
// (保存データに書く名前はファイル名から作るので、2 つあると重なる)。置き換わっていなければ残す
// (外付けディスクが一時的に外れた等で、戻った時に編集が消えているのを防ぐ)
void AraDocument::pruneMissingSources()
{
    std::map<std::string, int> sameName;
    for (auto& [path, s] : sources) ++sameName[s->pid];
    std::set<AraAudioFile*> dead;
    for (auto& [path, s] : sources)
        if (sameName[s->pid] > 1 && ! s->file.existsAsFile()) dead.insert(s.get());
    if (dead.empty()) return;

    std::set<Modification*> used;
    for (auto& [t, ts] : tracks)
        for (auto& [c, r] : ts->regions) used.insert(r->mod);
    std::set<Modification*> deadMods;
    for (auto& [key, m] : mods)
        if (dead.count(m->source) != 0 && used.count(m.get()) == 0) deadMods.insert(m.get());
    for (auto* m : used) dead.erase(m->source);

    // 読むのを止めるのは編集の外で行う (プラグインがここで読み手を閉じる)
    for (auto* s : dead) s->source->enableAudioSourceSamplesAccess(false);
    const juce::ARAEditGuard g(controller());
    eraseFrom(mods, deadMods);
    eraseFrom(sources, dead);
}

//==============================================================================
std::set<AraAudioFile*> AraDocument::usedSources(bool playingOnly) const
{
    std::set<AraAudioFile*> used;
    for (auto& [t, ts] : tracks)
        for (auto& [c, r] : ts->regions)
            if (r->playing || ! playingOnly) used.insert(r->mod->source);
    return used;
}

bool AraDocument::isAnalysing(const AraAudioFile& s)
{
    return controller().isAudioSourceContentAnalysisIncomplete(s.source->getPluginRef(), ARA::kARAContentTypeNotes);
}

bool AraDocument::isAnalysisPending()
{
    controller().notifyModelUpdates();
    for (auto* s : usedSources(true))
        if (isAnalysing(*s)) return true;
    return false;
}

void AraDocument::addAnalysingFiles(std::map<juce::String, float>& out)
{
    controller().notifyModelUpdates();
    for (auto* s : usedSources(false))
        if (isAnalysing(*s))
            out[s->file.getFullPathName()] = s->analysisProgress >= 0.0f && s->analysisProgress < 1.0f ? s->analysisProgress : -1.0f;
}

juce::AudioPluginInstance* AraDocument::getInstance(Track* t) const
{
    const auto it = tracks.find(t);
    return it != tracks.end() ? it->second->renderer->getInstance() : nullptr;
}

void AraDocument::selectForEditor(Track* t, AudioClip* focus)
{
    const auto it = tracks.find(t);
    if (it == tracks.end() || it->second->editorView == nullptr) return;
    auto& ts = *it->second;
    std::vector<ARA::ARAPlaybackRegionRef> refs;
    if (auto r = ts.regions.find(focus); r != ts.regions.end()) refs.push_back(r->second->region->getPluginRef());
    for (auto& [c, r] : ts.regions)
        if (c != focus) refs.push_back(r->region->getPluginRef());

    ARA::ARARegionSequenceRef sequence = ts.sequence->getPluginRef();
    ARA::ARAViewSelection selection {};
    selection.structSize = sizeof(ARA::ARAViewSelection);
    selection.playbackRegionRefsCount = refs.size();
    selection.playbackRegionRefs = refs.data();
    selection.regionSequenceRefsCount = 1;
    selection.regionSequenceRefs = &sequence;
    selection.timeRange = nullptr;
    ts.editorView->notifySelection(&selection);
}

void AraDocument::addFailedTracks(juce::StringArray& out)
{
    for (auto& [t, ts] : tracks)
        if (ts->renderer->takeFailure())
            out.add(juce::String::fromUTF8(ts->name.c_str()) + ": " + desc.name);
}

juce::String AraDocument::describe()
{
    juce::String out;
    out << "\n[" << desc.name << "] sources=" << (int) sources.size()
        << " mods=" << (int) mods.size() << " tracks=" << (int) tracks.size();
    for (auto& [t, ts] : tracks)
        out << "\n  track regions=" << (int) ts->regions.size()
            << " playing=" << (int) std::count_if(ts->regions.begin(), ts->regions.end(), [](const auto& r) { return r.second->playing; })
            << " editorView=" << (ts->editorView != nullptr ? 1 : 0);
    for (auto& [path, s] : sources)
        out << "\n  source " << s->file.getFileName() << " ch=" << s->channels << " sr=" << s->sampleRate
            << " len=" << s->length << " notesAnalysisIncomplete=" << (isAnalysing(*s) ? 1 : 0);
    return out;
}
#endif
