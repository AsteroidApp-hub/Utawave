// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ShortcutsWindow.h"
#include "../Localisation.h"

namespace
{
struct Entry   { const char* key;   const char* action; };
struct Section { const char* title; std::vector<Entry> entries; };

// キーを足したら、ここと Tests/Flow/ShortcutTests.cpp に足す
const std::vector<Section>& sections()
{
    static const std::vector<Section> list {
        { u8"トランスポート", {
            { u8"Space",                  u8"再生 / 停止" },
            { u8"S",                      u8"停止" },
            { u8"R",                      u8"録音 開始 / 停止 (パンチイン対応)" },
            { u8"Q",                      u8"録音中: テイクを破棄して録り直し (リテイク)" },
            // Cmd+Shift+R (遡及録音を確定) はキーバインドとして残しているが、初心者が
            // 迷わないよう一覧からは非表示 (要望次第で復活)。実装は MainComponent_Commands.cpp
            { u8"L",                      u8"ループ再生 ON / OFF" },
            { u8"Option+C",               u8"メトロノーム (CLICK) ON / OFF" },
            { u8"P",                      u8"範囲選択/選択クリップをルーラー範囲に設定" },
            { u8"[ / ]",                  u8"選択トラックの縦幅 (最大↔標準 / 最小↔標準)" },
            { u8"Shift+Enter",            u8"曲頭〜再生位置を範囲選択" },
            { u8"Home / 0 / Return",      u8"先頭へ戻る" },
        }},
        { u8"ファイル", {
            { u8"Cmd+O",                  u8"プロジェクトを開く" },
            { u8"Cmd+S",                  u8"保存" },
            { u8"Cmd+Shift+S",            u8"別名で保存" },
            { u8"Cmd+I",                  u8"オーディオファイル取り込み" },
            { u8"Cmd+E",                  u8"書き出し" },
            { u8"Cmd+,",                  u8"環境設定" },
        }},
        { u8"編集", {
            { u8"Cmd+Z / Cmd+Shift+Z (Cmd+Y)", u8"取り消し / やり直し" },
            { u8"Cmd+A",                  u8"クリップ全選択" },
            { u8"Cmd+C / Cmd+X / Cmd+V",  u8"コピー / カット / ペースト" },
            { u8"Cmd+D",                  u8"複製" },
            { u8"Delete / Backspace",     u8"選択クリップ / 範囲内の波形 / クロスフェード削除" },
            { u8"← / →",                  u8"クリップを左右にナッジ" },
            { u8"Shift+← / →",            u8"クリップを大きくナッジ" },
            { u8"F",                      u8"選択範囲で fade-in / fade-out" },
            { u8"X",                      u8"選択範囲でクロスフェード" },
            { u8"Alt+クリック",           u8"クリップ分割 (波形 / MIDI のカット)" },
            { u8"Cmd+ドラッグ",           u8"クリップ移動を左右固定 (上下=トラック移動のみ)" },
            { u8"Cmd+端ドラッグ",         u8"リサイズ中グリッドスナップを一時解除" },
            { u8"Cmd+クリック",           u8"プラグインをバイパス (INS チップ)" },
        }},
        { u8"トラック", {
            { u8"Shift+R",                u8"録音アーム トグル" },
            { u8"Shift+S",                u8"ソロ トグル" },
            { u8"Shift+M",                u8"ミュート トグル" },
            { u8"Shift+Option+クリック",   u8"S / M ボタンで選択トラックを一括ソロ/ミュート" },
            { u8"Shift+I",                u8"入力モニター トグル" },
            { u8"Shift+T",                u8"テイクレーン (TList) 表示切替" },
            { u8"↑ / ↓",                  u8"選択トラックを上 / 下へ移動" },
            { u8"Option+↑ / ↓",           u8"選んだ範囲や波形と同じ所を、上 / 下のテイクで選ぶ" },
            { u8"Shift+↑",                u8"テイクから Lane 0 へ採用" },
        }},
        { u8"マーカー / ナビゲーション", {
            { u8"N / B",                  u8"1 小節 進む / 戻る" },
            { u8"+ / −",                  u8"再生バーを進む / 戻る" },
            { u8"Shift+N / Shift+B",      u8"次 / 前のマーカーへジャンプ" },
        }},
        { u8"グリッド (スナップ)", {
            { u8"Shift+0",                u8"グリッド Off" },
            { u8"Shift+1",                u8"1/1 (小節)" },
            { u8"Shift+2",                u8"1/2 (二分音符)" },
            { u8"Shift+3",                u8"1/4 (四分音符)" },
            { u8"Shift+4",                u8"1/8 (八分音符)" },
            { u8"Shift+5",                u8"1/16 (十六分音符)" },
            { u8"Shift+6",                u8"1/32 (三十二分音符)" },
            { u8"Shift+7",                u8"1/4 三連" },
            { u8"Shift+8",                u8"1/8 三連" },
            { u8"Shift+9",                u8"1/16 三連" },
        }},
        { u8"表示・ナビゲーション", {
            { u8"Cmd+スクロール",         u8"横ズーム (再生バー中央 / マウス位置)" },
            { u8"Shift+Option+スクロール",u8"波形振幅 縦ズーム" },
            { u8"Shift+F",                u8"プロジェクト全体ビューに合わせる" },
        }},
        { u8"ルーラー", {
            { u8"Cmd+クリック (テンポ列)",   u8"テンポ変更を挿入" },
            { u8"Cmd+クリック (拍子列)",     u8"拍子変更を挿入" },
            { u8"Cmd+ホールド + ルーラー",   u8"ペンシルツール (記入準備)" },
            { u8"右クリック (マーカー / テンポ / 拍子上)", u8"該当の削除メニュー" },
        }},
        { u8"ヘルプ", {
            { u8"Cmd+/",                  u8"このショートカット一覧を表示" },
        }},
    };
    return list;
}

class ShortcutList : public juce::Component
{
public:
    // 全部を描くのに要る高さ
    static int contentHeight()
    {
        int h = kMarginY * 2;
        for (auto& s : sections()) h += kTitleH + (int) s.entries.size() * kRowH + kSectionGap;
        return h;
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff1c1e22));
        auto area = getLocalBounds().reduced(kMarginX, kMarginY);
        for (auto& section : sections())
        {
            auto title = area.removeFromTop(kTitleH);
            g.setColour(juce::Colour(0xff7aaef0));
            g.setFont(juce::FontOptions(13.5f, juce::Font::bold));
            g.drawText(tr(section.title), title.withHeight(20), juce::Justification::centredLeft);
            g.setColour(juce::Colour(0xff3a3d42));
            g.drawHorizontalLine(title.getY() + 22, (float) title.getX(), (float) title.getRight());

            g.setFont(juce::FontOptions(12.5f));
            for (auto& entry : section.entries)
            {
                auto row = area.removeFromTop(kRowH).withHeight(18);
                g.setColour(juce::Colour(0xfff0c060));
                g.drawText(platformShortcutText(tr(entry.key)), row.removeFromLeft(kKeyW + 8).withTrimmedLeft(4).withWidth(kKeyW), juce::Justification::centredLeft);
                g.setColour(juce::Colour(0xffd0d4d8));
                g.drawText(tr(entry.action), row, juce::Justification::centredLeft);
            }
            area.removeFromTop(kSectionGap);
        }
    }

