// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "MidiImporter.h"
#include "../Localisation.h"
#include "../Project/TextDecode.h"
#include <algorithm>
#include <array>
#include <vector>

namespace
{
// 曲名やマーカーの文字。文字コードの決まりが無く、日本語のファイルは Shift_JIS のことが多い
// (UTF-8 と決めつけて読むと、文字化けするうえ不正な文字列を扱うことになる)
juce::String textOf(const juce::MidiMessage& m)
{
    return TextDecode::decode(m.getMetaEventData(), (size_t) juce::jmax(0, m.getMetaEventLength()),
                              TextDecode::legacyCodePage(Localisation::getSavedLanguage()));
}

    inline juce::uint32 beInt32(const juce::uint8* p)
    {
        return ((juce::uint32) p[0] << 24) | ((juce::uint32) p[1] << 16)
             | ((juce::uint32) p[2] << 8)  |  (juce::uint32) p[3];
    }

    inline void writeBeInt32(juce::MemoryBlock& mb, juce::uint32 v)
    {
        const juce::uint8 b[4] = { (juce::uint8)(v >> 24), (juce::uint8)(v >> 16),
                                   (juce::uint8)(v >> 8),  (juce::uint8) v };
        mb.append(b, 4);
    }

    inline void writeBeInt16(juce::MemoryBlock& mb, juce::uint16 v)
    {
        const juce::uint8 b[2] = { (juce::uint8)(v >> 8), (juce::uint8) v };
        mb.append(b, 2);
    }

    // 一部の SMF (例: Yamaha XF) は規定トラックの後に独自チャンク (XFIH/XFKM 等) を付与する。
    // JUCE の MidiFile::readFrom は宣言トラック数を読んだ後に末尾バイトが残ると false を返す
    // (`size == 0` を要求) ため、こうしたファイルが「解析できません」になる。MThd と MTrk
    // チャンクだけを抽出した最小 SMF を組み直して読み直すことで、末尾の独自チャンクを構造的に
    // 捨てて取り込めるようにする (JUCE の堅牢なトラック解析はそのまま使う)。
    // raw が標準的に解釈できれば out に再構成した SMF を書いて true、それ以外は false。
    bool extractStandardChunks(const juce::MemoryBlock& raw, juce::MemoryBlock& out)
    {
        const auto* data = static_cast<const juce::uint8*>(raw.getData());
        const size_t n = raw.getSize();
        if (data == nullptr || n < 14) return false;

        // MThd を探す (通常は先頭。RIFF ラップ等で前置されている場合も拾えるよう前方検索)
        size_t hdr = 0;
        bool found = false;
        const size_t limit = (n >= 4) ? (n - 4) : 0;
        for (size_t i = 0; i <= limit; ++i)
            if (data[i] == 'M' && data[i+1] == 'T' && data[i+2] == 'h' && data[i+3] == 'd')
            { hdr = i; found = true; break; }
        if (! found || hdr + 14 > n) return false;

        const juce::uint32 headerLen = beInt32(data + hdr + 4);
        const juce::uint16 origFormat = (juce::uint16) ((data[hdr+8]  << 8) | data[hdr+9]);
        const juce::uint16 division   = (juce::uint16) ((data[hdr+12] << 8) | data[hdr+13]);
        size_t pos = hdr + 8 + headerLen;   // ヘッダチャンク本体の直後
        if (pos > n) return false;

        // MTrk チャンクを全て収集 (id != MTrk のチャンクはスキップ)
        std::vector<std::pair<size_t, size_t>> trackChunks;  // (オフセット, 全長)
        while (pos + 8 <= n)
        {
            const bool isMtrk = (data[pos] == 'M' && data[pos+1] == 'T'
                              && data[pos+2] == 'r' && data[pos+3] == 'k');
            const juce::uint32 len = beInt32(data + pos + 4);
            const size_t whole = (size_t) 8 + len;
            if (pos + whole > n) break;   // 切り詰められたチャンク → ここで打ち切り
            if (isMtrk)
                trackChunks.push_back({ pos, whole });
            pos += whole;
        }
        if (trackChunks.empty()) return false;

        // format 0 は ntrks==1 が必須 (JUCE がそうチェックする)。収集トラックが複数なら 1 へ昇格。
        const size_t count = trackChunks.size();
        juce::uint16 format = origFormat;
        if (count != 1 && format == 0) format = 1;

        out.reset();
        out.append("MThd", 4);
        writeBeInt32(out, 6);
        writeBeInt16(out, format);
        writeBeInt16(out, (juce::uint16) count);
        writeBeInt16(out, division);
        for (const auto& tc : trackChunks)
            out.append(data + tc.first, tc.second);
        return true;
    }

