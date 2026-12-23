// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "Track.h"
#include <cstring>

class TrackManager
{
public:
    ~TrackManager();
    TrackManager(juce::AudioFormatManager& fmt);

    // insertAfter >= 0 ならそのインデックスの直後に挿入、-1 (既定) なら末尾に追加。
    // midi=true は onChanged() (= ヘッダビュー再構築) が走る前に setMidiTrack(true) する。
    // ヘッダビューは構築時に isMidiTrack() を読んで MIDI/音声のコントロールを作り分けるため、
    // 追加後に setMidiTrack すると最後に追加したトラックのビューが音声用のまま残る
    // (パネルの高速パスは集合不変だとビューを再構築せず再利用するため)。
    Track* addTrack(const juce::String& name = {}, bool stereo = false, int insertAfter = -1,
                    bool midi = false);
    Track* addClickTrack();
    bool   hasClickTrack() const;
    Track* getClickTrack() const;   // CLICK トラック (無ければ nullptr)
    // フォルダトラック (グループバス) を追加。"Folder N" 採番・色サイクル消費。
    // setFolderTrack(true) を onChanged() の前に確定させる (midi と同じ作法)。
    Track* addFolderTrack(int insertAfter = -1);
    Track* addAppCaptureTrack(int insertAfter = -1);   // アプリケーショントラック (アプリ音声取り込み)
    bool   hasFolderTrack() const;
    // folderIdx のフォルダの連続する子ラン (フォルダ直後に並ぶ子トラック群) の直後の
    // インデックスを返す (= フォルダ末尾への挿入位置)。フォルダでなければ folderIdx+1
    int    folderRunEnd(int folderIdx) const;
    // folder に所属する子トラック (現在の並び順)
    std::vector<Track*> getFolderChildren(const Track* folder) const;
    // フォルダ整合の正規化: (1) 消えた親 / 入れ子フォルダ / Click の親参照を解消
    // (2) 子をフォルダ直後の連続ランへ並べ直す (相対順は維持)。変更があれば true。
    // 並び替え/削除/読み込みの後に呼び、表示とエンジンの前提 (子=フォルダ直後) を保つ
    bool   normalizeFolderContiguity();
    // MIDI トラックが 1 つでも存在するか (MIDI 書き出しメニューの活性判定などに使う)
    bool   hasMidiTrack() const;
    // 鳴るクリップ (再生するレーンの音声 + MIDI) の最後の時刻。クリックトラックは含めない
    double getAudibleEndSeconds() const;
    // 置いてある全クリップ (聞こえないテイクも含む) の最後の時刻。表示する範囲に使う
    double getContentEndSeconds() const;
    void   removeTrack(int index);
    // Undo 用: トラックを破棄せずリストから取り外す / 指定位置へ戻す。
    // インスタンスをアクション側が所有して延命するため、undo→redo で同一インスタンス
    // (プラグイン/クリップ含む) が復帰する。色サイクル (nextColourIndex) は消費しない
    std::unique_ptr<Track> extractTrack(int index);
    void   insertTrack(int index, std::unique_ptr<Track> track);
    // t の現在のインデックス (見つからなければ -1)。Undo 時の生存確認 + 位置解決に使う
    int    indexOf(const Track* t) const;
    Track* trackOf(const MidiClip* clip) const;   // このクリップが置かれているトラック (無ければ nullptr)
    std::vector<Track*> getTracks() const;   // 今の並びの控え (途中で増減しても、たどっている間は変わらない)
    // トラックを from → to に移動。to は移動後の最終インデックス
    void   moveTrack(int from, int to);
    // Undo 用: 現在のトラックを desired (Track* 列) の順に並べ替える。desired が現在の
    // トラック集合の並べ替えでなければ (数違い / 消えたトラックを含む) false を返し何もしない。
    bool   reorderTo(const std::vector<Track*>& desired);
    // sourceIdx のトラックを複製し、すぐ後ろに挿入する。
    // クリップ・ゲイン/パン/リバーブ送り・色・MIDI 設定までコピーする。
    // includeTakeLanes=false なら Lane 0 のみコピーし、テイクレーン (Lane 1 以降) は複製しない。
    // プラグインチェーンは AudioPluginInstance の生成が非同期なので別途呼び出し側でクローンする。
    Track* duplicateTrack(int sourceIdx, bool includeTakeLanes = true);
    juce::String nameForCopy(const juce::String& name) const;
    int    getTrackCount() const { return (int)tracks.size(); }
    // 範囲外は nullptr (UI 側の一時的な件数不一致を UB にしない)
    Track* getTrack(int i)      { return i >= 0 && i < (int) tracks.size() ? tracks[(size_t)i].get() : nullptr; }
    const Track* getTrack(int i) const { return i >= 0 && i < (int) tracks.size() ? tracks[(size_t)i].get() : nullptr; }

