// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <functional>

/** OS の「ファイルを選ぶ画面」。選ぶまで待たずに戻り、選んだ後に知らせる (やめた時は空の一覧)。1 枚だけ開く。 */
class FilePicker
{
public:
    using Browser = juce::FileBrowserComponent;
    using Picked  = std::function<void(const juce::Array<juce::File>&)>;

    void open(const juce::String& title, const juce::File& from, const juce::String& wildcard, bool several, Picked fn)
    {
        launch(title, from, wildcard, Browser::openMode | Browser::canSelectFiles | (several ? Browser::canSelectMultipleItems : 0), std::move(fn));
    }
    void save(const juce::String& title, const juce::File& from, const juce::String& wildcard, std::function<void(const juce::File&)> picked)
    {
        launch(title, from, wildcard, Browser::saveMode | Browser::canSelectFiles | Browser::warnAboutOverwriting,
               [picked = std::move(picked)](const juce::Array<juce::File>& files) { picked(files.isEmpty() ? juce::File() : files[0]); });
    }

    std::unique_ptr<juce::FileChooser> chooser;   // 開いている画面

private:
    void launch(const juce::String& title, const juce::File& from, const juce::String& wildcard, int flags, Picked fn)
    {
        chooser = std::make_unique<juce::FileChooser>(title, from, wildcard);
        chooser->launchAsync(flags, [fn = std::move(fn)](const juce::FileChooser& c) { fn(c.getResults()); });
    }
};
