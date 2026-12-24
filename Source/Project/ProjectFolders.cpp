// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ProjectFolders.h"

namespace
{
juce::File documents() { return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory); }

// 波形のキャッシュのほかに、残しておくファイルが 1 つも無いか
bool isUnused(const juce::File& folder)
{
    const auto cache = folder.getChildFile("Cache");
    for (const auto& f : folder.findChildFiles(juce::File::findFiles, true, "*"))
        if (f.getFileName() != ".DS_Store" && ! f.isAChildOf(cache)) return false;
    return true;
}
}

ProjectFolders::ProjectFolders()
{
    const auto root = documents().getChildFile("Utawave");
    for (const auto& old : root.findChildFiles(juce::File::findDirectories, false, "Untitled-*"))   // 落ちた時や以前の版の残り
        if (isUnused(old)) old.deleteRecursively();
    untitled = root.getChildFile("Untitled-" + juce::Time::getCurrentTime().formatted("%Y%m%d_%H%M%S"));
    for (auto* name : { "Audio", "Cache" }) untitled.getChildFile(name).createDirectory();
}

ProjectFolders::~ProjectFolders()
{
    if (untitled.isDirectory() && isUnused(untitled)) untitled.deleteRecursively();
}

juce::String ProjectFolders::name() const { return isSaved() ? song.getFileNameWithoutExtension() : juce::String(); }

juce::File ProjectFolders::made(const char* folderName) const
{
    const auto f = folder().getChildFile(folderName);
    f.createDirectory();
    return f;
}

juce::File ProjectFolders::backup() const
{
    return folder().isDirectory() ? made("Backup") : juce::File();
}

juce::File ProjectFolders::whereToBrowse() const { return isSaved() ? song.getParentDirectory() : documents(); }

juce::File ProjectFolders::araData(const juce::File& song)
{
    return song.getSiblingFile("ARA").getChildFile(juce::File::createLegalFileName(song.getFileNameWithoutExtension()));
}

juce::File ProjectFolders::araDataToLoad(const juce::File& song)
{
    const auto own = araData(song);
    return own.isDirectory() ? own : song.getSiblingFile("ARA");
}