    // チャンネル分割したパートのトラック名 = 楽器名 (General MIDI Level 1)。
    // 音色名は JUCE の juce::MidiMessage::getGMInstrumentName (range 外は nullptr) を使う
    // (汎用名なので商標問題なし)。drum (ch10) は "Drums"、program 未指定は "ch N" にフォールバック
    // (同じ楽器が複数チャンネルにあると同名になるが、ユーザー要望によりチャンネル番号は付けない)。
    juce::String midiPartName(int channel0, int program, bool drum)
    {
        if (drum) return "Drums";
        if (const char* gm = juce::MidiMessage::getGMInstrumentName(program);
            gm != nullptr && *gm != '\0')
            return juce::String(gm);
        return "ch " + juce::String(channel0 + 1);
    }

    // すべてのトラックのイベントを順に渡す
    template <typename Fn>
    void forEachMessage(const juce::MidiFile& mf, Fn&& fn)
    {
        for (int t = 0; t < mf.getNumTracks(); ++t)
            if (auto* seq = mf.getTrack(t))
                for (auto* e : *seq)
                    fn(e->message);
    }

    // 位置の順に並べ、同じ位置に重なったもの (複数のトラックに同じ印がある等) は後のものだけを残す
    template <typename T, typename GetPos>
    void sortKeepingLast(std::vector<T>& v, GetPos&& pos)
    {
        std::stable_sort(v.begin(), v.end(), [&](const T& a, const T& b) { return pos(a) < pos(b); });
        std::vector<T> kept;
        for (auto& x : v)
        {
            if (! kept.empty() && pos(x) - pos(kept.back()) < 1.0e-6) kept.back() = x;
            else                                                      kept.push_back(x);
        }
        v = std::move(kept);
    }

    bool readFile(juce::FileInputStream& stream, juce::MidiFile& mf)
    {
        if (mf.readFrom(stream)) return true;

        // 末尾に独自チャンク (Yamaha XF の XFIH/XFKM 等) を持つ SMF は JUCE が余剰バイトを
        // 嫌って false を返す。MThd + MTrk だけを抽出し直して読み直す (上記コメント参照)
        juce::MemoryBlock raw, cleaned;
        stream.setPosition(0);
        if (! stream.readIntoMemoryBlock(raw) || ! extractStandardChunks(raw, cleaned)) return false;
        juce::MemoryInputStream cleanedStream(cleaned, false);
        return mf.readFrom(cleanedStream);
    }

    // 時間の単位が 0 (壊れたファイル) だと、秒への変換が 0 除算で NaN / 無限大になり、小節の計算まで壊れる
    bool hasUsableTimeFormat(const juce::MidiFile& mf)
    {
        const short f = mf.getTimeFormat();
        return f > 0 || (f < 0 && (f & 0xff) != 0);
    }

    // 拍子。時刻が「ティック」のうちに呼ぶ (秒へ変換する前)。拍子が変わる小節の番号は譜面の構造そのもので
    // テンポに依らないので、秒から求めると、途中にテンポの変化がある曲で小節がずれる
    void readMeters(const juce::MidiFile& mf, MidiImporter::ImportResult& result)
    {
        struct Meter { double tick; int num, den; };
        std::vector<Meter> meters;
        forEachMessage(mf, [&](const juce::MidiMessage& m)
        {
            if (! m.isTimeSignatureMetaEvent()) return;
            int n = 4, d = 4;
            m.getTimeSignatureInfo(n, d);
            // 曲のファイルの読み込み (ProjectManager) と同じ 1〜64 に揃える。揃えないと、壊れた / 極端な拍子が
            // 保存→開き直しで別の値になり小節がずれる
            meters.push_back({ m.getTimeStamp(), juce::jlimit(1, 64, n), juce::jlimit(1, 64, d) });
        });
        sortKeepingLast(meters, [](const Meter& m) { return m.tick; });

        // 先頭 (ティック 0) のものを曲頭の拍子にし、残りを「何小節目から」に直す。アプリでは 1 拍 = 四分音符・
        // 1 小節 = 分子の拍数 (MidiExporter の逆なので、書き出し → 読み込みで一致する)
        const double ppq = mf.getTimeFormat();   // 負は SMPTE (拍の長さが無いので小節を数えられない)
        double bars = 0.0, lastTick = 0.0;
        int    beatsPerBar = result.meterNumerator;
        for (const auto& m : meters)
        {
            if (m.tick <= 1.0e-6)
            {
                result.meterNumerator   = m.num;
                result.meterDenominator = m.den;
            }
            else if (ppq > 0.0)
            {
                bars += (m.tick - lastTick) / (ppq * beatsPerBar);
                result.meterChanges.push_back({ juce::jmax(0, juce::roundToInt(bars)), { m.num, m.den } });
            }
            lastTick    = m.tick;
            beatsPerBar = m.num;
        }
    }

