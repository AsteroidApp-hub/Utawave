// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "AraHost.h"
#include "../Localisation.h"
#include "../VST/PluginManager.h"
#include "../Tracks/TrackManager.h"
#include "../Tracks/Track.h"
#include "../Audio/ExternalClipRenderer.h"
#include "AraMusicMath.h"

#if UTAWAVE_ARA_ENABLED && JUCE_PLUGINHOST_ARA
 #include <ARA_Library/Dispatch/ARAHostDispatch.h>
 #include <map>
 #include <set>
 #include <optional>
 #include <mutex>

namespace
{
using namespace juce;
namespace AHM = juce::ARAHostModel;

//==============================================================================
// ARA プラグインインスタンスを再生役として包む。audio thread は renderBlock だけを TryLock で
// 呼び、message thread の準備/停止/破棄とは lock で排他する (止めている間は無音で返る)。
class AraTrackRenderer final : public ExternalClipRenderer
{
public:
    explicit AraTrackRenderer(std::unique_ptr<AudioPluginInstance> inst) : instance(std::move(inst)) {}
    ~AraTrackRenderer() override { releaseInstance(); }

    AudioPluginInstance* getInstance() const { return instance.get(); }

    void prepareIfNeeded(double sampleRate, int maxBlockSize) override
    {
        const SpinLock::ScopedLockType l(lock);
        if (instance == nullptr || sampleRate <= 0.0 || maxBlockSize <= 0) return;
        if (prepared && juce::exactlyEqual(sampleRate, preparedSr) && maxBlockSize == preparedBs) return;
        preparedSr = sampleRate;
        preparedBs = maxBlockSize;
        if (! deactivated)
            prepareLocked();
    }

    bool renderBlock(AudioBuffer<float>& out, int numSamples, AudioPlayHead* playHead) noexcept override
    {
        const SpinLock::ScopedTryLockType l(lock);
        if (! l.isLocked()) return false;
        return renderLocked(out, numSamples, playHead);
    }

    bool renderBlockOffline(AudioBuffer<float>& out, int numSamples, AudioPlayHead* playHead) override
    {
        const SpinLock::ScopedLockType l(lock);
        return renderLocked(out, numSamples, playHead);
    }

    void setOfflineRenderMode(bool offline, double sampleRate, int maxBlockSize) override
    {
        const SpinLock::ScopedLockType l(lock);
        if (instance == nullptr || sampleRate <= 0.0 || maxBlockSize <= 0) return;
        if (prepared) instance->releaseResources();
        prepared = false;
        instance->setNonRealtime(offline);
        preparedSr = sampleRate;
        preparedBs = maxBlockSize;
        if (! deactivated)
            prepareLocked();
    }

    int getLatencySamples() const noexcept override { return latency.load(); }

private:
    bool renderLocked(AudioBuffer<float>& out, int numSamples, AudioPlayHead* playHead) noexcept
    {
        if (! prepared || instance == nullptr
            || numSamples <= 0 || numSamples > work.getNumSamples())
            return false;

        AudioBuffer<float> view(work.getArrayOfWritePointers(), work.getNumChannels(), numSamples);
        view.clear();
        instance->setPlayHead(playHead);
        MidiBuffer mb;
        instance->processBlock(view, mb);

        const int outCh = out.getNumChannels();
        const int srcCh = view.getNumChannels();
        for (int c = 0; c < outCh; ++c)
            out.addFrom(c, 0, view, juce::jmin(c, srcCh - 1), 0, numSamples);
        return true;
    }

public:
    // renderer への region 追加/削除の前後に呼ぶ (ARA はプラグイン停止中にしか許さない)。
    void deactivate()
    {
        const SpinLock::ScopedLockType l(lock);
        if (deactivated) return;
        deactivated = true;
        if (prepared && instance != nullptr) instance->releaseResources();
        prepared = false;
    }
    void reactivate()
    {
        const SpinLock::ScopedLockType l(lock);
        if (! deactivated) return;
        deactivated = false;
        if (preparedSr > 0.0 && preparedBs > 0) prepareLocked();
    }

    void releaseInstance()
    {
        const SpinLock::ScopedLockType l(lock);
        if (instance == nullptr) return;
        if (prepared) instance->releaseResources();
        prepared = false;
        instance.reset();
    }

private:
    void prepareLocked()
    {
        if (prepared) instance->releaseResources();
        instance->setRateAndBufferSizeDetails(preparedSr, preparedBs);
        instance->prepareToPlay(preparedSr, preparedBs);
        const int ch = juce::jmax(2, instance->getTotalNumInputChannels(),
                                     instance->getTotalNumOutputChannels());
        work.setSize(ch, preparedBs, false, true, false);
        latency.store(instance->getLatencySamples());
        prepared = true;
    }

    std::unique_ptr<AudioPluginInstance> instance;
    SpinLock lock;
    AudioBuffer<float> work;
    double preparedSr { 0.0 };
    int    preparedBs { 0 };
    bool   prepared    { false };
    bool   deactivated { false };
    std::atomic<int> latency { 0 };
};

//==============================================================================
struct FileSource
{
    File  file;
    std::string pid, name;
    int64 length { 0 };
    double sampleRate { 0.0 };
    int   channels { 0 };
    float analysisProgress { -1.0f };   // プラグインが知らせてきた解析の進み具合 (0..1・未通知は -1)
    std::unique_ptr<AHM::AudioSource> source;
    using Converter = AHM::ConversionFunctions<FileSource*, ARA::ARAAudioSourceHostRef>;
};

struct ModEntry
{
    std::string pid;
    FileSource* source { nullptr };
    std::unique_ptr<AHM::AudioModification> mod;
};

struct RegionEntry
{
    File      file;
    ModEntry* mod { nullptr };
    double start { 0.0 }, dur { 0.0 }, offset { 0.0 };
    bool   inPlayback { false };
    std::unique_ptr<AHM::PlaybackRegion> region;
};

struct TrackAra
{
    juce::String uid;
    std::shared_ptr<AraTrackRenderer> renderer;
    AHM::PlaybackRendererInterface playback;
    AHM::EditorRendererInterface   editor;
    std::unique_ptr<AHM::RegionSequence> sequence;
    std::string seqName;
    std::map<AudioClip*, std::unique_ptr<RegionEntry>> regions;
    // エディタに何を表示するかは「選択」として伝える (ARA の EditorView)。
    // JUCE の PlugInExtensionInstance は EditorView を公開しないので生ポインタから作る
    std::unique_ptr<ARA::Host::EditorView> editorView;
};

// 切り分け用の統計 (プラグインのスレッドからも更新される)
struct AraStats
{
    std::atomic<int> readersCreated { 0 }, readerOpenFailures { 0 }, reads { 0 }, readFailures { 0 };
    std::atomic<int> clonesStored { 0 }, clonesRestored { 0 }, cloneFailures { 0 };
};
AraStats& araStats() { static AraStats s; return s; }

// JUCE の PlugInExtensionInstance は ARAPlugInExtensionInstance* を 1 つだけ持つ (private)。
// EditorView を作るためにそのポインタを取り出す
const ARA::ARAPlugInExtensionInstance* rawExtension(const AHM::PlugInExtensionInstance& ext)
{
    static_assert(sizeof(AHM::PlugInExtensionInstance) == sizeof(const ARA::ARAPlugInExtensionInstance*),
                  "PlugInExtensionInstance layout changed");
    const ARA::ARAPlugInExtensionInstance* p = nullptr;
    std::memcpy(&p, &ext, sizeof(p));
    return p;
}

//==============================================================================
// プラグインのスレッドから呼ばれる。reader ごとに専用の AudioFormatReader を持ち、
// TrackManager には一切触れない (ファイルパスは FileSource の不変メンバのみ)。
class AudioAccess final : public ARA::Host::AudioAccessControllerInterface
{
public:
    AudioAccess() { formats.registerBasicFormats(); }