    // y-offset of each track in the timeline (accounting for lane heights)
    int getTrackY(int index) const;
    int getTotalHeight() const;
    int trackAtY(int y) const;

    juce::AudioThumbnailCache& getThumbnailCache() { return thumbnailCache; }
    juce::AudioFormatManager&  getFormatManager()  { return formatManager; }

    // 全トラック・全レーンの AudioClip を走査する共通ヘルパ。
    // fn は bool を返し、false でイテレーションを打ち切る (find 用途にも使える)。
    template <typename Fn>
    void forEachAudioClip(Fn&& fn)
    {
        for (auto& t : tracks)
        {
            if (!t) continue;
            for (int li = 0; li < t->getLaneCount(); ++li)
            {
                auto* lane = t->getLane(li);
                if (!lane) continue;
                for (auto& c : lane->clips)
                    if (c && !fn(*c)) return;
            }
        }
    }

    // 波形サムネイルのディスクキャッシュ。プロジェクトの Cache/ に保存しておくと、
    // 次回読み込み時に WAV のデコードを丸ごとスキップでき、波形表示が爆速になる。
    // stale 防止はファイル単位: 各サムネイルのハッシュを内容 (パス + サイズ + 更新日時)
    // から算出する ContentHashedFileSource により、差し替わったファイルや新規追加された
    // ファイルだけが自動的にキャッシュミス → 再デコードされる。フォルダ全体を破棄しないので、
    // 録音で 1 ファイル増えても既存波形のキャッシュは全てヒットする。
    void loadThumbnailCache(const juce::File& cacheFile, const juce::File& /*audioFolder*/)
    {
        thumbnailCache.clear();
        if (!cacheFile.existsAsFile()) return;
        juce::MemoryBlock data;
        if (! cacheFile.loadFileAsData(data)) return;
        // 壊れたキャッシュは使わない (波形は音声から作り直される)。JUCE は各波形の見出しの
        // サンプル数/チャンネル数をそのまま信じて確保するため、壊れた値で巨大な確保になり固まる/落ちる
        if (! isThumbnailCacheDataValid(data)) return;
        juce::MemoryInputStream in(data, false);
        thumbnailCache.readFromStream(in);
    }

