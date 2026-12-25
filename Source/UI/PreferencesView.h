// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "SettingsLookAndFeel.h"
#include <functional>
#include <memory>
#include <utility>
#include <vector>

// 環境設定ウィンドウの画面部品。何の設定かは知らず、add... を呼んだ順に縦へ並べるだけ。
// どの項目も「今の値の読み方」と「変えた時にすること」を受け取り、画面は常に読み方の方から
// 表示を作る (syncFromModel)。設定の中身との結び付けは MainComponent_Preferences.cpp にある。
class PreferencesView : public juce::Component
{
public:
    using Choices = std::vector<std::pair<juce::String, int>>;   // 表示する文字, 値

    PreferencesView();
    ~PreferencesView() override;

    void addHeading(const juce::String& text);                    // 新しいカテゴリを開始
    void addHeading(const juce::String& text, const juce::String& linkText,
                    std::function<void()> onLink);                // 見出しの右にリンク (onLink が空ならリンクを出さない)

    void addToggle(const juce::String& text, std::function<bool()> get,
                   std::function<void(bool)> set, const juce::String& tooltip = {});

    // 今の値が選択肢に無い時は一番近いもの (同じ近さなら先に並べた方) を表示する
    void addChoice(const juce::String& title, const Choices& choices,
                   std::function<int()> get, std::function<void(int)> set);

    // 横棒のスライダー。ダブルクリックで数値を入力できる
    void addSlider(const juce::String& title, juce::Range<double> range, double step, const juce::String& suffix,
                   std::function<double()> get, std::function<void(double)> set, const juce::String& tooltip);

    // 「使う」のチェック + 機器の選択。機器が選ばれるまでは apply を呼ばない (選ぶよう一覧を開く)
    struct DeviceSwitch
    {
        juce::String      text, tooltip, deviceTitle;
        juce::StringArray devices;
        bool              pickOnlyDevice { false };   // 候補が 1 つだけなら、入れた時に自動で選ぶ
        std::function<bool()>                    isOn;
        std::function<void(bool)>                setOn;
        std::function<juce::String()>            device;      // 空 = 未選択
        std::function<void(const juce::String&)> setDevice;
        std::function<void()>                    apply;       // 開始 / 停止
    };
    void addDeviceSwitch(DeviceSwitch);

    void syncFromModel();                    // 全項目の表示を今の値に合わせる
    std::function<void()> onResetDefaults;   // 「デフォルトに戻す」で確認の後に呼ぶ

    void resized() override;
    void paint(juce::Graphics&) override;

private:
    template <typename T> T& add(std::unique_ptr<T>);
    juce::Label&    makeLabel(const juce::String&);
    juce::ComboBox& makeCombo();
    void addSwitchRow(juce::ToggleButton&);
    void addField(const juce::String&, juce::Component&);
    void selectSection(size_t index);
    void confirmReset();

    struct Section : juce::Component
    {
        juce::TextButton button;
        std::vector<int> dividers;
        std::vector<std::function<int(int, int)>> rows;
        void paint(juce::Graphics&) override;
    };
    SettingsLookAndFeel theme;
    std::vector<std::unique_ptr<Section>> sections;
    std::vector<std::unique_ptr<juce::Component>> controls;
    std::vector<std::function<void()>> syncs;
    juce::Component content, sidebar;
    juce::Viewport viewport, navigation;
    juce::TextButton closeBtn, resetBtn;
};