    ARA::ARAAudioReaderHostRef createAudioReaderForSource(ARA::ARAAudioSourceHostRef srcRef, bool use64) noexcept override
    {
        auto* fs = FileSource::Converter::fromHostRef(srcRef);
        auto r = std::make_unique<Reader>();
        r->use64 = use64;
        r->channels = fs->channels;
        {
            const std::lock_guard<std::mutex> g(formatsLock);
            r->reader.reset(formats.createReaderFor(fs->file));
        }
        ++araStats().readersCreated;
        if (r->reader == nullptr) ++araStats().readerOpenFailures;
        auto* raw = r.release();
        return Converter::toHostRef(raw);
    }

    bool readAudioSamples(ARA::ARAAudioReaderHostRef ref, ARA::ARASamplePosition pos,
                          ARA::ARASampleCount count, void* const buffers[]) noexcept override
    {
        auto* r = Converter::fromHostRef(ref);
        ++araStats().reads;
        if (r == nullptr || r->reader == nullptr || r->use64 || count < 0) { ++araStats().readFailures; return false; }
        auto* const* dst = reinterpret_cast<float* const*>(buffers);
        const int ch = r->channels;
        if (ch <= 0 || ch > 64) return false;
        float* ptrs[64];
        ARA::ARASampleCount done = 0;
        while (done < count)
        {
            const int n = (int) juce::jmin<ARA::ARASampleCount>(count - done, 1 << 20);
            for (int c = 0; c < ch; ++c) ptrs[c] = dst[c] + done;
            if (! r->reader->read(ptrs, ch, pos + done, n)) { ++araStats().readFailures; return false; }
            done += n;
        }
        return true;
    }

    void destroyAudioReader(ARA::ARAAudioReaderHostRef ref) noexcept override
    {
        delete Converter::fromHostRef(ref);
    }

private:
    struct Reader
    {
        std::unique_ptr<AudioFormatReader> reader;
        bool use64 { false };
        int  channels { 0 };
    };
    using Converter = AHM::ConversionFunctions<Reader*, ARA::ARAAudioReaderHostRef>;

    AudioFormatManager formats;
    std::mutex formatsLock;
};

class Archiving final : public ARA::Host::ArchivingControllerInterface
{
public:
    using ReaderConv = AHM::ConversionFunctions<MemoryBlock*, ARA::ARAArchiveReaderHostRef>;
    using WriterConv = AHM::ConversionFunctions<MemoryOutputStream*, ARA::ARAArchiveWriterHostRef>;

    std::string archiveId;   // 復元中の archive の ID (getDocumentArchiveID が返す)

    ARA::ARASize getArchiveSize(ARA::ARAArchiveReaderHostRef r) noexcept override
    {
        return (ARA::ARASize) ReaderConv::fromHostRef(r)->getSize();
    }
    bool readBytesFromArchive(ARA::ARAArchiveReaderHostRef r, ARA::ARASize pos, ARA::ARASize len,
                              ARA::ARAByte buffer[]) noexcept override
    {
        auto* mb = ReaderConv::fromHostRef(r);
        if (pos + len > mb->getSize()) return false;
        std::memcpy(buffer, addBytesToPointer(mb->getData(), pos), len);
        return true;
    }
    bool writeBytesToArchive(ARA::ARAArchiveWriterHostRef w, ARA::ARASize pos, ARA::ARASize len,
                             const ARA::ARAByte buffer[]) noexcept override
    {
        auto* os = WriterConv::fromHostRef(w);
        return os->setPosition((int64) pos) && os->write(buffer, len);
    }
    void notifyDocumentArchivingProgress(float) noexcept override {}
    void notifyDocumentUnarchivingProgress(float) noexcept override {}
    ARA::ARAPersistentID getDocumentArchiveID(ARA::ARAArchiveReaderHostRef) noexcept override
    {
        return archiveId.empty() ? nullptr : archiveId.c_str();
    }
};

// テンポ/拍子 (MusicalContext の内容)。sync が message thread で更新し、プラグインがどの
// スレッドから読んでもよいよう lock で守る。reader は作成時点のコピーを持つ。
class ContentAccess final : public ARA::Host::ContentAccessControllerInterface
{
public:
    void setMusic(const AppSettings& s)
    {
        std::vector<ARA::ARAContentTempoEntry> tempo;
        for (auto& p : AraMusicMath::tempoMap(s))
            tempo.push_back({ p.timeSec, p.quarters });
        std::vector<ARA::ARAContentBarSignature> bars;
        for (auto& b : AraMusicMath::barSignatures(s))
            bars.push_back({ b.numerator, b.denominator, b.quarters });

        const std::lock_guard<std::mutex> g(lock);
        changed = (tempo.size() != tempoEntries.size() || bars.size() != barSigs.size()
                   || std::memcmp(tempo.data(), tempoEntries.data(), tempo.size() * sizeof(tempo[0])) != 0
                   || std::memcmp(bars.data(), barSigs.data(), bars.size() * sizeof(bars[0])) != 0);
        tempoEntries = std::move(tempo);
        barSigs = std::move(bars);
    }
    bool takeChanged() { const std::lock_guard<std::mutex> g(lock); auto c = changed; changed = false; return c; }

