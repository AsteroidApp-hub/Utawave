// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "PreferencesView.h"
#include "Notice.h"
#include "../Localisation.h"
#include "OpenDialog.h"

namespace
{
constexpr int kMarginX = 22;
constexpr int kRow = 46;
constexpr int kNavRow = 42;

struct TypeInSlider : juce::Slider
{
    void mouseDoubleClick(const juce::MouseEvent&) override { showTextBox(); }
};
}

PreferencesView::PreferencesView()
{
    setLookAndFeel(&theme);
    closeBtn.setComponentID("close");
    closeBtn.setButtonText(tr(u8"閉じる"));
    closeBtn.onClick = [this] {
        closeDialog(*this);
    };
    addAndMakeVisible(closeBtn);

    resetBtn.setButtonText(tr(u8"デフォルトに戻す"));
    resetBtn.onClick = [this] { confirmReset(); };
    addAndMakeVisible(resetBtn);

    viewport.setViewedComponent(&content, false);
    navigation.setViewedComponent(&sidebar, false);
    for (auto* v : { &viewport, &navigation })
    {
        v->setScrollBarsShown(true, false);
        v->setScrollBarThickness(9);
        addAndMakeVisible(*v);
    }
}

PreferencesView::~PreferencesView()
{
    setLookAndFeel(nullptr);
}

void PreferencesView::confirmReset()
{
    Notice::ask(tr(u8"設定リセット"), tr(u8"全ての環境設定をデフォルト値に戻します。よろしいですか？"), tr(u8"リセット"),
        [safe = SafePointer<PreferencesView>(this)]
        {
            if (safe != nullptr && safe->onResetDefaults) safe->onResetDefaults();
        });
}

// ── 部品 ──
template <typename T> T& PreferencesView::add(std::unique_ptr<T> c)
{
    auto& ref = *c;
    sections.back()->addAndMakeVisible(ref);
    controls.push_back(std::move(c));
    return ref;
}

juce::Label& PreferencesView::makeLabel(const juce::String& text)
{
    auto& l = add(std::make_unique<juce::Label>());
    l.setText(text, juce::dontSendNotification);
    l.setBorderSize(juce::BorderSize<int>(0));
    l.setFont(juce::FontOptions(14.0f));
    l.setMinimumHorizontalScale(0.8f);
    return l;
}

juce::ComboBox& PreferencesView::makeCombo()
{
    return add(std::make_unique<juce::ComboBox>());
}

void PreferencesView::addSwitchRow(juce::ToggleButton& b)
{
    sections.back()->rows.push_back([&b](int y, int w) {
        b.setBounds(kMarginX, y, w, kRow);
        return y + kRow;
    });
}

void PreferencesView::addField(const juce::String& title, juce::Component& field)
{
    auto& label = makeLabel(title);
    field.setName(title);
    sections.back()->rows.push_back([&label, &field](int y, int w) {
        const int controlWidth = juce::jmin(225, w * 44 / 100);
        const bool stack = w < 380 || juce::GlyphArrangement::getStringWidthInt(label.getFont(), label.getText()) > 2 * (w - controlWidth - 14);
        label.setBounds(kMarginX, y, stack ? w : w - controlWidth - 14, stack ? 34 : kRow);
        field.setBounds(kMarginX + (stack ? 0 : w - controlWidth), y + (stack ? 35 : 7), stack ? w : controlWidth, 32);
        return y + (stack ? 76 : kRow);
    });
}

void PreferencesView::selectSection(size_t index)
{
    for (size_t i = 0; i < sections.size(); ++i)
    {
        sections[i]->button.setToggleState(i == index, juce::dontSendNotification);
        sections[i]->setVisible(i == index);
    }
    content.setSize(sections[index]->getWidth(), sections[index]->getHeight());
    viewport.setViewPosition(0, 0);
}

void PreferencesView::addHeading(const juce::String& text)
{
    addHeading(text, {}, {});
}

