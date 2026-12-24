// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// クリップの右クリックメニュー。項目と、選ばれた時に呼ぶ処理を並べるだけにして、処理の中身は
// ClipAudioTools (結合 / 無音カット / テンポ / ラウドネス)・ClipStretchTools (キー変更 / 伸縮)・ClipAraTools に置く。
// 項目を足したら Tests/Flow/ContextMenuTests.cpp の一覧にも足すこと

#include "TimelineView.h"
#include "ActionMenu.h"
#include "ClipAudioTools.h"
#include "ColourMenu.h"
#include "../Audio/KeyChange.h"

void TimelineView::openClipMenu(const ClipRef& ref)
{
    takeFocus();
    if (! selection.contains(ref.clip))   // 選んでいないクリップなら、それだけを選ぶ
    {
        selection.clear();
        selection.primary = ref;
        repaint();
        selection.notify();
    }
    const auto& clip = *ref.clip;

    // 「このテイクを使う」は置かない。採用はトラックヘッダの ↑ ボタンと Shift+↑ に絞っている
    ActionMenu m;
    m.sub("Clip Colour", [&](ActionMenu& colours)
    {
        addColourItems(colours, [this, uid = clip.getUid()](juce::Colour colour)
        {
            std::vector<AudioClip*> clips;
            for (auto& r : selection.clips()) clips.push_back(r.clip);
            if (clips.empty()) if (auto* c = ClipLookup::findByUid(scene.tracks, uid)) clips.push_back(c);
            edit.change(clips, [colour](AudioClip& c) { c.setColour(colour); });
        });
    });
    m.separator();
    m.add(tr(u8"クリップ結合 (Consolidate)"), [this] { consolidateSelectedClips(); }, selection.clips().size() >= 2);
    if (FadeCommands::rangeHasJoint(session))
        m.add(tr(u8"クロスフェードを描く"), [this] { applyCrossfadeToSelection(FadeOpMode::CrossfadeOnly); });
    m.add(tr(u8"無音区間をカット..."), session.forClip(clip, [this](const ClipRef& r) { ClipAudioTools::askStripSilence(session, r); }));
    m.add(tr(u8"テンポを検出"),        session.forClip(clip, [this](const ClipRef& r) { ClipAudioTools::detectTempo(session, r, onApplyDetectedBpm); }));
    m.add(tr(u8"ラウドネスを ") + juce::String(scene.settings.loudnessTargetLufs, 1) + tr(u8" LUFS に合わせる"),
          session.forClip(clip, [this](const ClipRef& r) { ClipAudioTools::matchLoudness(session, r, scene.settings.loudnessTargetLufs); }));
    addKeyItems(m, clip);
    m.separator();
    ara.addItems(m, ref);
    m.separator();
    m.add(tr(u8"削除"), session.forClip(clip, [this](const ClipRef&) { deleteSelectedClips(); }));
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
            keys.add(label, session.forClip(clip, [this, semitones](const ClipRef& r) { changeClipKey(r, semitones); }),
                     true, semitones == now);
            if (semitones == 0) keys.separator();
        }
    }, allowed);
    if (stretched)
        m.add(tr(u8"元の長さに戻す (100%)"),
              session.forClip(clip, [this](const ClipRef& r) { applyClipStretch(r.track, r.clip, 1.0, /*anchorEnd*/ false); }), allowed);
}

void TimelineView::consolidateSelectedClips()
{
    ClipAudioTools::consolidate(session, getAudioFolder ? getAudioFolder() : juce::File());
}

//==============================================================================
void TimelineView::openMidiMenu(const MidiClipRef& target)
{
    // メニューを開いている間に消えることがあるので、選ばれた時にもう一度確かめる
    const auto exists = [this, target] { return target.track != nullptr && ClipLookup::ownerOf(scene.tracks, target.clip) == target.track; };
    if (! exists()) return;
    const auto whileAlive = [exists](std::function<void()> action) { return [exists, action] { if (exists()) action(); }; };
    const auto counted    = [](const juce::String& text, int n) { return n >= 2 ? text + " (" + juce::String(n) + ")" : text; };
    const auto chosen     = selection.midi();
    const int  sameTrack  = (int) std::count_if(chosen.begin(), chosen.end(), [&](const auto& c) { return c.track == target.track; });

    ActionMenu m;
    m.add(tr(u8"ピアノロールを開く"), whileAlive([this, target] { if (onMidiClipDoubleClicked) onMidiClipDoubleClicked(target.clip, target.track); }));
    m.add(tr(u8"クォンタイズ (GRID)"), whileAlive([this, target] { quantizeMidiClip(*target.clip); }), scene.hasGrid());
    if (sameTrack >= 2)
        m.add(counted(tr(u8"選択したMIDIクリップを結合"), sameTrack), whileAlive([this, target] { mergeSelectedMidiClips(*target.track); }));
    m.separator();
    m.add(counted(tr(u8"削除"), (int) chosen.size()), whileAlive([this] { deleteSelectedMidiClip(); }));
    m.show(*this, juce::PopupMenu::Options());
}
