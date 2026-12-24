// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <utility>
#include "../Edit/ClipEditor.h"

class ActionMenu;

/** ARA (Melodyne などをクリップ単位で使う): 右クリックメニューの項目と、適用 / バイパス / 解除 / レンダー。
    適用・バイパス・解除は Undo に積まない (元に戻すで ARA が外れて、プラグイン側の編集が消えたように
    見えるのを防ぐ)。解除しても、同じクリップに掛け直せばプラグイン側の編集は戻る。 */
class ClipAraTools
{
public:
    explicit ClipAraTools(EditSession& s) : session(s) {}

    std::function<std::vector<std::pair<juce::String, juce::String>>()> plugins;   // 使えるプラグイン (id, 表示名)。空なら再スキャンを案内
    std::function<void(Track*, AudioClip*)> openEditor;
    std::function<juce::File(Track*, AudioClip*, juce::String& error)> render;     // 修正した音を書き出したファイル (失敗は空 + error)
    // 再生中 / 録音中か。変えるとプラグインを一時停止して音が途切れるため、その間は押せないようにする
    std::function<bool()> isTransportRunning;

    void addItems(ActionMenu&, const ClipRef&);
    bool openEditorFor(const ClipRef&) const;       // ARA を使っているクリップなら編集画面を開いて true

private:
    bool isLocked() const;
    std::vector<ClipRef> targets(const ClipRef& clicked) const;
    std::vector<ClipRef> change(const ClipRef& clicked, const std::function<void(const ClipRef&, ClipAra&)>& with);
    void apply(const ClipRef& clicked, const juce::String& pluginId);
    void toggleBypass(const ClipRef& clicked);
    void renderClips(const ClipRef& clicked);

    EditSession& session;
};