void PreferencesView::addHeading(const juce::String& text, const juce::String& linkText, std::function<void()> onLink)
{
    const auto index = sections.size();
    auto& section = *sections.emplace_back(std::make_unique<Section>());
    content.addChildComponent(section);
    sidebar.addAndMakeVisible(section.button);
    section.button.setComponentID("category");
    section.button.setButtonText(text);
    section.button.onClick = [this, index] { selectSection(index); };
    auto& heading = makeLabel(text);
    heading.setFont(juce::FontOptions(18.0f, juce::Font::bold));
    juce::HyperlinkButton* link = nullptr;
    if (onLink)
    {
        link = &add(std::make_unique<juce::HyperlinkButton>());
        link->setButtonText(linkText);
        link->setFont(juce::FontOptions(13.0f), false, juce::Justification::centredRight);
        link->setColour(juce::HyperlinkButton::textColourId, SettingsLookAndFeel::mint);
        link->onClick = std::move(onLink);
    }
    section.rows.push_back([&heading, link](int y, int w) {
        const int titleWidth = juce::GlyphArrangement::getStringWidthInt(heading.getFont(), heading.getText()) + 8;
        heading.setBounds(kMarginX, y, titleWidth, 32);
        if (link) link->setBounds(kMarginX + titleWidth, y, w - titleWidth, 32);
        return y + 42;
    });
    if (index == 0) selectSection(0);
}

void PreferencesView::addToggle(const juce::String& text, std::function<bool()> get,
                                std::function<void(bool)> set, const juce::String& tooltip)
{
    auto& b = add(std::make_unique<juce::ToggleButton>(text));
    b.setTooltip(tooltip);
    b.onClick = [&b, set = std::move(set)] { set(b.getToggleState()); };
    addSwitchRow(b);
    syncs.push_back([&b, get = std::move(get)] { b.setToggleState(get(), juce::dontSendNotification); });
}

void PreferencesView::addChoice(const juce::String& title, const Choices& choices,
                                std::function<int()> get, std::function<void(int)> set)
{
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
    addField(title, c);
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
    auto& s = add(std::make_unique<TypeInSlider>());
    s.setSliderStyle(juce::Slider::LinearHorizontal);
    s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 76, 28);
    s.setRange(range, step);
    s.setTextValueSuffix(suffix);
    s.setScrollWheelEnabled(false);   // ページをスクロールしている途中で値が変わらないように
    s.setTooltip(tooltip);
    s.onValueChange = [&s, set = std::move(set)] { set(s.getValue()); };
    addField(title, s);
    syncs.push_back([&s, get = std::move(get)] { s.setValue(get(), juce::dontSendNotification); });
}

void PreferencesView::addDeviceSwitch(DeviceSwitch spec)
{
    const auto d = std::make_shared<const DeviceSwitch>(std::move(spec));
    auto& b = add(std::make_unique<juce::ToggleButton>(d->text));
    b.setTooltip(d->tooltip);
    addSwitchRow(b);
    auto& c = makeCombo();
    c.setTextWhenNothingSelected(tr(u8"デバイスを選択…"));
    for (int i = 0; i < d->devices.size(); ++i) c.addItem(d->devices[i], i + 1);
    addField(d->deviceTitle, c);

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
    const int side = juce::jlimit(135, 180, getWidth() / 4);
    const int height = getHeight() - theme.header - theme.footer - 1;
    navigation.setBounds(0, theme.header + 1, side, height);
    sidebar.setSize(side - navigation.getScrollBarThickness(), 28 + (int) sections.size() * kNavRow);
    viewport.setBounds(side, theme.header + 1, getWidth() - side, height);
    const int w = viewport.getWidth() - viewport.getScrollBarThickness();
    int top = 14;
    for (auto& section : sections)
    {
        section->button.setBounds(12, top, sidebar.getWidth() - 16, kNavRow - 4);
        top += kNavRow;
        int y = 16;
        section->dividers.clear();
        for (auto& place : section->rows)
        {
            y = place(y, w - kMarginX * 2);
            section->dividers.push_back(y);
        }
        section->setSize(w, y + 14);
        if (section->isVisible()) content.setSize(w, section->getHeight());
    }
    resetBtn.setBounds(20, getHeight() - 48, 155, 34);
    closeBtn.setBounds(getWidth() - 136, getHeight() - 48, 112, 34);
}

void PreferencesView::Section::paint(juce::Graphics& g)
{
    g.setColour(SettingsLookAndFeel::border);
    for (int y : dividers)
        g.fillRect(kMarginX, y, getWidth() - 2 * kMarginX, 1);
}

void PreferencesView::paint(juce::Graphics& g)
{
    theme.frame(g, getLocalBounds(), tr(u8"環境設定"));
    g.setColour(juce::Colour(0xff202228));
    g.fillRect(navigation.getBounds());
}
