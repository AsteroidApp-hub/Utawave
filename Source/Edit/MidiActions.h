// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../Tracks/MidiClip.h"
#include "../Tracks/Track.h"

namespace EditActions
{

// ───────────────────────── MIDI クリップ ─────────────────────────
// MIDI クリップは AudioClip と違い、再生スナップショット (AudioEngine::preparePlayback) が
// MidiClip* ではなくイベント列を「値コピー」して保持するため、編集で MidiClip を破棄/作成しても
// audio thread の dangling は起きない (onChange = editChangeCb で再構築すれば良い)。よって
// 遅延破棄 (deferClips) は不要。開いているピアノロールだけ willRemove で閉じる。

// MIDI クリップの移動 / リサイズ (start / duration の変更。クリップ実体は作り直さないので
// 開いているピアノロールも保持される)
class MidiClipPropertyAction : public juce::UndoableAction
{
public:
    MidiClipPropertyAction(MidiClip* c,
                           double oldStart, double oldDur,
                           double newStart, double newDur,
                           std::function<void()> onChangeCb)
        : clip(c), oStart(oldStart), oDur(oldDur),
          nStart(newStart), nDur(newDur), onChange(std::move(onChangeCb)) {}

    bool perform() override { return apply(nStart, nDur); }
    bool undo()    override { return apply(oStart, oDur); }

private:
    bool apply(double s, double d)
    {
        if (clip == nullptr) return false;
        clip->setStartPosition(s);
        clip->setDuration(d);
        if (onChange) onChange();
        return true;
    }
    MidiClip* clip;
    double oStart, oDur, nStart, nDur;
    std::function<void()> onChange;
};

// MIDI クリップの差し替え (分割 / 削除 / 作成)。既存クリップ群 (toRemove) を取り除き、
// 新規クリップ群 (toAdd) を生成する。取り除いたクリップは同一インスタンスで undo 復活させ、
// 触らないクリップは識別子を保ったまま残す (= そのピアノロールは閉じない)。
class MidiClipReplaceAction : public juce::UndoableAction
{
public:
    struct NewMidiClip
    {
        double       startPos { 0.0 };
        double       duration { 0.0 };
        juce::String name;
        juce::Colour colour  { juce::Colour(0xff7a5aa5) };
        int          channel { 0 };
        juce::MidiMessageSequence sequence;
    };

    MidiClipReplaceAction(Track* tr,
                          std::vector<MidiClip*>   toRemove,
                          std::vector<NewMidiClip> toAdd,
                          std::function<void()>          onChangeCb,
                          std::function<void(MidiClip*)> willRemoveCb = {})
        : track(tr), removePtrs(std::move(toRemove)), addParams(std::move(toAdd)),
          onChange(std::move(onChangeCb)), willRemove(std::move(willRemoveCb)) {}

    bool perform() override
    {
        if (track == nullptr) return false;
        // 既存クリップを取り除く (ピアノロールを閉じてから所有権を退避)
        removedStored.clear();
        removedIndex.clear();
        for (auto* c : removePtrs)
        {
            if (willRemove) willRemove(c);
            const int idx = track->indexOfMidiClip(c);
            if (auto p = track->extractMidiClip(c))
            {
                removedStored.push_back(std::move(p));
                removedIndex.push_back(idx);
            }
        }
        // 追加クリップ: 初回はパラメータから生成、redo 以降は同一インスタンスを戻す。
        // インスタンスを作り直さないのは、移動/リサイズの MidiClipPropertyAction が
        // この追加クリップの生ポインタを掴んでいる場合に、undo/redo を跨いでも
        // ダングリングしないようにするため (= use-after-free 回避。AudioClip の
        // ClipAddAction が stored unique_ptr で同一インスタンスを保つのと同じ方針)。
        addedPtrs.clear();
        if (! created)
        {
            for (const auto& np : addParams)
            {
                auto* c = track->addMidiClip(np.startPos, np.duration);
                if (c == nullptr) continue;
                c->setName(np.name);
                c->setColour(np.colour);
                c->setChannel(np.channel);
                c->getSequence() = np.sequence;
                addedPtrs.push_back(c);
            }
            created = true;
        }
        else
        {
            for (auto& p : addedStored)
            {
                addedPtrs.push_back(p.get());
                track->insertMidiClip(std::move(p));
            }
            addedStored.clear();
        }
        if (onChange) onChange();
        return true;
    }

    bool undo() override
    {
        if (track == nullptr) return false;
        // 追加したクリップを退避 (破棄せず保持 = redo で同一インスタンスを戻す)
        addedStored.clear();
        for (auto* c : addedPtrs)
        {
            if (willRemove) willRemove(c);
            if (auto p = track->extractMidiClip(c))
                addedStored.push_back(std::move(p));
        }
        addedPtrs.clear();
        // 退避した元クリップを同一インスタンスで復活し、次回 redo 用にポインタを再特定
        // (取り出した時と逆の順に戻して、重なりの前後も元のままにする)
        removePtrs.clear();
        for (auto& p : removedStored) removePtrs.push_back(p.get());
        for (size_t i = removedStored.size(); i-- > 0;)
            track->insertMidiClip(std::move(removedStored[i]), removedIndex[i]);
        removedStored.clear();
        if (onChange) onChange();
        return true;
    }

private:
    Track*                   track;
    std::vector<MidiClip*>   removePtrs;   // 取り除く既存クリップ (undo で再特定される)
    std::vector<NewMidiClip> addParams;    // 追加するクリップの内容 (初回生成のみ)
    bool                     created { false };  // 追加クリップを一度生成済みか
    std::function<void()>          onChange;
    std::function<void(MidiClip*)> willRemove;

    std::vector<std::unique_ptr<MidiClip>> removedStored;  // 取り除いた元クリップ (undo 復活用)
    std::vector<int>                       removedIndex;   // 取り除いた時の並び順
    std::vector<std::unique_ptr<MidiClip>> addedStored;    // undo 中に退避した追加クリップ (redo 復活用)
    std::vector<MidiClip*>                 addedPtrs;      // 追加したクリップ (現在 track にある間)
};

// MIDI クリップのシーケンス内容だけを差し替える (タイムラインのクォンタイズ等)。
// クリップのインスタンスは保つので、開いているピアノロールは onApplied → reload で追従する。
// MidiClip* の生存は履歴中のインスタンス保存系アクション (MidiClipReplaceAction が
// extract/insert で同一インスタンスを保つ) が保証する — ピアノロールの MidiNotesAction が
// MidiClip& を保持するのと同じ前提。
class MidiSequenceAction : public juce::UndoableAction
{
public:
    MidiSequenceAction(MidiClip* c,
                       juce::MidiMessageSequence before,
                       juce::MidiMessageSequence after,
                       std::function<void(MidiClip*)> onAppliedCb)
        : clip(c), beforeSeq(std::move(before)), afterSeq(std::move(after)),
          onApplied(std::move(onAppliedCb)) {}

    bool perform() override { return apply(afterSeq); }
    bool undo()    override { return apply(beforeSeq); }

private:
    bool apply(const juce::MidiMessageSequence& src)
    {
        if (clip == nullptr) return false;
        auto& dst = clip->getSequence();
        dst.clear();
        dst.addSequence(src, 0.0);
        dst.updateMatchedPairs();
        if (onApplied) onApplied(clip);
        return true;
    }

    MidiClip* clip;
    juce::MidiMessageSequence beforeSeq, afterSeq;
    std::function<void(MidiClip*)> onApplied;
};

}  // namespace EditActions
