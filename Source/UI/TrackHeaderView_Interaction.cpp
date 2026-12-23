// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 左のトラック欄の 1 トラック分: マウス・右クリックメニュー・ラウドネス合わせ。
// トラックの選択と並べ替えは TrackHeaderPanel が受け持つ

#include "TrackHeaderView.h"
#include "ActionMenu.h"
#include "../Localisation.h"
#include "../AppColours.h"
#include "../VST/PluginChain.h"
#include "../Audio/LaneLoudness.h"
#include "../Audio/AppAudioCapture.h"

// ── マウス ──────────────────────────────────────────────────────────

// 下の端 (テイクを開いている時は、本体とテイクの境目 / いちばん下のテイクの下)
TrackHeaderView::Resize TrackHeaderView::resizeAt(const juce::MouseEvent& e) const
{
    if (e.eventComponent != this)                            return Resize::none;   // ボタンやつまみの上
    if (std::abs(e.y - track.getMainHeight()) <= resizeZone) return Resize::track;
    if (takesShown() && e.y >= getHeight() - resizeZone)     return Resize::lanes;
    return Resize::none;
}

void TrackHeaderView::mouseMove(const juce::MouseEvent& e)
{
    setMouseCursor(resizeAt(e) != Resize::none ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
}

void TrackHeaderView::mouseDown(const juce::MouseEvent& e)
{
    if (e.mods.isRightButtonDown())
    {
        if (e.eventComponent == &waveformBtn)
        {
            waveformRightClickHandled = true;   // 離した時に届く onClick では何もしない
            toggleSynth();
        }
        else if (!chipMenu(e))
            showTrackMenu();
        return;
    }
    if (pressChip(e) || e.eventComponent != this) return;

    resizing = resizeAt(e);
    if (resizing != Resize::none)
    {
        resizeFromHeight = resizing == Resize::track ? track.getCustomHeight() : track.getLaneHeight();
        resizeFromY      = e.getScreenY();
        return;
    }
    const auto [button, lane] = takeButtonAt(e.getPosition());
    if (button == TakeButton::promote && canPromote(lane)) callCopied(onLanePromoteRequest, lane);
    if (button == TakeButton::solo)                        toggleTakeSolo(lane);
}

void TrackHeaderView::mouseDrag(const juce::MouseEvent& e)
{
    const int height = resizeFromHeight + e.getScreenY() - resizeFromY;
    switch (resizing)
    {
        case Resize::track:
            if (onResizeTo) onResizeTo(height);   // 選択中のトラックもそろえる
            else            track.setCustomHeight(height);
            changed();
            break;
        case Resize::lanes:
            track.setCustomLaneHeight(height);
            changed();
            break;
        case Resize::none:
            dragChip(e);
            break;
    }
}

void TrackHeaderView::mouseUp(const juce::MouseEvent&)
{
    resizing = Resize::none;
    releaseChip();
    setMouseCursor(juce::MouseCursor::NormalCursor);
}

// ── テイクの ↑ と S ─────────────────────────────────────────────────

juce::Rectangle<int> TrackHeaderView::takeButtonArea(TakeButton b, int lane) const
{
    constexpr int w = 20, h = 16, gap = 2;
    const int right = getWidth() - 4 - (b == TakeButton::promote ? w + gap : 0);
    return { right - w, track.getLaneTop(lane) + (track.getLaneHeight() - h) / 2, w, h };
}

std::pair<TrackHeaderView::TakeButton, int> TrackHeaderView::takeButtonAt(juce::Point<int> p) const
{
    if (takesShown())
        for (int li = 1; li < track.getLaneCount(); ++li)
            for (auto b : { TakeButton::promote, TakeButton::solo })
                if (takeButtonArea(b, li).contains(p)) return { b, li };
    return { TakeButton::none, -1 };
}

// 聴き比べ用なので、ソロにできるテイクは 1 つだけ
void TrackHeaderView::toggleTakeSolo(int lane)
{
    const bool on = !track.getLane(lane)->soloed;
    for (int li = 1; li < track.getLaneCount(); ++li)
        track.getLane(li)->soloed = on && li == lane;
    repaint();
    changed();
}

juce::String TrackHeaderView::getTooltip()
{
    switch (takeButtonAt(getMouseXYRelative()).first)
    {
        case TakeButton::promote:
            return tr(u8"このテイクを録音レーンへ差し込みます。"
                      "選択範囲があればその範囲だけ、無ければ選択中のクリップを採用し、"
                      "差し込んだ前後は自動でクロスフェードして繋ぎます。"
                      "タイムラインでテイクを選んでから Shift+↑ でも同じ操作ができます");
        case TakeButton::solo:
            return tr(u8"このテイクだけを試聴 (ソロ) します。録り直した複数のテイクを"
                      "聴き比べて、どれを採用するか選ぶときに使います");
        case TakeButton::none: break;
    }
    return {};
}

// ── 右クリックメニュー ──────────────────────────────────────────────

void TrackHeaderView::showTrackMenu()
{
    ActionMenu m;
    m.sub(tr(u8"トラックカラー"), [this](ActionMenu& colours) { addColours(colours); });
    m.separator();
    if (track.getPluginChain().getNumPlugins() > 0)
        m.sub(tr(u8"インサート FX"), [this](ActionMenu& list) { addInsertList(list); });
    if (!track.isClickTrack() && !track.isMidiTrack())
    {
        m.separator();
        m.add(tr(u8"ラウドネスを ") + juce::String(loudnessTargetLufs, 1) + tr(u8" LUFS に合わせる"), [this] { matchLoudness(); });
    }
    addFolderItems(m);
    m.separator();
    addTrackItems(m);
    m.showAt(*this, juce::Desktop::getMousePosition());
}

void TrackHeaderView::addColours(ActionMenu& m)
{
    static const std::pair<const char*, juce::uint32> palette[] {
        { "Blue", 0xff3a6ea5 }, { "Green", 0xff5aa55a }, { "Red", 0xffa55a5a }, { "Orange", 0xffa5925a },
        { "Purple", 0xff7a5aa5 }, { "Cyan", 0xff5a9ea5 }, { "Pink", 0xffa55a92 }, { "Steel", 0xff5a7aa5 } };
    for (auto& [name, argb] : palette)
    {
        juce::PopupMenu::Item item(name);
        item.colour = juce::Colour(argb);
        m.add(std::move(item), [this, colour = juce::Colour(argb)]
        {
            edit([this, colour] { track.setColour(colour); });
            repaint();
        });
    }
}

void TrackHeaderView::addInsertList(ActionMenu& m)
{
    auto& chain = track.getPluginChain();
    for (int i = 0; i < chain.getNumPlugins(); ++i)
        if (auto* p = chain.getPlugin(i))
            m.sub(p->getName(), [this, i](ActionMenu& one)
            {
                one.add(tr(u8"エディタを開く"), [this, i] { callCopied(onPluginEditRequest, i); });
                one.add(tr(u8"削除"),           [this, i] { callCopied(onPluginRemoveRequest, i); });
            });
}

namespace
{
    // 選択中の何本に効くか (1 本なら何も付けない)
    juce::String countSuffix(int n) { return n > 1 ? " (" + juce::String(n) + ")" : juce::String(); }
}

void TrackHeaderView::addFolderItems(ActionMenu& m)
{
    if (track.isFolderTrack() || track.isClickTrack() || track.isAppCaptureTrack() || !getFolderTargets) return;
    const auto folders = getFolderTargets();
    const bool inside  = track.getFolderParent() != nullptr;
    if (folders.empty() && !inside) return;

    const auto suffix = countSuffix(getDeleteCount ? getDeleteCount() : 1);
    const int  parent = inside && getFolderParentIdx ? getFolderParentIdx() : -1;
    m.separator();
    if (!folders.empty())
        m.sub(tr(u8"フォルダへ移動") + suffix, [&](ActionMenu& list)
        {
            for (auto& [name, index] : folders)
                list.add(name, [this, to = index] { callCopied(onMoveToFolder, to); }, true, index >= 0 && index == parent);
        });
    if (inside)
        m.add(tr(u8"フォルダから出す") + suffix, [this] { callCopied(onMoveToFolder, -1); });
}

void TrackHeaderView::addTrackItems(ActionMenu& m)
{
    if (!track.isFolderTrack() && !track.isAppCaptureTrack())
        m.add(tr(u8"トラックを複製") + platformShortcutText(tr(u8" (Option: TList を除く)")), [this]
        {
            callCopied(onDuplicateRequest, !juce::ModifierKeys::getCurrentModifiers().isAltDown());
        });
    const int n = getDeleteCount ? getDeleteCount() : 1;
    m.add(n > 1 ? tr(u8"選択中のトラックを削除") + countSuffix(n) : tr(u8"トラックを削除"), [this] { callCopied(onDeleteRequest); });
}

// 開くたびに「いま音を出しているアプリ」を調べ直す
void TrackHeaderView::showAppSelectMenu()
{
    ActionMenu m;
    const auto choose = [this](const juce::String& exe)
    {
        return [this, exe]
        {
            track.setAppCaptureExe(exe);   // 取り込みの開始と切り替えは、曲の側が変化を見つけて行う
            refresh();
            changed();
        };
    };
    const auto current = track.getAppCaptureExe();
    const auto apps    = AppAudioCapture::listAudioApps();
    bool listed = current.isEmpty();
    for (auto& app : apps)
    {
        const bool chosen = app.executable.equalsIgnoreCase(current);
        listed = listed || chosen;
        m.add(app.displayName, choose(app.executable), true, chosen);
    }
    if (!listed)                       m.add(current + tr(u8" (停止中)"), choose(current), true, true);
    if (apps.empty() && listed)        m.add(tr(u8"(音を再生中のアプリがありません)"), {}, false);
    m.separator();
    m.add(tr(u8"選択を解除"), choose({}), current.isNotEmpty());
    m.showUnder(*this, appSelectBtn);
}

// ── ラウドネスを合わせる ────────────────────────────────────────────

void TrackHeaderView::matchLoudness()
{
    // 今聞こえているレーン (テイクを試聴中ならそのテイク)
    const auto result = LaneLoudness::measure(track.getLane(track.getPlayLaneIndex()), track.getFormatManager());
    const auto warn = [](const juce::String& text)
    {
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::WarningIcon)
            .withTitle(tr(u8"ラウドネス測定")).withMessage(text).withButton("OK", 0), nullptr);
    };
    switch (result.status)
    {
        case LaneLoudness::Status::noClips:    warn(tr(u8"このトラックには測定可能なクリップがありません。")); break;
        case LaneLoudness::Status::unreadable: warn(tr(u8"クリップを読み込めませんでした。")); break;
        case LaneLoudness::Status::tooQuiet:   warn(tr(u8"ラウドネスを測定できませんでした。\nクリップが短すぎるか、無音が多すぎます。")); break;
        case LaneLoudness::Status::measured:   askLoudness(result.lufs); break;
    }
}

