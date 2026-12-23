// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "StatusBar.h"
#include "../Localisation.h"
#include "../AppColours.h"

#if JUCE_MAC || JUCE_IOS
 #include <mach/mach.h>
#elif JUCE_WINDOWS
 #include <windows.h>
 #include <psapi.h>
#endif

// プロセスの実使用メモリ (MB)。取得できない環境では 0 を返す。
static double getProcessMemoryMB()
{
   #if JUCE_MAC || JUCE_IOS
    mach_task_basic_info info {};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                  reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS)
        return (double) info.resident_size / (1024.0 * 1024.0);
   #elif JUCE_WINDOWS
    PROCESS_MEMORY_COUNTERS pmc {};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return (double) pmc.WorkingSetSize / (1024.0 * 1024.0);
   #endif
    return 0.0;
}

namespace
{
juce::String hzText(double r) { return juce::String((juce::int64) std::llround(r)) + " Hz"; }
juce::FontOptions textFont()  { return juce::FontOptions(11.0f); }
}

StatusBar::StatusBar()  { startTimerHz(1); }
StatusBar::~StatusBar() { stopTimer(); }

void StatusBar::timerCallback()
{
    cpuPercent = getCpuPercent ? getCpuPercent() : 0.0;
    memoryMB   = getProcessMemoryMB();
    if (message.isNotEmpty() && juce::Time::getMillisecondCounter() >= messageExpiresAtMs)
    {
        message.clear();
        repaint();
    }
    update();
}

void StatusBar::setBitDepth(int bits) { bitDepth = bits; update(); }

void StatusBar::setSampleRates(double deviceSr, std::vector<double> mismatched)
{
    deviceRate      = deviceSr;
    mismatchedRates = std::move(mismatched);
    if (mismatchedRates.empty() && hovered == Id::sampleRate) setHovered(Id::none);   // もう押せない
    update();
}

void StatusBar::setMessage(const juce::String& text, int durationMs)
{
    message = text;
    messageExpiresAtMs = juce::Time::getMillisecondCounter() + (juce::uint32) juce::jmax(0, durationMs);
    repaint();
}

void StatusBar::setWaveformProgress(int remaining, int total)
{
    wfRemaining = remaining;
    wfTotal     = total;
    repaint();
}

//==============================================================================
// 並べる項目を作り直す。見た目が変わった時だけ描き直す
void StatusBar::update()
{
    std::vector<Item> now;
    int x = 8;
    const auto left = [&](Id id, const juce::String& text, int width)
    {
        now.push_back({ id, text, { x, 0, width, getHeight() } });
        x += width;
    };
    const auto widthOf = [](const juce::String& text, int atLeast)
    {
        return juce::jmax(atLeast, juce::GlyphArrangement::getStringWidthInt(juce::Font(textFont()), text) + 24);
    };

    left(Id::cpu,    juce::String::formatted("CPU: %.1f%%", cpuPercent), 120);
    left(Id::memory, juce::String::formatted("Memory: %.0f MB", memoryMB), 140);
    if (deviceRate > 0.0)
    {
        // 普段は機器のレート。音声ファイルと違っていれば両方
        juce::StringArray files;
        for (const double r : mismatchedRates) files.add(hzText(r));
        const auto text = files.isEmpty() ? hzText(deviceRate)
                                          : tr(u8"音声 {FILE} / 機器 {DEV}").replace("{FILE}", files.joinIntoString(", "))
                                                                            .replace("{DEV}", hzText(deviceRate));
        left(Id::sampleRate, text, widthOf(text, 90));
    }
    if (bitDepth > 0)
    {
        const auto text = juce::String(bitDepth) + (bitDepth >= 32 ? " bit float" : " bit");
        left(Id::bitDepth, text, widthOf(text, 60));
    }
    int right = getWidth();
    const auto fromRight = [&](Id id, const juce::String& text, int width)
    {
        right -= width;
        now.push_back({ id, text, { right, 0, width, getHeight() } });
    };
    fromRight(Id::shortcuts, platformMenuShortcut(juce::String::fromUTF8(u8"⌘/")) + "  " + tr(u8"ショートカット"), 138);
    fromRight(Id::lyrics,    tr(u8"歌詞パッド"), 92);

    messageArea = { x + 8, 0, juce::jmax(0, right - 8 - (x + 8)), getHeight() };   // 残った真ん中
    if (now == items) return;
    items = std::move(now);
    repaint();
}

void StatusBar::paint(juce::Graphics& g)
{
    g.fillAll(AppColours::panelBg);
    g.setColour(AppColours::separator);
    g.drawLine(0.0f, 0.0f, (float) getWidth(), 0.0f, 1.0f);
    g.setFont(textFont());

    for (const auto& item : items)
    {
        const bool atRight = item.id == Id::shortcuts || item.id == Id::lyrics;
        const bool hot     = item.id == hovered;
        const bool warning = item.id == Id::sampleRate && ! mismatchedRates.empty();
        if (warning)
        {
            g.setColour(AppColours::recRed.withAlpha(hot ? 0.35f : 0.22f));
            g.fillRect(item.area.reduced(2, 3));
        }
        g.setColour(hot ? AppColours::textBright : warning ? AppColours::text : AppColours::textDim);
        g.drawText(item.text, item.area.reduced(atRight ? 8 : 0, 0), juce::Justification::centred);

        const float edge = (float) (atRight ? item.area.getX() : item.area.getRight());
        g.setColour(AppColours::separator);
        g.drawLine(edge, 2.0f, edge, (float) (getHeight() - 2), 1.0f);
    }

    // 波形を読み込んでいる間は、その進み具合を先に出す
    const bool loading = wfRemaining > 0;
    g.setColour(loading ? AppColours::accent : AppColours::textDim);
    g.drawText(loading ? tr(u8"波形を読み込み中… ") + juce::String(juce::jmax(0, wfTotal - wfRemaining)) + " / " + juce::String(wfTotal)
                       : message,
               messageArea, juce::Justification::centredLeft);
}

//==============================================================================
// 押せる項目。レートは、音声ファイルと違っている時だけ
StatusBar::Id StatusBar::clickableAt(juce::Point<int> p) const
{
    for (const auto& item : items)
        if (item.area.contains(p) && (item.id == Id::shortcuts || item.id == Id::lyrics
                                      || (item.id == Id::sampleRate && ! mismatchedRates.empty())))
            return item.id;
    return Id::none;
}

void StatusBar::mouseDown(const juce::MouseEvent& e)
{
    switch (clickableAt(e.getPosition()))
    {
        case Id::sampleRate: if (onSampleRateClicked) onSampleRateClicked(); break;
        case Id::shortcuts:  if (onHelpClicked)       onHelpClicked();       break;
        case Id::lyrics:     if (onLyricsClicked)     onLyricsClicked();     break;
        default: break;
    }
}

void StatusBar::setHovered(Id id)
{
    setMouseCursor(id != Id::none ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    if (std::exchange(hovered, id) != id) repaint();
}

juce::String StatusBar::getTooltip()
{
    const auto p = getMouseXYRelative();
    if (std::none_of(items.begin(), items.end(), [p](const auto& i) { return i.id == Id::sampleRate && i.area.contains(p); }))
        return {};
    if (! mismatchedRates.empty())
        return tr(u8"音声ファイルとオーディオ機器のサンプリングレートが一致していません。"
                  u8"このままだと音程が変わり、ノイズが出ます。クリックで直し方を表示します");
    return tr(u8"オーディオ機器のサンプリングレート (音声ファイルと一致しています)");
}