    bool isMusicalContextContentAvailable(ARA::ARAMusicalContextHostRef, ARA::ARAContentType t) noexcept override
    {
        return t == ARA::kARAContentTypeTempoEntries || t == ARA::kARAContentTypeBarSignatures;
    }
    ARA::ARAContentGrade getMusicalContextContentGrade(ARA::ARAMusicalContextHostRef, ARA::ARAContentType) noexcept override
    {
        return ARA::kARAContentGradeAdjusted;
    }
    ARA::ARAContentReaderHostRef createMusicalContextContentReader(ARA::ARAMusicalContextHostRef, ARA::ARAContentType t,
                                                                   const ARA::ARAContentTimeRange*) noexcept override
    {
        auto r = std::make_unique<Reader>();
        r->type = t;
        const std::lock_guard<std::mutex> g(lock);
        if (t == ARA::kARAContentTypeTempoEntries) r->tempo = tempoEntries;
        else if (t == ARA::kARAContentTypeBarSignatures) r->bars = barSigs;
        else return nullptr;
        return Conv::toHostRef(r.release());
    }
    bool isAudioSourceContentAvailable(ARA::ARAAudioSourceHostRef, ARA::ARAContentType) noexcept override { return false; }
    ARA::ARAContentGrade getAudioSourceContentGrade(ARA::ARAAudioSourceHostRef, ARA::ARAContentType) noexcept override
    {
        return ARA::kARAContentGradeInitial;
    }
    ARA::ARAContentReaderHostRef createAudioSourceContentReader(ARA::ARAAudioSourceHostRef, ARA::ARAContentType,
                                                                const ARA::ARAContentTimeRange*) noexcept override
    {
        return nullptr;
    }
    ARA::ARAInt32 getContentReaderEventCount(ARA::ARAContentReaderHostRef ref) noexcept override
    {
        auto* r = Conv::fromHostRef(ref);
        return (ARA::ARAInt32) (r->type == ARA::kARAContentTypeTempoEntries ? r->tempo.size() : r->bars.size());
    }
    const void* getContentReaderDataForEvent(ARA::ARAContentReaderHostRef ref, ARA::ARAInt32 i) noexcept override
    {
        auto* r = Conv::fromHostRef(ref);
        if (r->type == ARA::kARAContentTypeTempoEntries)
            return (i >= 0 && i < (int) r->tempo.size()) ? &r->tempo[(size_t) i] : nullptr;
        return (i >= 0 && i < (int) r->bars.size()) ? &r->bars[(size_t) i] : nullptr;
    }
    void destroyContentReader(ARA::ARAContentReaderHostRef ref) noexcept override
    {
        delete Conv::fromHostRef(ref);
    }

private:
    struct Reader
    {
        ARA::ARAContentType type {};
        std::vector<ARA::ARAContentTempoEntry>  tempo;
        std::vector<ARA::ARAContentBarSignature> bars;
    };
    using Conv = AHM::ConversionFunctions<Reader*, ARA::ARAContentReaderHostRef>;

    std::mutex lock;
    std::vector<ARA::ARAContentTempoEntry>  tempoEntries;
    std::vector<ARA::ARAContentBarSignature> barSigs;
    bool changed { false };
};

//==============================================================================
// プラグインからの再生操作の依頼 (Melodyne の小節バーのクリック = 位置移動 など)。
// プラグインのどのスレッドから来ても message thread へ移す。AraHost が先に消えても
// weak_ptr が切れるだけで安全
using TransportRequestsPtr = std::shared_ptr<AraHost::TransportRequests>;

// プラグインからの解析の進み具合の通知 (notifyModelUpdates の中 = message thread で届く)
class ModelUpdates final : public ARA::Host::ModelUpdateControllerInterface
{
public:
    void notifyAudioSourceAnalysisProgress(ARA::ARAAudioSourceHostRef ref, ARA::ARAAnalysisProgressState state,
                                           float value) noexcept override
    {
        if (auto* fs = FileSource::Converter::fromHostRef(ref))
            fs->analysisProgress = (state == ARA::kARAAnalysisProgressCompleted) ? 1.0f : juce::jlimit(0.0f, 1.0f, value);
    }
    void notifyAudioSourceContentChanged(ARA::ARAAudioSourceHostRef, const ARA::ARAContentTimeRange*,
                                         ARA::ContentUpdateScopes) noexcept override {}
    void notifyAudioModificationContentChanged(ARA::ARAAudioModificationHostRef, const ARA::ARAContentTimeRange*,
                                               ARA::ContentUpdateScopes) noexcept override {}
    void notifyPlaybackRegionContentChanged(ARA::ARAPlaybackRegionHostRef, const ARA::ARAContentTimeRange*,
                                            ARA::ContentUpdateScopes) noexcept override {}
    void notifyDocumentDataChanged() noexcept override {}
};

class Playback final : public ARA::Host::PlaybackControllerInterface
{
public:
    explicit Playback(std::weak_ptr<AraHost::TransportRequests> r) : requests(std::move(r)) {}

    void requestStartPlayback() noexcept override { debugLog("play");  post([](auto& r) { if (r.play) r.play(); }); }
    void requestStopPlayback() noexcept override  { debugLog("stop");  post([](auto& r) { if (r.stop) r.stop(); }); }
    void requestSetPlaybackPosition(ARA::ARATimePosition t) noexcept override
    {
        debugLog("seek " + juce::String(t));
        post([t](auto& r) { if (r.seek) r.seek(juce::jmax(0.0, (double) t)); });
    }
    void requestSetCycleRange(ARA::ARATimePosition start, ARA::ARATimeDuration dur) noexcept override
    {
        debugLog("setCycleRange start=" + juce::String(start) + " dur=" + juce::String(dur));
        post([start, dur](auto& r)
        {
            // 長さ 0 の範囲 = ループを消した (プラグインによってはこの形で解除を伝えてくる)
            if (dur <= 1.0e-3) { if (r.enableLoop) r.enableLoop(false); return; }
            if (r.setLoopRange) r.setLoopRange(juce::jmax(0.0, (double) start), (double) (start + dur));
        });
    }
    void requestEnableCycle(bool enable) noexcept override
    {
        debugLog(juce::String("enableCycle ") + (enable ? "1" : "0"));
        post([enable](auto& r) { if (r.enableLoop) r.enableLoop(enable); });
    }

    // 切り分け用 (開発ビルドのみ): プラグインから届いた再生操作の依頼を記録する
    static void debugLog(const juce::String& line)
    {
       #if JUCE_DEBUG
        juce::File::getSpecialLocation(juce::File::userHomeDirectory)
            .getChildFile("Library/Logs/Utawave/ara-transport.log")
            .appendText(juce::Time::getCurrentTime().toString(false, true, true, true) + " " + line + "\n");
       #else
        juce::ignoreUnused(line);
       #endif
    }

private:
    template <typename Fn>
    void post(Fn fn)
    {
        MessageManager::callAsync([w = requests, fn]
        {
            if (auto r = w.lock()) fn(*r);
        });
    }
    std::weak_ptr<AraHost::TransportRequests> requests;
};

//==============================================================================
struct Doc
{
    juce::String pluginId;
    PluginDescription desc;
    ARAFactoryWrapper factory;
    Archiving*     archiving { nullptr };   // dc が所有
    ContentAccess* content   { nullptr };   // dc が所有
    std::unique_ptr<ARAHostDocumentController> dc;
    std::unique_ptr<AHM::MusicalContext> context;
    std::map<juce::String, std::unique_ptr<FileSource>> sources;   // key = 絶対パス
    std::map<juce::String, std::unique_ptr<ModEntry>>   mods;      // key = uid + "|" + 絶対パス
    std::map<Track*, std::unique_ptr<TrackAra>>         tracks;
    MemoryBlock pendingArchive;
    std::string pendingArchiveId;
    // 別のトラックの同じファイルの修正を、新しく作る修正へ引き継ぐ用 (mods と同じ key)。
    // 書き出しは編集の外、読み込みは修正を作った直後 (編集の中) に行う決まりのため 2 段階
    struct PendingClone { MemoryBlock data; std::string fromPid; };
    std::map<juce::String, PendingClone> pendingClones;

    ARA::Host::DocumentController& controller() { return dc->getDocumentController(); }
};

juce::String sanitiseForFile(const juce::String& s)
{
    return File::createLegalFileName(s).replace(" ", "_").substring(0, 80);
}

constexpr const char* kArchiveMagic = "UTAWAVE-ARA-1";

// レンダー用: 「再生中・この位置」だけを返す再生位置 (ARA の再生役は再生時間で region を描く)
class RenderPlayHead final : public AudioPlayHead
{
public:
    double sampleRate { 48000.0 };
    int64  timeInSamples { 0 };
    Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p;
        p.setTimeInSamples(timeInSamples);
        p.setTimeInSeconds((double) timeInSamples / sampleRate);
        p.setIsPlaying(true);
        return p;
    }
};

} // namespace

