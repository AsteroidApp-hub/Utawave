// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "AraControllers.h"

#if UTAWAVE_ARA_ENABLED && JUCE_PLUGINHOST_ARA
#include "AraArchiveFile.h"
#include "AraTrackRenderer.h"
#include <map>

class Track;
class AudioClip;
class TrackManager;

/**
    ARA プラグイン 1 種類ぶんの曲の中身 (message thread 専用)。曲のクリップに合わせて、プラグイン側の
      音声ファイル (AudioSource) → 修正 (AudioModification・トラック × ファイルに 1 つ) → 鳴らす範囲 (PlaybackRegion・クリップに 1 つ)
    を作ったり外したりし、編集データを出し入れする。トラックごとに、鳴らす役のプラグインを 1 つ持つ。
*/
class AraDocument
{
public:
    using ClipList = std::vector<AudioClip*>;
    struct Callbacks
    {
        std::function<void(juce::AudioPluginInstance*)> instanceWillBeDestroyed;
        std::function<void()> edited;
    };

    // instance = 最初のトラックで使うプラグイン (ARA の入口をここから得る)。使えなければ nullptr と理由
    static std::unique_ptr<AraDocument> create(TrackManager&, const juce::PluginDescription&, juce::AudioPluginInstance& instance,
                                               Callbacks, std::weak_ptr<AraHost::TransportRequests>, juce::String& error);
    ~AraDocument();

    const juce::PluginDescription& getDescription() const { return desc; }

    // ── 曲に合わせる (AraDocument.cpp)。beginSync → トラックごとに syncTrack → endSync ──
    void beginSync(const AppSettings&);
    // wanted に無いトラックを外す。外したら true
    bool removeTracksExcept(const std::map<Track*, ClipList>& wanted);
    bool hasTrack(Track* t) const { return tracks.count(t) != 0; }
    bool addTrack(Track*, std::unique_ptr<juce::AudioPluginInstance>);   // このプラグインで ARA を始められなければ false
    bool syncTrack(Track*, const ClipList&);                             // 鳴らす役を付け直したら true
    void endSync();

    // ── 画面・状態 ──
    juce::AudioPluginInstance* getInstance(Track*) const;
    void selectForEditor(Track*, AudioClip* focus);
    bool isAnalysisPending();                                       // 鳴らすクリップの音声に、解析中のものがある
    void addAnalysingFiles(std::map<juce::String, float>& out);
    void addFailedTracks(juce::StringArray& out);
    juce::String describe();                                        // 切り分け用

    // ── 編集データ (AraDocument_Archive.cpp) ──
    void setSavedEdits(AraArchiveFile::Contents&&);                 // 読み込んだ保存データ。修正ができた時に戻す
    bool store(juce::MemoryBlock& out);                             // 空 = 曲のどのクリップも使っていない

    // ── 1 クリップの音を WAV に書く (AraDocument_Render.cpp) ──
    bool hasClip(Track*, AudioClip*) const;
    bool isAnalysisPending(Track*, AudioClip*);
    bool render(Track*, AudioClip*, juce::AudioPluginInstance&, const juce::File&, double sampleRate, int blockSize, juce::String& error);

private:
    struct Modification
    {
        std::string   pid;
        AraAudioFile* source { nullptr };
        std::unique_ptr<juce::ARAHostModel::AudioModification> mod;
    };
    struct Region
    {
        struct Span
        {
            double start { 0.0 }, duration { 0.0 }, offset { 0.0 };
            static Span of(const AudioClip&);
            bool operator==(const Span&) const;
        };
        juce::File    file;
        Modification* mod { nullptr };
        Span          span;
        bool          playing { false };
        std::unique_ptr<juce::ARAHostModel::PlaybackRegion> region;
    };
    struct TrackState
    {
        juce::String uid;
        std::shared_ptr<AraTrackRenderer> renderer;
        juce::ARAHostModel::PlaybackRendererInterface playback;
        juce::ARAHostModel::EditorRendererInterface   editor;
        std::unique_ptr<ARA::Host::EditorView>        editorView;   // 画面に何を表示するかを「選択」として伝える先
        std::string name;
        int         order { -1 };
        std::unique_ptr<juce::ARAHostModel::RegionSequence> sequence;
        std::map<AudioClip*, std::unique_ptr<Region>> regions;
    };

