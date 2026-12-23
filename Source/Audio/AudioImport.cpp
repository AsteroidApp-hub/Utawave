// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "AudioImport.h"
#include "LufsMeter.h"
#include "../Localisation.h"

namespace
{
// 1 つの作業の進み具合 (0〜1) を、全体の中の from〜to に直して伝える
std::function<bool(double)> part(const std::function<bool(double)>& whole, double from, double to)
{
    return [&whole, from, to](double p) { return whole(from + (to - from) * juce::jlimit(0.0, 1.0, p)); };
}
}

AudioImport::Result AudioImport::run(const juce::Array<juce::File>& sources, const Report& report)
{
    Result result;
    const int n = sources.size();
    for (int i = 0; i < n; ++i)
    {
        const auto label = sources[i].getFileName()
                         + (n > 1 ? " (" + juce::String(i + 1) + "/" + juce::String(n) + ")" : juce::String());
        const Progress progress = [&](double p) { return ! report || report((i + juce::jlimit(0.0, 1.0, p)) / n, label); };
        if (! progress(0.0)) break;

        Item item;
        juce::String error;
        const auto outcome = importOne(sources[i], progress, item, error);
        if (outcome == Outcome::cancelled) break;
        if (outcome == Outcome::failed) { result.failures.add(sources[i].getFileName() + ": " + error); continue; }
        progress(1.0);
        result.items.push_back(std::move(item));
    }
    return result;
}

// 進み具合の割り当て: 変換 0〜0.7 / 写す 0.7〜0.9 / 音量を測る 0.9〜1
AudioImport::Outcome AudioImport::importOne(const juce::File& src, const Progress& progress, Item& item, juce::String& error)
{
    const auto converted = importer.importFile(src, settings.sampleRate, settings.outputBits, part(progress, 0.0, 0.7));
    if (converted.cancelled) return Outcome::cancelled;
    if (! converted.success) { error = converted.errorMessage; return Outcome::failed; }

    const auto outcome = placeInFolder(converted.file, converted.wasResampled, progress, item.file, error);
    if (outcome != Outcome::done) return outcome;
    const auto removeCopy = [&] { if (item.file != src) item.file.deleteFile(); };   // 使わないファイルを Audio フォルダに残さない

    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(item.file));
    if (reader == nullptr)
    {
        removeCopy();
        error = tr(u8"ファイルを読み込めませんでした。");
        return Outcome::failed;
    }
    item.name     = src.getFileNameWithoutExtension();
    item.duration = (double) reader->lengthInSamples / juce::jmax(1.0, reader->sampleRate);
    item.stereo   = reader->numChannels >= 2;
    reader.reset();

    bool cancelled = ! progress(0.9);
    if (! cancelled && settings.loudnessTarget)
    {
        const auto measuring = part(progress, 0.9, 1.0);
        const double lufs = LufsMeter::measureFileSegment(item.file, formats, 0.0, item.duration, 1.0f,
            [&](double p) { cancelled = cancelled || ! measuring(p); return ! cancelled; });
        if (std::isfinite(lufs))
            item.volumeDb = LufsMeter::volumeToReach(*settings.loudnessTarget, lufs);
    }
    if (! cancelled) return Outcome::done;
    removeCopy();
    return Outcome::cancelled;
}

// Audio フォルダへ写す (もう中にあればそのまま)。temporary = 変換で作った一時ファイル (最後に消す)
AudioImport::Outcome AudioImport::placeInFolder(const juce::File& converted, bool temporary, const Progress& progress,
                                                juce::File& placed, juce::String& error)
{
    const juce::ScopeGuard cleanUp { [&] { if (temporary && converted != placed) converted.deleteFile(); } };
    if (! progress(0.7)) return Outcome::cancelled;
    if (converted.isAChildOf(settings.folder)) { placed = converted; return Outcome::done; }

    auto dest = settings.folder.getChildFile(converted.getFileName());
    if (dest.existsAsFile()) dest = dest.getNonexistentSibling();

    // WAV は、テンポなどの余分なタグを除きながら写す (変換したファイルには元から入っていない)。できなければそのまま写す
    bool copied = false;
    if (! temporary && settings.stripMetadata && converted.hasFileExtension("wav"))
    {
        juce::String why;
        copied = importer.copyStrippingMetadata(converted, dest, why, part(progress, 0.7, 0.9));
        if (why == "cancelled") return Outcome::cancelled;
    }
    if (copied || converted.copyFileTo(dest)) { placed = dest; return Outcome::done; }

    // 曲の外のファイルを指すクリップを黙って作らない (元のファイルを動かす/消すと音が無くなる)
    dest.deleteFile();   // 途中まで書いたファイルを残さない
    error = tr(u8"プロジェクトのフォルダへコピーできませんでした。\nディスクの空き容量と書き込み権限を確認してください。");
    return Outcome::failed;
}