//==============================================================================
struct AraHost::Impl
{
    PluginManager& pm;
    TrackManager&  tm;
    AraHost&       owner;
    std::map<juce::String, std::unique_ptr<Doc>> docs;
    std::set<juce::String> failedPlugins;
    // loadArchives で読んだ (pluginId → archiveId, data)。ドキュメント生成時に流し込む
    std::map<juce::String, std::pair<std::string, MemoryBlock>> pendingArchives;
    TransportRequestsPtr transport = std::make_shared<AraHost::TransportRequests>();

    Impl(PluginManager& p, TrackManager& t, AraHost& o) : pm(p), tm(t), owner(o) {}
    ~Impl() { clearAll(); }

    // getTypes() は一覧のコピーを返すので、要素へのポインタではなく値で返す
    std::optional<PluginDescription> findDesc(const juce::String& pluginId) const
    {
        for (const auto& d : pm.getKnownPluginList().getTypes())
            if (d.createIdentifierString() == pluginId) return d;
        return std::nullopt;
    }

    void reportOnce(const juce::String& pluginId, const juce::String& msg)
    {
        if (failedPlugins.insert(pluginId).second && owner.onError)
            owner.onError(msg);
    }

    // ── ドキュメント生成 (最初のトラック用インスタンスから ARA ファクトリを得る) ──
    Doc* ensureDoc(const juce::String& pluginId, std::unique_ptr<AudioPluginInstance>& firstInstance,
                   double sr, int bs)
    {
        if (auto it = docs.find(pluginId); it != docs.end()) return it->second.get();
        if (failedPlugins.count(pluginId) != 0) return nullptr;

        const auto desc = findDesc(pluginId);
        if (! desc.has_value())
        {
            reportOnce(pluginId, tr(u8"ARA プラグインが見つかりません。プラグインの管理で「全て再スキャン」してください。"));
            return nullptr;
        }
        String err;
        firstInstance = pm.getFormatManager().createPluginInstance(*desc, sr, bs, err);
        if (firstInstance == nullptr)
        {
            reportOnce(pluginId, tr(u8"ARA プラグインを読み込めませんでした: ") + desc->name);
            return nullptr;
        }

        ARAFactoryWrapper factory;
        juce::createARAFactoryAsync(*firstInstance, [&factory](ARAFactoryWrapper f) { factory = std::move(f); });
        if (factory.get() == nullptr)
        {
            firstInstance.reset();
            reportOnce(pluginId, tr(u8"このプラグインは ARA に対応していません: ") + desc->name);
            return nullptr;
        }

        auto doc = std::make_unique<Doc>();
        doc->pluginId = pluginId;
        doc->desc = *desc;
        doc->factory = factory;
        auto archiving = std::make_unique<Archiving>();
        auto content   = std::make_unique<ContentAccess>();
        doc->archiving = archiving.get();
        doc->content   = content.get();
        doc->dc = ARAHostDocumentController::create(factory, "Utawave",
                                                    std::make_unique<AudioAccess>(),
                                                    std::move(archiving), std::move(content),
                                                    std::make_unique<ModelUpdates>(),
                                                    std::make_unique<Playback>(transport));
        if (doc->dc == nullptr)
        {
            firstInstance.reset();
            reportOnce(pluginId, tr(u8"ARA の初期化に失敗しました: ") + desc->name);
            return nullptr;
        }

        {
            const ARAEditGuard g(doc->controller());
            auto props = AHM::MusicalContext::getEmptyProperties();
            props.name = "Utawave";
            props.orderIndex = 0;
            props.color = nullptr;
            doc->context = std::make_unique<AHM::MusicalContext>(
                AHM::ConversionFunctions<Doc*, ARA::ARAMusicalContextHostRef>::toHostRef(doc.get()),
                doc->controller(), props);
        }

        if (auto it = pendingArchives.find(pluginId); it != pendingArchives.end())
        {
            doc->pendingArchiveId = it->second.first;
            doc->pendingArchive   = std::move(it->second.second);
            pendingArchives.erase(it);
        }

        auto* raw = doc.get();
        docs.emplace(pluginId, std::move(doc));
        return raw;
    }

    // ── トラック用インスタンス ──
    TrackAra* ensureTrack(Doc& doc, Track* track, std::unique_ptr<AudioPluginInstance> instance,
                          double sr, int bs, bool& rendererChanged)
    {
        if (auto it = doc.tracks.find(track); it != doc.tracks.end()) return it->second.get();

        if (instance == nullptr)
        {
            String err;
            instance = pm.getFormatManager().createPluginInstance(doc.desc, sr, bs, err);
            if (instance == nullptr)
            {
                reportOnce(doc.pluginId, tr(u8"ARA プラグインを読み込めませんでした: ") + doc.desc.name);
                return nullptr;
            }
        }

        const auto roles = ARA::kARAPlaybackRendererRole | ARA::kARAEditorRendererRole | ARA::kARAEditorViewRole;
        auto ext = doc.dc->bindDocumentToPluginInstance(*instance, roles, roles);
        if (! ext.isValid())
        {
            reportOnce(doc.pluginId, tr(u8"ARA の初期化に失敗しました: ") + doc.desc.name);
            return nullptr;
        }

        auto ta = std::make_unique<TrackAra>();
        ta->uid = track->ensureAraUid();
        ta->playback = ext.getPlaybackRendererInterface();
        ta->editor   = ext.getEditorRendererInterface();
        ta->renderer = std::make_shared<AraTrackRenderer>(std::move(instance));
        if (auto* raw = rawExtension(ext); raw != nullptr && raw->editorViewInterface != nullptr)
            ta->editorView = std::make_unique<ARA::Host::EditorView>(raw);
        ta->seqName  = track->getName().toStdString();
        {
            const ARAEditGuard g(doc.controller());
            auto props = AHM::RegionSequence::getEmptyProperties();
            props.name = ta->seqName.c_str();
            props.orderIndex = tm.indexOf(track);
            props.musicalContextRef = doc.context->getPluginRef();
            props.color = nullptr;
            ta->sequence = std::make_unique<AHM::RegionSequence>(
                AHM::ConversionFunctions<TrackAra*, ARA::ARARegionSequenceHostRef>::toHostRef(ta.get()),
                doc.controller(), props);
        }
        // region 追加はインスタンス停止中に行うので、まず停止状態で作る
        ta->renderer->deactivate();
        track->setClipRenderer(ta->renderer);
        rendererChanged = true;

        auto* raw = ta.get();
        doc.tracks.emplace(track, std::move(ta));
        return raw;
    }