    AraDocument(TrackManager& t, const juce::PluginDescription& d, Callbacks c) : tm(t), desc(d), callbacks(std::move(c)) {}

    ARA::Host::DocumentController& controller() { return dc->getDocumentController(); }
    juce::String archiveIdOfPlugin() const;
    void removeTrack(std::map<Track*, std::unique_ptr<TrackState>>::iterator);
    ARA::ARARegionSequenceProperties sequenceProperties(const TrackState&) const;
    ARA::ARAPlaybackRegionProperties regionProperties(const TrackState&, const Region&) const;
    void syncRegions(TrackState&, const ClipList&);
    std::unique_ptr<Region> makeRegion(TrackState&, const AudioClip&);
    AraAudioFile* sourceFor(const juce::File&);
    Modification* modificationFor(const juce::String& uid, AraAudioFile&);
    void dropChangedSources();
    void pruneMissingSources();
    std::set<AraAudioFile*> usedSources(bool playingOnly) const;
    bool isAnalysing(const AraAudioFile&);

    // 修正の名前。key は手元で探す用 (場所つき)、pid は保存データに書く用 (フォルダごと移しても同じ)
    static juce::String modKey(const juce::String& uid, const juce::File& f) { return uid + "|" + f.getFullPathName(); }
    static std::string  modPid(const juce::String& uid, const juce::File& f) { return ("mod:" + uid + ":" + f.getFileName()).toStdString(); }
    std::map<juce::String, std::string> modsInProject() const;
    bool hasSavedEdit(const std::string& pid) const;
    void copyEditsFromOtherTracks(TrackState&, const ClipList&);
    void applyCopiedEdit(const juce::String& key, Modification&);
    std::vector<Modification*> modsWaitingForEdits();

    // Melodyne 4 は、保存と復元を曲全体でしか行えない。5 からは、選んだものだけを出し入れできる
    bool canStoreParts() { return controller().supportsPartialPersistency(); }
    void restoreAtOnce(juce::MemoryBlock&, const std::set<Modification*>&);
    void addModsOfHiddenTakes();
    Modification* modToClone(const std::string& pid, const AraAudioFile&);
    static ARA::ARAAudioSourceProperties       sourceProperties(const AraAudioFile&, const std::string& pid);
    static ARA::ARAAudioModificationProperties modProperties(const Modification&, const std::string& pid);
    void restoreSavedEdits();

    TrackManager&           tm;
    juce::PluginDescription desc;
    Callbacks               callbacks;
    juce::ARAFactoryWrapper factory;
    AraArchiving*    archiving { nullptr };   // dc の持ち物
    AraMusicContent* music     { nullptr };   // dc の持ち物
    std::unique_ptr<juce::ARAHostDocumentController>      dc;
    std::unique_ptr<juce::ARAHostModel::MusicalContext>   context;
    std::map<juce::String, std::unique_ptr<AraAudioFile>> sources;   // 絶対パス →
    std::map<juce::String, std::unique_ptr<Modification>> mods;      // modKey →
    std::map<Track*, std::unique_ptr<TrackState>>         tracks;

    // 読み込んだ保存データ ([0] = 本体、以降 = 預かり分)。修正が後から作られた時 (テイクを鳴らす・
    // 見つからなかった音声が戻る) にも戻せるよう、まだ渡していない修正がある間は持ち続ける
    std::vector<AraArchiveFile::Entry> saved;
    juce::MemoryBlock     untouchedFile;                  // まだ 1 度もプラグインへ渡していない間の、ファイルそのもの
    std::set<std::string> handledMods, handledSources;    // 渡し終えた (または保存データに無かった) もの

    // 別のトラックの修正を、これから作る修正へ引き継ぐ用 (modKey →)。取り出しは編集の外、
    // 渡すのは修正を作った直後 (編集の中) に行う決まりのため、2 段階に分ける
    struct CopiedEdit { juce::MemoryBlock data; std::string fromPid; };
    std::map<juce::String, CopiedEdit> copiedEdits;

    JUCE_DECLARE_NON_COPYABLE(AraDocument)
};

// 曲の全レーンで、このプラグインの印が付いたクリップを順に渡す。鳴らしていないレーン (テイク) も含む
void forEachAraClip(TrackManager&, const juce::String& pluginId, const std::function<void(Track&, AudioClip&)>&);
#endif
