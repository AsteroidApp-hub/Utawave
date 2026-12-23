// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "PreferencesView.h"
#include "../Localisation.h"

namespace
{
constexpr int kMarginX    = 22;
constexpr int kTop        = 22;
constexpr int kBottom     = 12;
constexpr int kLabelH     = 22;
constexpr int kToggleH    = 24;
constexpr int kComboH     = 28;
constexpr int kGapLabel   = 7;    // ラベルと、そのすぐ下の部品の間
constexpr int kGapRow     = 12;
constexpr int kGapSection = 22;
constexpr int kFooterH    = 46;   // 下に固定したボタンの帯

struct TypeInSlider : juce::Slider
{
    void mouseDoubleClick(const juce::MouseEvent&) override { showTextBox(); }
};
}

PreferencesView::PreferencesView()
{
    closeBtn.setButtonText(tr(u8"閉じる"));
    closeBtn.onClick = [this] {
        if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
            dw->exitModalState(0);
    };
    addAndMakeVisible(closeBtn);

    resetBtn.setButtonText(tr(u8"デフォルトに戻す"));
    resetBtn.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff5a3a3a));
    resetBtn.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    resetBtn.onClick = [this] { confirmReset(); };
    addAndMakeVisible(resetBtn);

    viewport.setViewedComponent(&content, /*deleteWhenRemoved*/ false);
    viewport.setScrollBarsShown(/*vertical*/ true, /*horizontal*/ false);
    addAndMakeVisible(viewport);
}

PreferencesView::~PreferencesView() = default;

void PreferencesView::confirmReset()
{
    juce::AlertWindow::showAsync(juce::MessageBoxOptions()
        .withIconType(juce::MessageBoxIconType::QuestionIcon)
        .withTitle(tr(u8"設定リセット"))
        .withMessage(tr(u8"全ての環境設定をデフォルト値に戻します。よろしいですか？"))
        .withButton(tr(u8"リセット"), 1)
        .withButton(tr(u8"キャンセル"), 0),
        [safe = SafePointer<PreferencesView>(this)](int r)
        {
            if (r == 1 && safe != nullptr && safe->onResetDefaults) safe->onResetDefaults();
        });
}

// ── 部品 ──
template <typename T> T& PreferencesView::add(std::unique_ptr<T> c)
{
    auto& ref = *c;
    content.addAndMakeVisible(ref);
    controls.push_back(std::move(c));
    return ref;
}

juce::Label& PreferencesView::makeLabel(const juce::String& text)
{
    auto& l = add(std::make_unique<juce::Label>());
    l.setText(text, juce::dontSendNotification);
    l.setColour(juce::Label::textColourId, juce::Colours::white);
    l.setFont(juce::FontOptions(13.0f));
    return l;
}

juce::ComboBox& PreferencesView::makeCombo()
{
    auto& c = add(std::make_unique<juce::ComboBox>());
    c.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff3a3a3a));
    c.setColour(juce::ComboBox::textColourId, juce::Colours::white);
    c.setColour(juce::ComboBox::arrowColourId, juce::Colours::white);
    c.setColour(juce::ComboBox::outlineColourId, juce::Colour(0xff555555));
    return c;
}

void PreferencesView::addRow(juce::Component& c, int height, int gapAfter)
{
    rows.push_back([&c, height, gapAfter](int y, int w) {
        c.setBounds(kMarginX, y, w, height);
        return y + height + gapAfter;
    });
}

// ── 項目 ──
void PreferencesView::addSectionGap()
{
    rows.push_back([](int y, int) { return y + kGapSection; });
}

void PreferencesView::addHeading(const juce::String& text)
{
    addSectionGap();
    addRow(makeLabel(text), kLabelH, kGapLabel);
}

void PreferencesView::addHeading(const juce::String& text, const juce::String& linkText, std::function<void()> onLink)
{
    if (! onLink) { addHeading(text); return; }

    addSectionGap();
    auto& heading = makeLabel(text);
    auto& link    = add(std::make_unique<juce::HyperlinkButton>());   // 見た目だけ使う (URL は設定しない)
    link.setButtonText(linkText);
    link.setFont(juce::FontOptions(13.0f), false, juce::Justification::centredLeft);
    link.setColour(juce::HyperlinkButton::textColourId, juce::Colour(0xff7ab8e8));
    link.onClick = std::move(onLink);
    rows.push_back([&heading, &link](int y, int) {
        // リンクは部品の範囲全体が押せるので、見出しもリンクも文字の幅に合わせる
        const int tw = juce::GlyphArrangement::getStringWidthInt(heading.getFont(), heading.getText());
        heading.setBounds(kMarginX, y, tw + 6, kLabelH);
        link.changeWidthToFitText();
        link.setBounds(kMarginX + tw + 12, y, link.getWidth(), kLabelH);
        return y + kLabelH + kGapLabel;
    });
}

void PreferencesView::addToggle(const juce::String& text, std::function<bool()> get,
                                std::function<void(bool)> set, const juce::String& tooltip)
{
    auto& b = add(std::make_unique<juce::ToggleButton>(text));
    b.setColour(juce::ToggleButton::textColourId, juce::Colours::white);
    b.setTooltip(tooltip);
    b.onClick = [&b, set = std::move(set)] { set(b.getToggleState()); };
    addRow(b, kToggleH, kGapRow);
    syncs.push_back([&b, get = std::move(get)] { b.setToggleState(get(), juce::dontSendNotification); });
}