    FileSource* ensureSource(Doc& doc, const File& file)
    {
        const auto key = file.getFullPathName();
        if (auto it = doc.sources.find(key); it != doc.sources.end()) return it->second.get();

        AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> r(fm.createReaderFor(file));
        if (r == nullptr || r->lengthInSamples <= 0 || r->numChannels <= 0 || r->numChannels > 64)
            return nullptr;

        auto fs = std::make_unique<FileSource>();
        fs->file = file;
        fs->pid  = ("src:" + file.getFileName()).toStdString();
        fs->name = file.getFileNameWithoutExtension().toStdString();
        fs->length = r->lengthInSamples;
        fs->sampleRate = r->sampleRate;
        fs->channels = (int) r->numChannels;

        auto props = AHM::AudioSource::getEmptyProperties();
        props.name = fs->name.c_str();
        props.persistentID = fs->pid.c_str();
        props.sampleCount = fs->length;
        props.sampleRate = fs->sampleRate;
        props.channelCount = fs->channels;
        props.merits64BitSamples = false;
        fs->source = std::make_unique<AHM::AudioSource>(FileSource::Converter::toHostRef(fs.get()),
                                                        doc.controller(), props);
        fs->source->enableAudioSourceSamplesAccess(true);

        auto* raw = fs.get();
        doc.sources.emplace(key, std::move(fs));
        return raw;
    }

    ModEntry* ensureMod(Doc& doc, const juce::String& uid, FileSource& src)
    {
        const auto key = uid + "|" + src.file.getFullPathName();
        if (auto it = doc.mods.find(key); it != doc.mods.end()) return it->second.get();

        auto me = std::make_unique<ModEntry>();
        me->pid = ("mod:" + uid + ":" + src.file.getFileName()).toStdString();
        me->source = &src;
        auto props = AHM::AudioModification::getEmptyProperties();
        props.name = src.name.c_str();
        props.persistentID = me->pid.c_str();
        me->mod = std::make_unique<AHM::AudioModification>(
            AHM::ConversionFunctions<ModEntry*, ARA::ARAAudioModificationHostRef>::toHostRef(me.get()),
            doc.controller(), *src.source, props);

        // 別のトラックから移した/コピーしたクリップ: その修正内容を引き継ぐ (以後は別々に直せる)
        if (auto pc = doc.pendingClones.find(key); pc != doc.pendingClones.end())
        {
            const char* fromIds[] = { pc->second.fromPid.c_str() };
            const char* toIds[]   = { me->pid.c_str() };
            auto filter = juce::makeARASizedStruct(&ARA::ARARestoreObjectsFilter::audioModificationCurrentIDs);
            filter.documentData = ARA::kARAFalse;
            filter.audioModificationIDsCount   = 1;
            filter.audioModificationArchiveIDs = fromIds;
            filter.audioModificationCurrentIDs = toIds;
            const auto* f = doc.factory.get();
            doc.archiving->archiveId = (f != nullptr && f->documentArchiveID != nullptr) ? f->documentArchiveID : "";
            const bool ok = doc.controller().restoreObjectsFromArchive(Archiving::ReaderConv::toHostRef(&pc->second.data), &filter);
            (ok ? araStats().clonesRestored : araStats().cloneFailures)++;
            doc.archiving->archiveId.clear();
            doc.pendingClones.erase(pc);
        }

        auto* raw = me.get();
        doc.mods.emplace(key, std::move(me));
        return raw;
    }

    // syncTrackRegions の前 (編集の外) に呼ぶ: このトラックでまだ修正が無いファイルについて、
    // 別のトラックに同じファイルの修正があればその内容を書き出しておく (ensureMod が引き継ぐ)
    void prepareClones(Doc& doc, TrackAra& ta, const std::vector<AudioClip*>& clips)
    {
        if (doc.pendingArchive.getSize() > 0) return;   // 読み込み直後は保存データの復元に任せる
        for (auto* c : clips)
        {
            const auto path = c->getFile().getFullPathName();
            const auto key = ta.uid + "|" + path;
            if (doc.mods.count(key) != 0 || doc.pendingClones.count(key) != 0) continue;
            ModEntry* from = nullptr;
            for (auto& [k, m] : doc.mods)
                if (m->source != nullptr && m->source->file == c->getFile() && m->mod != nullptr) { from = m.get(); break; }
            if (from == nullptr) continue;

            ARA::ARAAudioModificationRef refs[] = { from->mod->getPluginRef() };
            auto filter = juce::makeARASizedStruct(&ARA::ARAStoreObjectsFilter::audioModificationRefs);
            filter.documentData = ARA::kARAFalse;
            filter.audioModificationRefsCount = 1;
            filter.audioModificationRefs = refs;
            MemoryOutputStream out;
            if (! doc.controller().storeObjectsToArchive(Archiving::WriterConv::toHostRef(&out), &filter)
                || out.getDataSize() == 0)
            {
                araStats().cloneFailures++;
                continue;
            }
            araStats().clonesStored++;
            Doc::PendingClone pc;
            pc.data.append(out.getData(), out.getDataSize());
            pc.fromPid = from->pid;
            doc.pendingClones[key] = std::move(pc);
        }
    }

    static ARA::ARAPlaybackRegionProperties regionProps(Doc& doc, TrackAra& ta, const RegionEntry& re)
    {
        auto props = AHM::PlaybackRegion::getEmptyProperties();
        props.transformationFlags = ARA::kARAPlaybackTransformationNoChanges;
        props.startInModificationTime    = re.offset;
        props.durationInModificationTime = re.dur;
        props.startInPlaybackTime        = re.start;
        props.durationInPlaybackTime     = re.dur;
        props.musicalContextRef = doc.context->getPluginRef();
        props.regionSequenceRef = ta.sequence->getPluginRef();
        props.name  = nullptr;
        props.color = nullptr;
        return props;
    }

    // ── 1 トラックの region を合わせる ──
    void syncTrackRegions(Doc& doc, TrackAra& ta, const std::vector<AudioClip*>& clips)
    {
        bool deactivated = false;
        auto ensureStopped = [&] { if (! deactivated) { ta.renderer->deactivate(); deactivated = true; } };

        const ARAEditGuard g(doc.controller());

        // 消えたクリップ / ファイルが変わったクリップの region を外す
        std::set<AudioClip*> want(clips.begin(), clips.end());
        for (auto it = ta.regions.begin(); it != ta.regions.end();)
        {
            auto* c = it->first;
            const bool keep = want.count(c) != 0 && c->getFile() == it->second->file;
            if (keep) { ++it; continue; }
            ensureStopped();
            it = ta.regions.erase(it);   // region の破棄で renderer からも外れる
        }

        for (auto* c : clips)
        {
            auto it = ta.regions.find(c);
            if (it == ta.regions.end())
            {
                auto* src = ensureSource(doc, c->getFile());
                if (src == nullptr) continue;
                auto* mod = ensureMod(doc, ta.uid, *src);
                auto re = std::make_unique<RegionEntry>();
                re->file = c->getFile();
                re->mod = mod;
                re->start = c->getStartPosition();
                re->dur = c->getDuration();
                re->offset = c->getFileOffset();
                re->region = std::make_unique<AHM::PlaybackRegion>(
                    AHM::ConversionFunctions<RegionEntry*, ARA::ARAPlaybackRegionHostRef>::toHostRef(re.get()),
                    doc.controller(), *mod->mod, regionProps(doc, ta, *re));
                ensureStopped();
                ta.editor.add(*re->region);
                it = ta.regions.emplace(c, std::move(re)).first;
            }

            auto& re = *it->second;
            if (! juce::exactlyEqual(re.start, c->getStartPosition())
                || ! juce::exactlyEqual(re.dur, c->getDuration())
                || ! juce::exactlyEqual(re.offset, c->getFileOffset()))
            {
                re.start = c->getStartPosition();
                re.dur = c->getDuration();
                re.offset = c->getFileOffset();
                re.region->update(regionProps(doc, ta, re));
            }

            const bool wantPlay = c->getAra().isRendered();
            if (wantPlay != re.inPlayback)
            {
                ensureStopped();
                if (wantPlay) ta.playback.add(*re.region);
                else          ta.playback.remove(*re.region);
                re.inPlayback = wantPlay;
            }
        }

        // 生成直後は停止状態で作るので、変更の有無に関わらず再開させる (停止中でなければ何もしない)
        juce::ignoreUnused(deactivated);
        ta.renderer->reactivate();
    }

