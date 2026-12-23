// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// ARA (Melodyne などをクリップ単位で使う): 右クリックメニューの項目と、適用 / バイパス / 解除 / レンダー。
// 適用・バイパス・解除は Undo に積まない (元に戻すで ARA が外れて、プラグイン側の編集が消えたように
// 見えるのを防ぐ・ユーザー決定 2026-12)。解除しても、同じクリップに掛け直せばプラグイン側の編集は戻る

#include "TimelineView.h"
#include "ActionMenu.h"
#include "Notice.h"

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

void TimelineView::addAraItems(ActionMenu& m, const ClipRef& ref)
{
    const auto& clip    = *ref.clip;
    const auto& ara     = clip.getAra();
    const bool  running = isTransportRunning && isTransportRunning();   // 変えるとプラグインが一時停止し、音が途切れる
    const auto  plugins = getAraPluginChoices ? getAraPluginChoices() : std::vector<std::pair<juce::String, juce::String>>();
    const bool  usable  = ara.isActive() || (isOnPlayLane(ref) && ! plugins.empty());

    juce::String title = "ARA";
    if (ara.isActive())
        for (auto& [id, name] : plugins)
            if (id == ara.pluginId) { title << " (" << name << ")"; break; }

    m.sub(title, [&](ActionMenu& list)
    {
        if (ara.isActive())
        {
            list.add(tr(u8"ARA エディタを開く"),
                     forClip(clip, [this](const ClipRef& r) { if (onOpenAraEditor) onOpenAraEditor(r.track, r.clip); }));
            list.add(tr(u8"バイパス"), forClip(clip, [this](const ClipRef& r) { toggleAraBypass(r); }), ! running, ara.bypass);
            list.separator();
            list.add(tr(u8"レンダー (修正した音を音声ファイルにする)"),
                     forClip(clip, [this](const ClipRef& r) { renderAraClips(r); }),
                     ! running && ara.isRendered() && renderAraClip != nullptr);
            list.add(tr(u8"解除 (元の音に戻す)"),
                     forClip(clip, [this](const ClipRef& r) { changeAra(r, [](const ClipRef&, ClipAra& a) { a = {}; }); }), ! running);
        }
        else if (! isOnPlayLane(ref))
            list.add(tr(u8"テイクレーンでは使えません (テイクを採用してから適用してください)"), {}, false);
        else if (plugins.empty())
            list.add(tr(u8"ARA 対応プラグインがありません (プラグインの管理 →「全て再スキャン」)"), {}, false);
        else
            for (auto& plugin : plugins)
                list.add(plugin.second, forClip(clip, [this, id = plugin.first](const ClipRef& r) { applyAra(r, id); }), ! running);

        if (running && usable)
        {
            list.separator();
            list.add(tr(u8"再生中は変更できません (停止してから操作してください)"), {}, false);
        }
    });
}

// 選んでいるクリップ全部 (右クリックしたクリップが選択の外なら、それだけ)
std::vector<ClipRef> TimelineView::araTargets(const ClipRef& clicked) const
{
    return isClipInSelection(clicked.clip) ? selectedClips() : std::vector<ClipRef> { clicked };
}

// 1 つずつ change で変える。変わったクリップを返す
std::vector<ClipRef> TimelineView::changeAra(const ClipRef& clicked, const std::function<void(const ClipRef&, ClipAra&)>& change)
{
    if (isTransportRunning && isTransportRunning()) return {};   // メニューを開いた後に再生が始まった
    std::vector<ClipRef> changed;
    for (auto& r : araTargets(clicked))
    {
        auto ara = r.clip->getAra();
        change(r, ara);
        if (ara == r.clip->getAra()) continue;
        r.clip->setAra(ara);
        changed.push_back(r);
    }
    if (! changed.empty() && editChangeCb) editChangeCb();
    repaint();
    return changed;
}

void TimelineView::toggleAraBypass(const ClipRef& clicked)
{
    const bool bypass = ! clicked.clip->getAra().bypass;
    changeAra(clicked, [bypass](const ClipRef&, ClipAra& ara) { if (ara.isActive()) ara.bypass = bypass; });
}

void TimelineView::applyAra(const ClipRef& clicked, const juce::String& pluginId)
{
    bool skipped = false;
    const auto changed = changeAra(clicked, [&](const ClipRef& r, ClipAra& ara)
    {
        if (! isOnPlayLane(r)) return;
        if (usesOtherAra(*r.track, pluginId)) { skipped = true; return; }
        ara.pluginId = pluginId;
        ara.bypass   = false;
    });

    // そのまま編集画面を開く (ダブルクリックしなくても読み込みが始まる)。右クリックしたクリップを優先する
    if (! changed.empty() && onOpenAraEditor)
    {
        auto it = std::find_if(changed.begin(), changed.end(), [&](const ClipRef& r) { return r.clip == clicked.clip; });
        if (it == changed.end()) it = changed.begin();
        onOpenAraEditor(it->track, it->clip);
    }
    if (skipped)
        Notice::info("ARA", tr(u8"1 つのトラックで使える ARA プラグインは 1 種類です。別のプラグインを使うクリップは別のトラックに置いてください。"));
}

// 修正した音を新しい WAV に書き出してクリップを差し替え、ARA を外す。位置・長さ・フェード・ゲインはそのまま。
// 新しいファイルはクリップの範囲ちょうど。全部で 1 つの Undo (戻すと ARA を使っていた状態に戻る)
void TimelineView::renderAraClips(const ClipRef& clicked)
{
    if (renderAraClip == nullptr || (isTransportRunning && isTransportRunning())) return;
    // 書き出している間は画面が動き、クリップが作り直されることがある。全部書き出してから差し替える
    std::map<AudioClip*, juce::File> rendered;
    juce::StringArray errors;
    for (auto& r : araTargets(clicked))
    {
        if (! clipStillExists(r.clip) || ! r.clip->getAra().isRendered()) continue;
        juce::String error;
        if (const auto f = renderAraClip(r.track, r.clip, error); f != juce::File()) rendered[r.clip] = f;
        else errors.add(error);
    }
    std::vector<AudioClip*> clips;
    for (auto& [clip, file] : rendered) if (clipStillExists(clip)) clips.push_back(clip);
    editClips(clips, [&](AudioClip& c)
    {
        c.replaceFile(rendered[&c]);
        c.setFileOffset(0.0);
        c.setStretch({});
        c.setAra({});
    }, "ARA render");
    if (! errors.isEmpty())
        Notice::warn("ARA", tr(u8"レンダーできなかったクリップがあります。") + "\n" + errors[0]);
}
