// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

#if UTAWAVE_ARA_ENABLED && JUCE_PLUGINHOST_ARA
#include "AraHost.h"
#include "AraMusicMath.h"
#include <ARA_Library/Dispatch/ARAHostDispatch.h>
#include <atomic>
#include <mutex>
#include <set>
#include <string>
#include <vector>

// ARA プラグインから呼ばれる窓口 (音声を読む / 編集データの読み書き / テンポと拍子 / 解析の知らせ / 再生の操作)。
// プラグインのどのスレッドから呼ばれるか分からないものは、TrackManager などに触れない

// 自分のオブジェクトのポインタを、プラグインへ渡す札 (HostRef) に替える / 札から戻す
namespace AraRef
{
    template <typename HostRef, typename T>
    HostRef to(T* object) { return juce::ARAHostModel::ConversionFunctions<T*, HostRef>::toHostRef(object); }
    template <typename T, typename HostRef>
    T* from(HostRef ref)  { return juce::ARAHostModel::ConversionFunctions<T*, HostRef>::fromHostRef(ref); }
}

// 切り分け用の数 (プラグインのスレッドからも増える)
struct AraStats
{
    std::atomic<int> readersCreated { 0 }, readerOpenFailures { 0 }, reads { 0 }, readFailures { 0 };
    std::atomic<int> clonesStored { 0 }, clonesRestored { 0 }, cloneFailures { 0 };
    std::atomic<int> archiveRestores { 0 };       // 保存データをプラグインへ渡した回数
    std::atomic<int> staleSourcesSkipped { 0 };   // 開き直した時、中身が変わっていて戻さなかった保存データの数

    static AraStats& get() { static AraStats s; return s; }
};

// プラグインへ渡す音声ファイル 1 つ (ARA の AudioSource)。file / channels は作った後に変わらない
struct AraAudioFile
{
    // 毎回の同期で見る安い目印。変わっていた時だけ中身の指紋を取り直す
    struct Stamp
    {
        juce::int64 size { -1 }, modified { 0 };
        static Stamp of(const juce::File& f) { return { f.getSize(), f.getLastModificationTime().toMilliseconds() }; }
        bool operator==(const Stamp& o) const { return size == o.size && modified == o.modified; }
    };

    juce::File  file;
    juce::int64 signature { 0 };   // 中身の指紋。保存データにも書き、開き直した時に照合する
    Stamp       stamp;
    std::string pid, name;
    juce::int64 length { 0 };
    double      sampleRate { 0.0 };
    int         channels { 0 };
    float       analysisProgress { -1.0f };   // プラグインが知らせてきた解析の進み具合 (0..1・まだ無ければ -1)
    std::unique_ptr<juce::ARAHostModel::AudioSource> source;
};

//==============================================================================
// 音声を読む。読み手ごとに専用の AudioFormatReader を持つ
class AraAudioAccess final : public ARA::Host::AudioAccessControllerInterface
{
public:
    AraAudioAccess() { formats.registerBasicFormats(); }

    ARA::ARAAudioReaderHostRef createAudioReaderForSource(ARA::ARAAudioSourceHostRef sourceRef, bool use64) noexcept override
    {
        const auto* source = AraRef::from<AraAudioFile>(sourceRef);
        auto r = std::make_unique<Reader>();
        r->use64 = use64;
        r->channels = source->channels;
        {
            const std::lock_guard<std::mutex> g(formatsLock);
            r->reader.reset(formats.createReaderFor(source->file));
        }
        ++AraStats::get().readersCreated;
        if (r->reader == nullptr) ++AraStats::get().readerOpenFailures;
        return AraRef::to<ARA::ARAAudioReaderHostRef>(r.release());
    }

    bool readAudioSamples(ARA::ARAAudioReaderHostRef ref, ARA::ARASamplePosition pos,
                          ARA::ARASampleCount count, void* const buffers[]) noexcept override
    {
        ++AraStats::get().reads;
        const bool ok = read(AraRef::from<Reader>(ref), pos, count, reinterpret_cast<float* const*>(buffers));
        if (! ok) ++AraStats::get().readFailures;
        return ok;
    }