    void destroyTrack(Doc& doc, std::map<Track*, std::unique_ptr<TrackAra>>::iterator it, bool trackAlive)
    {
        auto& ta = *it->second;
        if (auto* inst = ta.renderer->getInstance())
            if (owner.onInstanceWillBeDestroyed) owner.onInstanceWillBeDestroyed(inst);
        ta.editorView.reset();
        {
            const ARAEditGuard g(doc.controller());
            ta.renderer->deactivate();
            ta.regions.clear();
            ta.playback = {};
            ta.editor   = {};
            ta.sequence.reset();
        }
        ta.renderer->releaseInstance();
        if (trackAlive)
            it->first->setClipRenderer(nullptr);
        doc.tracks.erase(it);
    }

    void destroyDoc(Doc& doc)
    {
        for (auto it = doc.tracks.begin(); it != doc.tracks.end(); it = doc.tracks.begin())
            destroyTrack(doc, it, tm.indexOf(it->first) >= 0);
        if (doc.dc != nullptr)
        {
            for (auto& [k, fs] : doc.sources)
                if (fs->source) fs->source->enableAudioSourceSamplesAccess(false);
            const ARAEditGuard g(doc.controller());
            doc.mods.clear();
            doc.sources.clear();
            doc.context.reset();
        }
        doc.dc.reset();
    }

    void clearAll()
    {
        for (auto& [id, d] : docs) destroyDoc(*d);
        docs.clear();
        failedPlugins.clear();
    }

    bool sync(const AppSettings& settings, double sr, int bs)
    {
        if (sr <= 0.0) sr = 48000.0;
        if (bs <= 0)   bs = 512;
        bool rendererChanged = false;

        // 望ましい状態: (pluginId → (Track → 再生レーンの ARA クリップ群))
        std::map<juce::String, std::map<Track*, std::vector<AudioClip*>>> want;
        for (int ti = 0; ti < tm.getTrackCount(); ++ti)
        {
            auto* t = tm.getTrack(ti);
            if (t == nullptr || t->isMidiTrack() || t->isClickTrack() || t->isFolderTrack()
                || t->isAppCaptureTrack())
                continue;
            const int playLane = t->getPlayLaneIndex();
            auto* lane = (t->getLaneCount() > 0) ? t->getLane(playLane) : nullptr;
            if (lane == nullptr) continue;

            juce::String trackPlugin;   // 1 トラック 1 種類 (最初に見つかった ARA プラグイン)
            for (auto& cp : lane->clips)
            {
                const auto& ara = cp->getAra();
                if (! ara.isActive()) continue;
                if (trackPlugin.isEmpty()) trackPlugin = ara.pluginId;
                if (ara.pluginId == trackPlugin)
                    want[trackPlugin][t].push_back(cp.get());
            }
        }

        // 不要になったトラック (ARA クリップが無くなった / トラック削除) を片付ける
        for (auto& [pid, doc] : docs)
        {
            auto wIt = want.find(pid);
            for (auto it = doc->tracks.begin(); it != doc->tracks.end();)
            {
                const bool alive = tm.indexOf(it->first) >= 0;
                const bool needed = alive && wIt != want.end() && wIt->second.count(it->first) != 0;
                if (needed) { ++it; continue; }
                auto next = std::next(it);
                destroyTrack(*doc, it, alive);
                rendererChanged = true;
                it = next;
            }
        }

        for (auto& [pid, trackMap] : want)
        {
            std::unique_ptr<AudioPluginInstance> firstInstance;
            auto* doc = ensureDoc(pid, firstInstance, sr, bs);
            if (doc == nullptr) continue;

            doc->content->setMusic(settings);
            if (doc->content->takeChanged())
            {
                const ARAEditGuard g(doc->controller());   // 内容更新の通知は編集中に送る決まり
                doc->controller().updateMusicalContextContent(doc->context->getPluginRef(), nullptr,
                                                              ARA::ContentUpdateScopes::timelineIsAffected());
            }

            for (auto& [track, clips] : trackMap)
            {
                auto* ta = ensureTrack(*doc, track, std::move(firstInstance), sr, bs, rendererChanged);
                firstInstance.reset();
                if (ta == nullptr) continue;
                // 復元で再生役が外れていたら付け直す (トラック削除の Undo 等)
                if (track->getClipRenderer() != ta->renderer)
                {
                    track->setClipRenderer(ta->renderer);
                    rendererChanged = true;
                }
                prepareClones(*doc, *ta, clips);
                syncTrackRegions(*doc, *ta, clips);
            }
            doc->pendingClones.clear();   // 使われなかった分 (ファイルを読めなかった等) は捨てる

            pruneMissingSources(*doc);
            // プラグインが溜めた更新 (解析の進み具合など) を受け取る。ARA ではホストが
            // message thread で定期的に呼ぶ決まり
            doc->controller().notifyModelUpdates();

            // 保存されていた編集データの流し込み (オブジェクトが揃った最初の sync で 1 回)
            if (doc->pendingArchive.getSize() > 0)
            {
                doc->archiving->archiveId = doc->pendingArchiveId;
                const ARAEditGuard g(doc->controller());
                doc->controller().restoreObjectsFromArchive(
                    Archiving::ReaderConv::toHostRef(&doc->pendingArchive), nullptr);
                doc->pendingArchive.reset();
                doc->archiving->archiveId.clear();
            }
        }
        return rendererChanged;
    }

    // ファイルが無くなった (別名で保存による移動 / 削除) ソースと、どの region からも使われて
    // いないその修正を外す。persistentID (ファイル名ベース) の重複を防ぐため
    void pruneMissingSources(Doc& doc)
    {
        std::set<ModEntry*> used;
        for (auto& [t, ta] : doc.tracks)
            for (auto& [c, re] : ta->regions) used.insert(re->mod);

        std::vector<juce::String> deadMods, deadSources;
        std::set<FileSource*> stillNeeded;
        for (auto& [k, me] : doc.mods)
        {
            if (used.count(me.get()) == 0 && ! me->source->file.existsAsFile()) deadMods.push_back(k);
            else stillNeeded.insert(me->source);
        }
        for (auto& [k, fs] : doc.sources)
            if (stillNeeded.count(fs.get()) == 0 && ! fs->file.existsAsFile()) deadSources.push_back(k);
        if (deadMods.empty() && deadSources.empty()) return;

        // 音声アクセスの無効化は編集状態の外で行う (プラグインがここで reader を閉じる)
        for (auto& k : deadSources)
            if (auto& fs = doc.sources[k]; fs && fs->source) fs->source->enableAudioSourceSamplesAccess(false);

        const ARAEditGuard g(doc.controller());
        for (auto& k : deadMods)    doc.mods.erase(k);
        for (auto& k : deadSources) doc.sources.erase(k);
    }