private:
    static constexpr int kMarginX = 16, kMarginY = 12, kTitleH = 28, kRowH = 20, kSectionGap = 10, kKeyW = 180;
};

class ShortcutsContent : public juce::Component
{
public:
    ShortcutsContent()
    {
        viewport.setViewedComponent(&list, false);
        viewport.setScrollBarsShown(true, false);
        addAndMakeVisible(viewport);
        closeButton.setButtonText(tr(u8"閉じる"));
        closeButton.onClick = [this] { if (auto* w = findParentComponentOfClass<juce::DocumentWindow>()) w->closeButtonPressed(); };
        addAndMakeVisible(closeButton);
        setSize(640, 600);
    }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(0xff2a2c30)); }
    void resized() override
    {
        auto area = getLocalBounds().reduced(8);
        closeButton.setBounds(area.removeFromBottom(34).removeFromRight(100));
        viewport.setBounds(area.withTrimmedBottom(6));
        list.setSize(viewport.getMaximumVisibleWidth(), juce::jmax(viewport.getHeight(), ShortcutList::contentHeight()));
    }

private:
    ShortcutList     list;
    juce::Viewport   viewport;
    juce::TextButton closeButton;
};
}

ShortcutsWindow::ShortcutsWindow()
    : juce::DialogWindow(tr(u8"ショートカット一覧"), juce::Colour(0xff2a2c30), /*escapeKeyTriggersCloseButton*/ true, /*addToDesktop*/ true)
{
    setContentOwned(new ShortcutsContent(), true);
    setUsingNativeTitleBar(true);
    setResizable(true, false);
    centreWithSize(getWidth(), getHeight());
    setVisible(true);
}