    void destroyAudioReader(ARA::ARAAudioReaderHostRef ref) noexcept override { delete AraRef::from<Reader>(ref); }

private:
    struct Reader
    {
        std::unique_ptr<juce::AudioFormatReader> reader;
        bool use64 { false };
        int  channels { 0 };
    };

    static bool read(Reader* r, ARA::ARASamplePosition pos, ARA::ARASampleCount count, float* const* dst)
    {
        if (r == nullptr || r->reader == nullptr || r->use64 || count < 0 || r->channels <= 0 || r->channels > 64) return false;
        float* ptrs[64];
        for (ARA::ARASampleCount done = 0; done < count;)
        {
            const int n = (int) juce::jmin<ARA::ARASampleCount>(count - done, 1 << 20);
            for (int c = 0; c < r->channels; ++c) ptrs[c] = dst[c] + done;
            if (! r->reader->read(ptrs, r->channels, pos + done, n)) return false;
            done += n;
        }
        return true;
    }

    juce::AudioFormatManager formats;
    std::mutex formatsLock;
};

//==============================================================================
// 編集データの読み書き。読む元は MemoryBlock、書く先は MemoryOutputStream
class AraArchiving final : public ARA::Host::ArchivingControllerInterface
{
public:
    std::string archiveId;   // 今渡している保存データの種類 (プラグインが尋ねてくる)

    ARA::ARASize getArchiveSize(ARA::ARAArchiveReaderHostRef r) noexcept override
    {
        return (ARA::ARASize) AraRef::from<juce::MemoryBlock>(r)->getSize();
    }
    bool readBytesFromArchive(ARA::ARAArchiveReaderHostRef r, ARA::ARASize pos, ARA::ARASize len,
                              ARA::ARAByte buffer[]) noexcept override
    {
        auto* mb = AraRef::from<juce::MemoryBlock>(r);
        if (pos > mb->getSize() || len > mb->getSize() - pos) return false;
        std::memcpy(buffer, juce::addBytesToPointer(mb->getData(), pos), len);
        return true;
    }
    bool writeBytesToArchive(ARA::ARAArchiveWriterHostRef w, ARA::ARASize pos, ARA::ARASize len,
                             const ARA::ARAByte buffer[]) noexcept override
    {
        auto* os = AraRef::from<juce::MemoryOutputStream>(w);
        return os->setPosition((juce::int64) pos) && os->write(buffer, len);
    }
    void notifyDocumentArchivingProgress(float) noexcept override {}
    void notifyDocumentUnarchivingProgress(float) noexcept override {}
    ARA::ARAPersistentID getDocumentArchiveID(ARA::ARAArchiveReaderHostRef) noexcept override
    {
        return archiveId.empty() ? nullptr : archiveId.c_str();
    }
};