    // テンポとマーカー。時刻を秒へ変換した後に呼ぶ
    void readTemposAndMarkers(const juce::MidiFile& mf, MidiImporter::ImportResult& result)
    {
        auto& tempos = result.tempoChanges;
        forEachMessage(mf, [&](const juce::MidiMessage& m)
        {
            if (m.isTempoMetaEvent())
            {
                // 曲のファイルが受け付ける範囲 (0 < bpm < 1000) のテンポだけ使う。極端な値 (1 µs/拍 =
                // 毎分 6000 万拍等) は小節線の描画などが膨大な回数になるうえ、保存→開き直しで 120 に戻って
                // 位置がずれる
                const double secsPerQuarter = m.getTempoSecondsPerQuarterNote();
                const double bpm = secsPerQuarter > 0.0 ? 60.0 / secsPerQuarter : 0.0;
                if (bpm > 0.0 && bpm < 1000.0)
                    tempos.push_back({ m.getTimeStamp(), bpm });
            }
            else if (m.isTextMetaEvent() && m.getMetaEventType() == 0x06)
                result.markers.push_back({ m.getTimeStamp(), textOf(m) });
        });
        sortKeepingLast(tempos, [](const auto& t) { return t.first; });

        // 曲頭にあるテンポだけを曲頭のテンポとする。途中から始まるテンポは「変化」のまま
        // (SMF はそれまで 120。曲頭のテンポにすると、音の位置は 120 のままで小節線だけがずれる)
        if (! tempos.empty() && tempos.front().first < 1.0e-6)
        {
            result.initialBpm = tempos.front().second;
            tempos.erase(tempos.begin());
        }
    }

    // 1 つのトラックを MIDI チャンネルごとに分けて result.tracks へ足す。全パートが 1 トラックに同居する
    // ファイル (Type 0) でも、楽器ごとに別のトラックになる。1 チャンネルだけなら 1 トラックのまま
    void readParts(const juce::MidiMessageSequence& seq, juce::String trackName, MidiImporter::ImportResult& result)
    {
        struct Part { juce::MidiMessageSequence sequence; int notes = 0, program = -1; };
        std::array<Part, 16> parts;

        for (auto* e : seq)
        {
            const auto& m = e->message;
            if (m.isTrackNameEvent())
            {
                if (const auto n = textOf(m).trim(); n.isNotEmpty()) trackName = n;
                continue;
            }
            if (! (m.isNoteOnOrOff() || m.isPitchWheel() || m.isController() || m.isProgramChange()
                   || m.isAftertouch() || m.isChannelPressure()))
                continue;

            auto& part = parts[(size_t) (m.getChannel() - 1)];
            part.sequence.addEvent(m);
            if (m.isNoteOn()) ++part.notes;
            if (m.isProgramChange() && part.program < 0) part.program = m.getProgramChangeNumber();
            result.endTimeSecs = juce::jmax(result.endTimeSecs, m.getTimeStamp());
        }

        const auto hasNotes = [](const Part& p) { return p.notes > 0; };
        const bool single = std::count_if(parts.begin(), parts.end(), hasNotes) <= 1;

        for (int ch = 0; ch < 16; ++ch)
        {
            auto& part = parts[(size_t) ch];
            if (! hasNotes(part)) continue;

            MidiImporter::ImportedTrack out;
            out.sequence = std::move(part.sequence);
            out.sequence.updateMatchedPairs();
            out.primaryChannel  = ch;
            out.isDrum          = (ch == 9);
            out.numNoteOnEvents = part.notes;
            out.name = single ? trackName : midiPartName(ch, part.program, out.isDrum);
            result.tracks.push_back(std::move(out));
        }
    }
}

MidiImporter::ImportResult MidiImporter::load(const juce::File& smfFile)
{
    ImportResult result;
    const auto failed = [&](const juce::String& why) { result.error = why; return result; };

    if (! smfFile.existsAsFile()) return failed(tr(u8"ファイルが見つかりません"));
    juce::FileInputStream stream(smfFile);
    if (! stream.openedOk())      return failed(tr(u8"ファイルを開けません"));

    juce::MidiFile mf;
    if (! readFile(stream, mf) || ! hasUsableTimeFormat(mf)) return failed(tr(u8"SMF を解析できません"));

    readMeters(mf, result);
    mf.convertTimestampTicksToSeconds();
    readTemposAndMarkers(mf, result);
    for (int t = 0; t < mf.getNumTracks(); ++t)
        if (auto* seq = mf.getTrack(t))
            readParts(*seq, "Track " + juce::String(t + 1), result);

    result.ok = true;
    return result;
}
