// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 波形クリップの右クリックメニュー。項目と、選ばれた時に呼ぶ処理を並べるだけにして、処理の中身は
// TimelineView_EditOps (結合 / 無音カット / テンポ / ラウドネス)・TimelineView_Stretch (キー変更 / 伸縮)・
// TimelineView_Ara (ARA) に置く。項目を足したら Tests/Flow/ContextMenuTests.cpp の一覧にも足すこと

#include "TimelineView.h"
#include "ColourMenu.h"
#include "../Audio/KeyChange.h"

// メニューを開いている間に、録音の停止や Undo でクリップが消えたり別の行へ移ったりすることがある。
// 選ばれた時に今の場所を探し直し、もう無ければ何もしない
std::function<void()> TimelineView::forClip(const AudioClip& clip, std::function<void(const ClipRef&)> action)
{
    return [this, uid = clip.getUid(), action = std::move(action)]
    {
        if (const auto ref = locate(findClipByUid(uid)); ref.valid()) action(ref);
    };
}

void TimelineView::showAudioClipContextMenu(const ClipRef& ref)
{
    if (isShowing() || isOnDesktop()) grabKeyboardFocus();
    if (! isClipInSelection(ref.clip))   // 選んでいないクリップなら、それだけを選ぶ
    {
        clearAllSelections();
        selectedClip = ref;
        repaint();
        notifySelectionChanged();
    }
    const auto& clip = *ref.clip;

    // 「このテイクを使う」は置かない。採用はトラックヘッダの ↑ ボタンと Shift+↑ に絞っている
    ActionMenu m;
    m.sub("Clip Colour", [&](ActionMenu& colours)
    {
        addColourItems(colours, [this, uid = clip.getUid()](juce::Colour colour)
        {
            std::vector<AudioClip*> clips;
            for (auto& r : selectedClips()) clips.push_back(r.clip);
            if (clips.empty()) if (auto* c = findClipByUid(uid)) clips.push_back(c);
            editClips(clips, [colour](AudioClip& c) { c.setColour(colour); });
        });
    });
    m.separator();
    m.add(tr(u8"クリップ結合 (Consolidate)"), [this] { consolidateSelectedClips(); }, selectedClips().size() >= 2);
    if (hasJointInSelectionRange())
        m.add(tr(u8"クロスフェードを描く"), [this] { applyCrossfadeToSelection(FadeOpMode::CrossfadeOnly); });
    m.add(tr(u8"無音区間をカット..."), forClip(clip, [this](const ClipRef& r) { showStripSilenceDialog(r); }));
    m.add(tr(u8"テンポを検出"),        forClip(clip, [this](const ClipRef& r) { detectClipTempo(r); }));
    m.add(tr(u8"ラウドネスを ") + juce::String(appSettings.loudnessTargetLufs, 1) + tr(u8" LUFS に合わせる"),
          forClip(clip, [this](const ClipRef& r) { matchClipLoudness(r); }));
    addKeyItems(m, clip);
    m.separator();
    addAraItems(m, ref);
    m.separator();
    m.add(tr(u8"削除"), forClip(clip, [this](const ClipRef&) { deleteSelectedClips(); }));
    m.show(*this, juce::PopupMenu::Options());
}

// キー変更 (-6 〜 +6 半音)。今のキーに印を付け、変換済みのファイルがあるもの (すぐ切り替わる) に ★ を付ける
void TimelineView::addKeyItems(ActionMenu& m, const AudioClip& clip)
{
    // ARA を使っているクリップではファイルを差し替えない (差し替えると ARA の修正が外れる)
    const bool allowed   = ! clip.getAra().isActive();
    const bool stretched = clip.getStretch().isActive();
    const auto origin    = KeyChange::originOf(clip.getFile());
    const int  now       = stretched ? juce::roundToInt(clip.getStretch().semitones) : origin.semitones;

    m.sub(tr(u8"キーを変更..."), [&](ActionMenu& keys)
    {
        for (int semitones = -6; semitones <= 6; ++semitones)
        {
            auto label = semitones == 0 ? tr(u8"0 (元の音程)") : KeyChange::signedText(semitones) + tr(u8" 半音");
            // 伸縮したクリップは毎回作り直すので ★ は付かない
            if (semitones != 0 && ! stretched && KeyChange::fileFor(origin.file, semitones).existsAsFile())
                label += juce::String::fromUTF8(u8"  ★");
            keys.add(label, forClip(clip, [this, semitones](const ClipRef& r) { changeClipKey(r, semitones); }),
                     true, semitones == now);
            if (semitones == 0) keys.separator();
        }
    }, allowed);
    if (stretched)
        m.add(tr(u8"元の長さに戻す (100%)"),
              forClip(clip, [this](const ClipRef& r) { applyClipStretch(r.track, r.clip, 1.0, /*anchorEnd*/ false); }), allowed);
}
