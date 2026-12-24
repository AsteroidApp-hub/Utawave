// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ClipAraTools.h"
#include "ActionMenu.h"
#include "Notice.h"
#include "../Localisation.h"

namespace
{
// ARA は再生するレーンのクリップだけを扱う (テイクは、採用すると ARA ごと移る)
bool isOnPlayLane(const ClipRef& r)
{
    return r.track != nullptr && r.lane == r.track->getLane(r.track->getPlayLaneIndex());
}

// 1 つのトラックで使える ARA プラグインは 1 種類 (内部のインスタンスがトラックに 1 つのため)
bool usesOtherAra(const Track& track, const juce::String& pluginId)
{
    for (int li = 0; li < track.getLaneCount(); ++li)
        for (auto& c : track.getLane(li)->clips)
            if (c->getAra().isActive() && c->getAra().pluginId != pluginId) return true;
    return false;
}
}

void ClipAraTools::addItems(ActionMenu& m, const ClipRef& ref)
{
    const auto& clip    = *ref.clip;
    const auto& ara     = clip.getAra();
    const bool  running = isLocked();   // 変えるとプラグインが一時停止し、音が途切れる
    const auto  choices = plugins ? plugins() : std::vector<std::pair<juce::String, juce::String>>();
    const bool  usable  = ara.isActive() || (isOnPlayLane(ref) && ! choices.empty());

    juce::String title = "ARA";
    if (ara.isActive())
        for (auto& [id, name] : choices)
            if (id == ara.pluginId) { title << " (" << name << ")"; break; }

    m.sub(title, [&](ActionMenu& list)
    {
        if (ara.isActive())
        {
            list.add(tr(u8"ARA エディタを開く"),
                     session.forClip(clip, [this](const ClipRef& r) { if (openEditor) openEditor(r.track, r.clip); }));
            list.add(tr(u8"バイパス"), session.forClip(clip, [this](const ClipRef& r) { toggleBypass(r); }), ! running, ara.bypass);
            list.separator();
            list.add(tr(u8"レンダー (修正した音を音声ファイルにする)"),
                     session.forClip(clip, [this](const ClipRef& r) { renderClips(r); }),
                     ! running && ara.isRendered() && render != nullptr);
            list.add(tr(u8"解除 (元の音に戻す)"),
                     session.forClip(clip, [this](const ClipRef& r) { change(r, [](const ClipRef&, ClipAra& a) { a = {}; }); }), ! running);
        }
        else if (! isOnPlayLane(ref))
            list.add(tr(u8"テイクレーンでは使えません (テイクを採用してから適用してください)"), {}, false);
        else if (choices.empty())
            list.add(tr(u8"ARA 対応プラグインがありません (プラグインの管理 →「全て再スキャン」)"), {}, false);
        else
            for (auto& plugin : choices)
                list.add(plugin.second, session.forClip(clip, [this, id = plugin.first](const ClipRef& r) { apply(r, id); }), ! running);

        if (running && usable)
        {
            list.separator();
            list.add(tr(u8"再生中は変更できません (停止してから操作してください)"), {}, false);
        }
    });
}

bool ClipAraTools::isLocked() const { return isTransportRunning && isTransportRunning(); }

bool ClipAraTools::openEditorFor(const ClipRef& ref) const
{
    if (! ref.clip->getAra().isActive() || ! openEditor) return false;
    openEditor(ref.track, ref.clip);
    return true;
}

// 選んでいるクリップ全部 (右クリックしたクリップが選択の外なら、それだけ)
std::vector<ClipRef> ClipAraTools::targets(const ClipRef& clicked) const
{
    return session.selection.contains(clicked.clip) ? session.selection.clips() : std::vector<ClipRef> { clicked };
}

// 1 つずつ change で変える。変わったクリップを返す
std::vector<ClipRef> ClipAraTools::change(const ClipRef& clicked, const std::function<void(const ClipRef&, ClipAra&)>& with)
{
    if (isLocked()) return {};   // メニューを開いた後に再生が始まった
    std::vector<ClipRef> changed;
    for (auto& r : targets(clicked))
    {
        auto ara = r.clip->getAra();
        with(r, ara);
        if (ara == r.clip->getAra()) continue;
        r.clip->setAra(ara);
        changed.push_back(r);
    }
    if (! changed.empty()) session.edit.edited();
    session.edit.redraw();
    return changed;
}

void ClipAraTools::toggleBypass(const ClipRef& clicked)
{
    const bool bypass = ! clicked.clip->getAra().bypass;
    change(clicked, [bypass](const ClipRef&, ClipAra& ara) { if (ara.isActive()) ara.bypass = bypass; });
}

void ClipAraTools::apply(const ClipRef& clicked, const juce::String& pluginId)
{
    bool skipped = false;
    const auto changed = change(clicked, [&](const ClipRef& r, ClipAra& ara)
    {
        if (! isOnPlayLane(r)) return;
        if (usesOtherAra(*r.track, pluginId)) { skipped = true; return; }
        ara.pluginId = pluginId;
        ara.bypass   = false;
    });

    // そのまま編集画面を開く (ダブルクリックしなくても読み込みが始まる)。右クリックしたクリップを優先する
    if (! changed.empty() && openEditor)
    {
        auto it = std::find_if(changed.begin(), changed.end(), [&](const ClipRef& r) { return r.clip == clicked.clip; });
        if (it == changed.end()) it = changed.begin();
        openEditor(it->track, it->clip);
    }
    if (skipped)
        Notice::info("ARA", tr(u8"1 つのトラックで使える ARA プラグインは 1 種類です。別のプラグインを使うクリップは別のトラックに置いてください。"));
}

// 修正した音を新しい WAV に書き出してクリップを差し替え、ARA を外す。位置・長さ・フェード・ゲインはそのまま。
// 新しいファイルはクリップの範囲ちょうど。全部で 1 つの Undo (戻すと ARA を使っていた状態に戻る)
void ClipAraTools::renderClips(const ClipRef& clicked)
{
    if (render == nullptr || isLocked()) return;
    // 書き出している間は画面が動き、クリップが作り直されることがある。全部書き出してから差し替える
    std::map<AudioClip*, juce::File> rendered;
    juce::StringArray errors;
    for (auto& r : targets(clicked))
    {
        if (! ClipLookup::locate(session.tracks, r.clip).valid() || ! r.clip->getAra().isRendered()) continue;
        juce::String error;
        if (const auto f = render(r.track, r.clip, error); f != juce::File()) rendered[r.clip] = f;
        else errors.add(error);
    }
    std::vector<AudioClip*> clips;
    for (auto& [clip, file] : rendered) if (ClipLookup::locate(session.tracks, clip).valid()) clips.push_back(clip);
    session.edit.change(clips, [&](AudioClip& c)
    {
        c.replaceFile(rendered[&c]);
        c.setFileOffset(0.0);
        c.setStretch({});
        c.setAra({});
    }, "ARA render");
    if (! errors.isEmpty())
        Notice::warn("ARA", tr(u8"レンダーできなかったクリップがあります。") + "\n" + errors[0]);
}