    bool saveArchives(const File& dir)
    {
        bool ok = true;
        for (auto& [pid, doc] : docs)
        {
            if (doc->dc == nullptr || doc->mods.empty()) continue;
            MemoryOutputStream data;
            if (! doc->controller().storeObjectsToArchive(Archiving::WriterConv::toHostRef(&data), nullptr))
            {
                ok = false;
                continue;
            }
            if (! dir.isDirectory() && ! dir.createDirectory()) return false;

            const auto* f = doc->factory.get();
            MemoryOutputStream out;
            out.writeString(kArchiveMagic);
            out.writeString(pid);
            out.writeString(f != nullptr && f->documentArchiveID != nullptr ? juce::String(f->documentArchiveID) : juce::String());
            out.writeInt64((int64) data.getDataSize());
            out.write(data.getData(), data.getDataSize());

            auto target = dir.getChildFile(sanitiseForFile(pid) + ".araarchive");
            auto tmp = target.getSiblingFile(target.getFileName() + ".tmp");
            if (! tmp.replaceWithData(out.getData(), out.getDataSize()) || ! tmp.moveFileTo(target))
            {
                tmp.deleteFile();
                ok = false;
            }
        }
        return ok;
    }

    void loadArchives(const File& dir)
    {
        pendingArchives.clear();
        if (! dir.isDirectory()) return;
        for (const auto& f : dir.findChildFiles(File::findFiles, false, "*.araarchive"))
        {
            MemoryBlock mb;
            if (! f.loadFileAsData(mb)) continue;
            MemoryInputStream in(mb, false);
            if (in.readString() != kArchiveMagic) continue;
            const auto pid = in.readString();
            const auto aid = in.readString();
            const auto len = in.readInt64();
            if (pid.isEmpty() || len <= 0 || len > in.getNumBytesRemaining()) continue;
            MemoryBlock data;
            data.setSize((size_t) len);
            if (in.read(data.getData(), (int) len) != (int) len) continue;
            pendingArchives[pid] = { aid.toStdString(), std::move(data) };
        }
    }

    // エディタを開く前に、そのトラックの ARA クリップを選択として伝える (Melodyne はこれを表示する)
    void selectForEditor(Track* t, AudioClip* focus)
    {
        for (auto& [pid, doc] : docs)
        {
            auto it = doc->tracks.find(t);
            if (it == doc->tracks.end() || it->second->editorView == nullptr) continue;
            auto& ta = *it->second;
            std::vector<ARA::ARAPlaybackRegionRef> refs;
            if (auto r = ta.regions.find(focus); r != ta.regions.end())
                refs.push_back(r->second->region->getPluginRef());
            for (auto& [c, re] : ta.regions)
                if (c != focus) refs.push_back(re->region->getPluginRef());
            ARA::ARARegionSequenceRef seq = ta.sequence->getPluginRef();
            ARA::ARAViewSelection sel {};
            sel.structSize = sizeof(ARA::ARAViewSelection);
            sel.playbackRegionRefsCount = refs.size();
            sel.playbackRegionRefs = refs.data();
            sel.regionSequenceRefsCount = 1;
            sel.regionSequenceRefs = &seq;
            sel.timeRange = nullptr;
            ta.editorView->notifySelection(&sel);
        }
    }

    juce::String debugStatus()
    {
        juce::String out;
        auto& st = araStats();
        out << "readers=" << st.readersCreated.load() << " openFail=" << st.readerOpenFailures.load()
            << " reads=" << st.reads.load() << " readFail=" << st.readFailures.load()
            << " clonesStored=" << st.clonesStored.load() << " clonesRestored=" << st.clonesRestored.load()
            << " cloneFail=" << st.cloneFailures.load();
        for (auto& [pid, doc] : docs)
        {
            out << "\n[" << doc->desc.name << "] sources=" << (int) doc->sources.size()
                << " mods=" << (int) doc->mods.size() << " tracks=" << (int) doc->tracks.size();
            for (auto& [t, ta] : doc->tracks)
            {
                int inPlay = 0;
                for (auto& [c, re] : ta->regions) inPlay += re->inPlayback ? 1 : 0;
                out << "\n  track regions=" << (int) ta->regions.size() << " playing=" << inPlay
                    << " editorView=" << (ta->editorView != nullptr ? 1 : 0);
            }
            for (auto& [k, fs] : doc->sources)
            {
                const auto incomplete = doc->controller().isAudioSourceContentAnalysisIncomplete(
                    fs->source->getPluginRef(), ARA::kARAContentTypeNotes);
                out << "\n  source " << fs->file.getFileName() << " ch=" << fs->channels
                    << " sr=" << fs->sampleRate << " len=" << fs->length
                    << " notesAnalysisIncomplete=" << (incomplete ? 1 : 0);
            }
        }
        return out;
    }

    // 再生に使う (バイパスしていない) クリップの元音声の解析がまだ終わっていないか
    bool analysisPending()
    {
        for (auto& [pid, doc] : docs)
        {
            if (doc->dc == nullptr) continue;
            doc->controller().notifyModelUpdates();
            std::set<FileSource*> used;
            for (auto& [t, ta] : doc->tracks)
                for (auto& [c, re] : ta->regions)
                    if (re->inPlayback && re->mod != nullptr) used.insert(re->mod->source);
            for (auto* fs : used)
                if (fs->source != nullptr
                    && doc->controller().isAudioSourceContentAnalysisIncomplete(
                           fs->source->getPluginRef(), ARA::kARAContentTypeNotes))
                    return true;
        }
        return false;
    }

    // 解析中の音声ファイル (絶対パス → 進み具合 0..1・不明は -1)。クリップの表示用
    std::map<juce::String, float> analysingFiles()
    {
        std::map<juce::String, float> out;
        for (auto& [pid, doc] : docs)
        {
            if (doc->dc == nullptr) continue;
            doc->controller().notifyModelUpdates();
            std::set<FileSource*> used;
            for (auto& [t, ta] : doc->tracks)
                for (auto& [c, re] : ta->regions)
                    if (re->mod != nullptr) used.insert(re->mod->source);
            for (auto* fs : used)
                if (fs->source != nullptr
                    && doc->controller().isAudioSourceContentAnalysisIncomplete(
                           fs->source->getPluginRef(), ARA::kARAContentTypeNotes))
                    out[fs->file.getFullPathName()] = (fs->analysisProgress >= 0.0f && fs->analysisProgress < 1.0f)
                                                          ? fs->analysisProgress : -1.0f;
        }
        return out;
    }