void PreferencesView::addChoice(const juce::String& title, const Choices& choices,
                                std::function<int()> get, std::function<void(int)> set)
{
    addRow(makeLabel(title), kLabelH, kGapLabel);
    auto& c = makeCombo();
    std::vector<int> values;
    for (auto& [text, value] : choices)
    {
        values.push_back(value);
        c.addItem(text, (int) values.size());   // 番号は 1 から (JUCE では 0 = 未選択)
    }
    c.onChange = [&c, values, set = std::move(set)] {
        if (const int i = c.getSelectedItemIndex(); i >= 0) set(values[(size_t) i]);
    };
    addRow(c, kComboH, kGapRow);
    syncs.push_back([&c, values, get = std::move(get)] {
        const int now = get();
        size_t best = 0;
        for (size_t i = 1; i < values.size(); ++i)
            if (std::abs(values[i] - now) < std::abs(values[best] - now)) best = i;
        c.setSelectedItemIndex((int) best, juce::dontSendNotification);
    });
}

void PreferencesView::addSlider(const juce::String& title, juce::Range<double> range, double step, const juce::String& suffix,
                                std::function<double()> get, std::function<void(double)> set, const juce::String& tooltip)
{
    auto& label = makeLabel(title);
    auto& s     = add(std::make_unique<TypeInSlider>());
    s.setSliderStyle(juce::Slider::LinearBar);
    s.setRange(range, step);
    s.setTextValueSuffix(suffix);
    s.setScrollWheelEnabled(false);   // ページをスクロールしている途中で値が変わらないように
    s.setTooltip(tooltip);
    s.setColour(juce::Slider::trackColourId, juce::Colour(0xff3a5a3a));
    s.setColour(juce::Slider::backgroundColourId, juce::Colour(0xff3a3a3a));
    s.setColour(juce::Slider::textBoxTextColourId, juce::Colours::white);
    s.onValueChange = [&s, set = std::move(set)] { set(s.getValue()); };
    rows.push_back([&label, &s](int y, int w) {
        label.setBounds(kMarginX, y, 250, kToggleH);
        s.setBounds(kMarginX + 256, y, w - 256, kToggleH);
        return y + kToggleH + kGapRow;
    });
    syncs.push_back([&s, get = std::move(get)] { s.setValue(get(), juce::dontSendNotification); });
}

void PreferencesView::addDeviceSwitch(DeviceSwitch spec)
{
    const auto d = std::make_shared<const DeviceSwitch>(std::move(spec));
    auto& b = add(std::make_unique<juce::ToggleButton>(d->text));
    b.setColour(juce::ToggleButton::textColourId, juce::Colours::white);
    b.setTooltip(d->tooltip);
    addRow(b, kToggleH, kGapRow);
    addRow(makeLabel(d->deviceTitle), kLabelH, kGapLabel);
    auto& c = makeCombo();
    c.setTextWhenNothingSelected(tr(u8"デバイスを選択…"));
    for (int i = 0; i < d->devices.size(); ++i) c.addItem(d->devices[i], i + 1);
    addRow(c, kComboH, kGapRow);

    b.onClick = [&b, &c, d] {
        const bool on = b.getToggleState();
        d->setOn(on);
        c.setEnabled(on);
        if (on && c.getSelectedItemIndex() < 0)
        {
            if (d->pickOnlyDevice && d->devices.size() == 1) c.setSelectedItemIndex(0);   // この後 onChange が来る
            else                                             c.showPopup();
            return;
        }
        d->apply();
    };
    c.onChange = [&c, d] {
        d->setDevice(d->devices[c.getSelectedItemIndex()]);   // 未選択 (-1) は空文字
        if (d->isOn()) d->apply();
    };
    syncs.push_back([&b, &c, d] {
        const bool on = d->isOn();
        b.setToggleState(on, juce::dontSendNotification);
        c.setEnabled(on);
        const auto dev = d->device();
        c.setSelectedItemIndex(dev.isEmpty() ? -1 : d->devices.indexOf(dev), juce::dontSendNotification);
    });
}

void PreferencesView::syncFromModel()
{
    for (auto& sync : syncs) sync();
}

// ── 配置 ──
void PreferencesView::resized()
{
    viewport.setBounds(0, 0, getWidth(), getHeight() - kFooterH);
    const int w = getWidth() - viewport.getScrollBarThickness();   // 横スクロールを出さない幅
    int y = kTop;
    for (auto& place : rows) y = place(y, w - kMarginX * 2);
    content.setSize(w, y + kBottom);

    resetBtn.setBounds(14, getHeight() - 34, 140, 26);
    closeBtn.setBounds(getWidth() - 100 - 14, getHeight() - 34, 100, 26);
}

void PreferencesView::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff2a2a2a));
    g.setColour(juce::Colour(0xff444444));
    g.drawHorizontalLine(getHeight() - kFooterH, 0.0f, (float) getWidth());
}