//==============================================================================
// 曲のテンポと拍子。message thread で書き、プラグインはどのスレッドから読んでもよい (読み手は写しを持つ)
class AraMusicContent final : public ARA::Host::ContentAccessControllerInterface
{
public:
    // 変わったら true
    bool setMusic(const AppSettings& s)
    {
        std::vector<ARA::ARAContentTempoEntry> newTempo;
        for (auto& p : AraMusicMath::tempoMap(s))      newTempo.push_back({ p.timeSec, p.quarters });
        std::vector<ARA::ARAContentBarSignature> newBars;
        for (auto& b : AraMusicMath::barSignatures(s)) newBars.push_back({ b.numerator, b.denominator, b.quarters });

        const std::lock_guard<std::mutex> g(lock);
        const auto same = [](const auto& a, const auto& b)
        {
            return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(a[0])) == 0;
        };
        if (same(newTempo, tempo) && same(newBars, bars)) return false;
        tempo = std::move(newTempo);
        bars  = std::move(newBars);
        return true;
    }

    bool isMusicalContextContentAvailable(ARA::ARAMusicalContextHostRef, ARA::ARAContentType t) noexcept override
    {
        return t == ARA::kARAContentTypeTempoEntries || t == ARA::kARAContentTypeBarSignatures;
    }
    ARA::ARAContentGrade getMusicalContextContentGrade(ARA::ARAMusicalContextHostRef, ARA::ARAContentType) noexcept override
    {
        return ARA::kARAContentGradeAdjusted;
    }
    ARA::ARAContentReaderHostRef createMusicalContextContentReader(ARA::ARAMusicalContextHostRef ref, ARA::ARAContentType t,
                                                                   const ARA::ARAContentTimeRange*) noexcept override
    {
        if (! isMusicalContextContentAvailable(ref, t)) return nullptr;
        auto r = std::make_unique<Reader>();
        r->type = t;
        const std::lock_guard<std::mutex> g(lock);
        if (t == ARA::kARAContentTypeTempoEntries) r->tempo = tempo;
        else                                       r->bars  = bars;
        return AraRef::to<ARA::ARAContentReaderHostRef>(r.release());
    }
    // 音声の中身 (音符など) は、こちらからは何も教えない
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
        const auto* r = AraRef::from<Reader>(ref);
        return (ARA::ARAInt32) (r->type == ARA::kARAContentTypeTempoEntries ? r->tempo.size() : r->bars.size());
    }
    const void* getContentReaderDataForEvent(ARA::ARAContentReaderHostRef ref, ARA::ARAInt32 i) noexcept override
    {
        if (i < 0 || i >= getContentReaderEventCount(ref)) return nullptr;
        const auto* r = AraRef::from<Reader>(ref);
        if (r->type == ARA::kARAContentTypeTempoEntries) return &r->tempo[(size_t) i];
        return &r->bars[(size_t) i];
    }
    void destroyContentReader(ARA::ARAContentReaderHostRef ref) noexcept override { delete AraRef::from<Reader>(ref); }

private:
    struct Reader
    {
        ARA::ARAContentType type {};
        std::vector<ARA::ARAContentTempoEntry>   tempo;
        std::vector<ARA::ARAContentBarSignature> bars;
    };

    std::mutex lock;
    std::vector<ARA::ARAContentTempoEntry>   tempo;
    std::vector<ARA::ARAContentBarSignature> bars;
};

//==============================================================================
// 解析の進み具合と、編集されたことの知らせ (notifyModelUpdates の中 = message thread で届く)
class AraModelUpdates final : public ARA::Host::ModelUpdateControllerInterface
{
public:
    explicit AraModelUpdates(std::function<void()> onEdited) : edited(std::move(onEdited)) {}

    void notifyAudioSourceAnalysisProgress(ARA::ARAAudioSourceHostRef ref, ARA::ARAAnalysisProgressState state,
                                           float value) noexcept override
    {
        const bool done = state == ARA::kARAAnalysisProgressCompleted;
        if (done) analysing.erase(ref);
        else      analysing.insert(ref);
        quietUntilMs = juce::Time::getMillisecondCounterHiRes() + 2000.0;

        if (auto* source = AraRef::from<AraAudioFile>(ref))
            source->analysisProgress = done ? 1.0f : juce::jlimit(0.0f, 1.0f, value);
    }
    void notifyAudioModificationContentChanged(ARA::ARAAudioModificationHostRef, const ARA::ARAContentTimeRange*,
                                               ARA::ContentUpdateScopes) noexcept override
    {
        // 開いた直後の復元と解析の完了でも届くので、その間は編集とみなさない
        if (edited && analysing.empty() && juce::Time::getMillisecondCounterHiRes() > quietUntilMs)
            edited();
    }
    void notifyAudioSourceContentChanged(ARA::ARAAudioSourceHostRef, const ARA::ARAContentTimeRange*,
                                         ARA::ContentUpdateScopes) noexcept override {}
    void notifyPlaybackRegionContentChanged(ARA::ARAPlaybackRegionHostRef, const ARA::ARAContentTimeRange*,
                                            ARA::ContentUpdateScopes) noexcept override {}
    void notifyDocumentDataChanged() noexcept override {}

private:
    std::function<void()> edited;
    std::set<ARA::ARAAudioSourceHostRef> analysing;
    double quietUntilMs { juce::Time::getMillisecondCounterHiRes() + 3000.0 };
};