void TrackHeaderView::askLoudness(double measuredLufs)
{
    const auto db = [](double v) { return (v >= 0.0 ? "+" : "") + juce::String(v, 1) + " dB"; };
    const double target = loudnessTargetLufs, now = track.getVolume();
    const double wanted = target - measuredLufs, next = juce::jlimit(-60.0, 6.0, wanted);

    auto text = tr(u8"現在のラウドネス: ") + juce::String(measuredLufs + now, 1) + " LUFS\n"
              + tr(u8"ターゲット: ") + juce::String(target, 1) + " LUFS\n"
              + tr(u8"トラック Vol: ") + db(now) + juce::String::fromUTF8(u8" → ") + db(next) + " (" + db(next - now) + ")";
    if (std::abs(wanted - next) > 0.05) text += tr(u8"\n※ Vol の上限/下限により制限されました");
    text += tr(u8"\n\n適用しますか?");

    juce::AlertWindow::showAsync(juce::MessageBoxOptions()
        .withIconType(juce::MessageBoxIconType::QuestionIcon)
        .withTitle(tr(u8"ラウドネス調整")).withMessage(text)
        .withButton(tr(u8"適用"), 1).withButton(tr(u8"キャンセル"), 0),
        [safe = juce::Component::SafePointer<TrackHeaderView>(this), next](int chosen)
        {
            if (chosen != 1 || safe == nullptr) return;
            auto& t = safe->track;
            safe->edit([&t, next] { t.setVolume((float) next); });
        });
}