    // 波形キャッシュ (AudioThumbnailCache::writeToStream の形式) の中身が壊れていないか。
    // 形式: "ThmC" 件数 { hash(int64) 長さ(int64) 波形データ } 。波形データは AudioThumbnail::saveTo:
    // "jatm" samplesPerThumbSample(int) total(int64) finished(int64) 波形の数(int) ch 数(int) SR(int)
    // 予約 16 バイト + 波形の数 × ch 数 × 2 バイト
    static bool isThumbnailCacheDataValid(const juce::MemoryBlock& data)
    {
        juce::MemoryInputStream in(data, false);
        if (in.readInt() != (int) juce::ByteOrder::littleEndianInt("ThmC")) return false;
        const int count = in.readInt();
        if (count < 0 || count > 100000) return false;
        for (int i = 0; i < count; ++i)
        {
            if (in.getNumBytesRemaining() < 16) return false;
            in.readInt64();                         // hash
            const juce::int64 len = in.readInt64();
            if (len < 0 || len > in.getNumBytesRemaining()) return false;
            const auto* p = static_cast<const char*>(data.getData()) + in.getPosition();
            if (len > 0)
            {
                constexpr juce::int64 kHeader = 4 + 4 + 8 + 8 + 4 + 4 + 4 + 16;
                if (len < kHeader || std::memcmp(p, "jatm", 4) != 0) return false;
                juce::MemoryInputStream h(p, (size_t) kHeader, false);
                h.skipNextBytes(4);
                const int  spts   = h.readInt();
                const auto total  = h.readInt64();
                const auto done   = h.readInt64();
                const int  thumbs = h.readInt();
                const int  chans  = h.readInt();
                const int  sr     = h.readInt();
                if (spts <= 0 || total < 0 || done < 0 || thumbs < 0 || chans < 0 || chans > 64 || sr < 0)
                    return false;
                if ((juce::int64) thumbs * chans * 2 > len - kHeader) return false;
            }
            in.skipNextBytes(len);
        }
        return true;
    }
    // force=false: 波形が変わっていなければ (Audio フォルダの署名が既存の .sig と一致) 書き出しを
    //   スキップする。大規模プロジェクトで Cmd+S のたびに数 MB を書き出して固まるのを防ぐ。
    // force=true: 署名が同じでも必ず書き出す。「サムネイルのデコードが完了して初めて完全な
    //   キャッシュになる」一方、署名 (= 音声ファイルの内容) は変わらないため、デコード未完了の
    //   まま保存された空/部分キャッシュが署名スキップで永久に残り、毎回再デコードになる不具合が
    //   あった。波形ロード完了時はデコード結果が新しくなっているので force=true で確実に上書きする。
    void saveThumbnailCache(const juce::File& cacheFile, const juce::File& audioFolder,
                            bool force = false)
    {
        const auto sig = audioFolderSignature(audioFolder);
        auto sigFile = cacheFile.withFileExtension("sig");
        if (!force && cacheFile.existsAsFile() && sigFile.loadFileAsString().trim() == sig)
            return;

        const auto data = usedThumbnailData();
        cacheFile.getParentDirectory().createDirectory();
        juce::TemporaryFile tmp(cacheFile);   // アトミック書き込み
        {
            juce::FileOutputStream out(tmp.getFile());
            if (! out.openedOk()) return;
            out.setPosition(0); out.truncate();
            if (! out.write(data.getData(), data.getSize())) return;   // 書けなければ前のファイルを残す
        }
        tmp.overwriteTargetFileWithTemporary();
        // 署名を更新 (次回読み込み時の stale 判定用)
        sigFile.replaceWithText(sig);
    }

    // Audio フォルダ内の音声ファイルの (名前:サイズ:更新日時) を連結してハッシュ化した署名。
    static juce::String audioFolderSignature(const juce::File& audioFolder)
    {
        if (!audioFolder.isDirectory()) return {};
        juce::StringArray entries;
        for (auto& f : audioFolder.findChildFiles(juce::File::findFiles, false))
        {
            const auto ext = f.getFileExtension().toLowerCase();
            if (ext == ".wav" || ext == ".mp3" || ext == ".aif" || ext == ".aiff")
                entries.add(f.getFileName() + ":" + juce::String(f.getSize()) + ":"
                            + juce::String(f.getLastModificationTime().toMilliseconds()));
        }
        entries.sort(true);
        return juce::String(entries.joinIntoString("|").hashCode64());
    }

    std::function<void()> onChanged;

private:
    // 今あるクリップの波形だけを、保存する形にまとめる。メモリ上の控えには録り直して消したテイクの分も残っていて、
    // そのまま書くと、録音するたびにファイルが大きくなり、毎回の書き込みと次に開く時の読み込みも重くなる
    juce::MemoryBlock usedThumbnailData();
    int newTrackIndex(int insertAfter) const;
    juce::AudioFormatManager&  formatManager;
    // 保持上限はトラック/クリップ数をカバーする大きさに。64 だと 200+ トラックで
    // スラッシング (再デコード) が起きて遅くなる。
    juce::AudioThumbnailCache  thumbnailCache { 1024 };
    // 波形を並行に作る補助キャッシュ (AudioClip.h の ThumbnailShardCache)。本体より後・トラックより
    // 前に宣言する = 破棄は「トラック (波形) → 補助 → 本体」の順になる (波形は作ったキャッシュを参照する)
    std::vector<std::unique_ptr<ThumbnailShardCache>> thumbShards;
    std::vector<std::unique_ptr<Track>> tracks;
    // 新規トラック追加時に巡回的に色を割り当てるためのカウンタ。
    // (旧実装の Track::colourIndex は process-wide static でプロジェクトを開き直しても
    //  続きから振られていたため、本クラスのメンバに移動)
    int nextColourIndex { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TrackManager)
};