    // 1 クリップの ARA の音を WAV に書き出す。そのクリップの region だけを持つ使い捨ての
    // インスタンスで非リアルタイムに描く (隣のクリップの音が混ざらない・再生中のインスタンスに触れない)
    bool renderClip(Track* t, AudioClip* c, const File& outFile, double sr, int bs, String& err)
    {
        if (sr <= 0.0) sr = 48000.0;
        if (bs <= 0)   bs = 512;
        Doc* doc = nullptr;
        RegionEntry* re = nullptr;
        for (auto& [pid, d] : docs)
            if (auto it = d->tracks.find(t); it != d->tracks.end())
                if (auto r = it->second->regions.find(c); r != it->second->regions.end())
                { doc = d.get(); re = r->second.get(); break; }
        if (doc == nullptr || re == nullptr || re->region == nullptr)
        {
            err = tr(u8"ARA の準備ができていません。少し待ってからもう一度お試しください。");
            return false;
        }
        doc->controller().notifyModelUpdates();
        if (re->mod != nullptr && re->mod->source != nullptr
            && doc->controller().isAudioSourceContentAnalysisIncomplete(
                   re->mod->source->source->getPluginRef(), ARA::kARAContentTypeNotes))
        {
            err = tr(u8"ARA プラグインの解析が終わっていません。少し待ってからもう一度お試しください。");
            return false;
        }

        String e;
        auto inst = pm.getFormatManager().createPluginInstance(doc->desc, sr, bs, e);
        if (inst == nullptr)
        {
            err = tr(u8"ARA プラグインを読み込めませんでした: ") + doc->desc.name;
            return false;
        }
        // knownRoles はホストが扱える役割すべて (ARA の決まり)、割り当てるのは再生役だけ
        const auto knownRoles = ARA::kARAPlaybackRendererRole | ARA::kARAEditorRendererRole | ARA::kARAEditorViewRole;
        auto ext = doc->dc->bindDocumentToPluginInstance(*inst, knownRoles, ARA::kARAPlaybackRendererRole);
        if (! ext.isValid())
        {
            err = tr(u8"ARA の初期化に失敗しました: ") + doc->desc.name;
            return false;
        }
        auto pb = ext.getPlaybackRendererInterface();
        {
            const ARAEditGuard g(doc->controller());
            pb.add(*re->region);
        }

        inst->setNonRealtime(true);
        inst->setRateAndBufferSizeDetails(sr, bs);
        inst->prepareToPlay(sr, bs);
        const int lat = juce::jmax(0, inst->getLatencySamples());
        const int procCh = juce::jmax(2, inst->getTotalNumInputChannels(), inst->getTotalNumOutputChannels());
        const int outCh  = (re->mod != nullptr && re->mod->source != nullptr && re->mod->source->channels == 1) ? 1 : 2;
        const int64 total = (int64) std::llround(c->getDuration() * sr);
        const int64 startSample = (int64) std::llround(c->getStartPosition() * sr);

        bool ok = total > 0;
        {
            std::unique_ptr<AudioFormatWriter> writer;
            if (ok)
            {
                outFile.getParentDirectory().createDirectory();
                outFile.deleteFile();
                std::unique_ptr<OutputStream> os = std::make_unique<FileOutputStream>(outFile);
                if (! static_cast<FileOutputStream*>(os.get())->openedOk()) ok = false;
                else
                {
                    using SF = AudioFormatWriterOptions::SampleFormat;
                    WavAudioFormat wav;
                    writer = wav.createWriterFor(os, AudioFormatWriterOptions{}
                                                         .withSampleRate(sr).withNumChannels(outCh)
                                                         .withBitsPerSample(32).withSampleFormat(SF::floatingPoint));
                    ok = writer != nullptr;
                }
            }

            RenderPlayHead ph;
            ph.sampleRate = sr;
            inst->setPlayHead(&ph);
            AudioBuffer<float> buf(procCh, bs);
            MidiBuffer midi;
            int64 rendered = 0, written = 0;
            const int64 needed = total + lat;
            while (ok && rendered < needed)
            {
                const int n = (int) juce::jmin<int64>(bs, needed - rendered);
                AudioBuffer<float> view(buf.getArrayOfWritePointers(), procCh, n);
                view.clear();
                ph.timeInSamples = startSample - lat + rendered;   // 遅延ぶん前から描いて頭を揃える
                inst->processBlock(view, midi);
                const int skip = (int) juce::jlimit<int64>(0, n, lat - rendered);
                const int keep = (int) juce::jmin<int64>(n - skip, total - written);
                if (keep > 0)
                {
                    // 異常値 (NaN/Inf/巨大値) は書かない
                    for (int ch = 0; ch < procCh; ++ch)
                    {
                        auto* d = view.getWritePointer(ch);
                        for (int i = skip; i < skip + keep; ++i)
                            if (! (std::abs(d[i]) <= 8.0f)) d[i] = 0.0f;
                    }
                    const float* ptrs[2] = { view.getReadPointer(0) + skip,
                                             view.getReadPointer(juce::jmin(1, procCh - 1)) + skip };
                    ok = writer->writeFromFloatArrays(ptrs, outCh, keep);
                    written += keep;
                }
                rendered += n;
            }
            inst->setPlayHead(nullptr);
        }
        inst->releaseResources();
        {
            const ARAEditGuard g(doc->controller());
            pb.remove(*re->region);
        }
        pb = {};
        inst.reset();

        if (! ok)
        {
            outFile.deleteFile();
            err = tr(u8"音声ファイルを書き出せませんでした。ディスクの空き容量を確認してください。");
        }
        return ok;
    }

    AudioPluginInstance* editorInstance(Track* t)
    {
        for (auto& [pid, doc] : docs)
            if (auto it = doc->tracks.find(t); it != doc->tracks.end())
                return it->second->renderer->getInstance();
        return nullptr;
    }
};

//==============================================================================
AraHost::AraHost(PluginManager& p, TrackManager& t) : impl(std::make_unique<Impl>(p, t, *this)) {}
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
    if (auto d = impl->findDesc(pluginId)) return d->name;
    return "ARA";
}

bool AraHost::sync(const AppSettings& s, double sr, int bs) { return impl->sync(s, sr, bs); }
void AraHost::setTransportRequests(TransportRequests r) { *impl->transport = std::move(r); }
juce::AudioPluginInstance* AraHost::getEditorInstance(Track* t) { return impl->editorInstance(t); }
void AraHost::selectForEditor(Track* t, AudioClip* c) { impl->selectForEditor(t, c); }
juce::String AraHost::getDebugStatus() { return impl->debugStatus(); }
void AraHost::clear() { impl->clearAll(); impl->pendingArchives.clear(); }
bool AraHost::saveArchives(const juce::File& d) { return impl->saveArchives(d); }
void AraHost::loadArchives(const juce::File& d) { impl->loadArchives(d); }
bool AraHost::isAnalysisPending() { return impl->analysisPending(); }
std::map<juce::String, float> AraHost::getAnalysingFiles() { return impl->analysingFiles(); }
bool AraHost::renderClipToFile(Track* t, AudioClip* c, const juce::File& f, double sr, int bs, juce::String& err)
{
    return impl->renderClip(t, c, f, sr, bs, err);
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
void AraHost::loadArchives(const juce::File&) {}
bool AraHost::isAnalysisPending() { return false; }
std::map<juce::String, float> AraHost::getAnalysingFiles() { return {}; }
bool AraHost::renderClipToFile(Track*, AudioClip*, const juce::File&, double, int, juce::String& err)
{
    err = "ARA is not available in this build";
    return false;
}

#endif