//==============================================================================
// プラグインからの再生の操作 (Melodyne の小節バーのクリック = 位置の移動など)。どのスレッドから来ても
// message thread へ移す。AraHost が先に消えても weak_ptr が切れるだけで安全。
//
// 再生中に小節バーを押すと、押した所から再生を続ける。Melodyne は、続けて 2 回押すと 2 回目を「停止 → 位置の移動」と
// 送ってくるので、位置を動かした直後の停止は受けない (音符の画面のダブルクリックは、いきなり停止から始まるので止まる)。
// Melodyne 4 は、1 回目から「停止 → 位置の移動」と送ってくる。音符の画面のダブルクリックは停止だけなので、
// 停止にすぐ続けて位置が届いたら、停止のほうを受けない (Melodyne 5 では、それが音符の画面のダブルクリックになる)
class AraPlaybackRequests final : public ARA::Host::PlaybackControllerInterface
{
public:
    AraPlaybackRequests(std::weak_ptr<AraHost::TransportRequests> r, bool stopsBeforeMoving)
        : requests(std::move(r)), stopBeforeMoveIsAClick(stopsBeforeMoving) {}

    static bool stopsBeforeMoving(const juce::PluginDescription& d)
    {
        return d.name.startsWithIgnoreCase("Melodyne") && d.version.getIntValue() == 4;
    }

    void requestStartPlayback() noexcept override { post([](auto& r) { if (r.play) r.play(); }); }
    void requestStopPlayback() noexcept override
    {
        if (juce::Time::getMillisecondCounterHiRes() - lastMoveMs.load() < kSecondClickMs) return;
        // 続けて届く位置の移動は、この処理が呼ばれる前に moves を進める
        post([moved = moves, before = moves->load(), wait = stopBeforeMoveIsAClick](auto& r)
        {
            if (wait && moved->load() != before) return;
            if (r.stop) r.stop();
        });
    }
    void requestSetPlaybackPosition(ARA::ARATimePosition t) noexcept override
    {
        lastMoveMs = juce::Time::getMillisecondCounterHiRes();
        ++*moves;
        post([t](auto& r) { if (r.seek) r.seek(juce::jmax(0.0, (double) t)); });
    }
    void requestSetCycleRange(ARA::ARATimePosition start, ARA::ARATimeDuration dur) noexcept override
    {
        post([start, dur](auto& r)
        {
            // 長さ 0 の範囲 = ループを消した (プラグインによってはこの形で解除を伝えてくる)
            if (dur <= 1.0e-3) { if (r.enableLoop) r.enableLoop(false); }
            else if (r.setLoopRange) r.setLoopRange(juce::jmax(0.0, (double) start), (double) (start + dur));
        });
    }
    void requestEnableCycle(bool enable) noexcept override
    {
        post([enable](auto& r) { if (r.enableLoop) r.enableLoop(enable); });
    }

private:
    template <typename Fn>
    void post(Fn fn)
    {
        juce::MessageManager::callAsync([w = requests, fn] { if (auto r = w.lock()) fn(*r); });
    }
    static constexpr double kSecondClickMs = 1000.0;   // OS のダブルクリックの間隔 (普通は 500ms) より長めに
    std::weak_ptr<AraHost::TransportRequests> requests;
    const bool stopBeforeMoveIsAClick;
    std::atomic<double> lastMoveMs { -1.0e9 };
    const std::shared_ptr<std::atomic<int>> moves { std::make_shared<std::atomic<int>>(0) };   // 位置の移動が届いた回数
};
#endif
