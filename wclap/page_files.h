/*
    Files the user picks in the page. The next dialog deletes them, so they move to where the browser of the original shows them:
    audio to "Samples", presets and themes to their folders. Used by the original's editor, for ui.wasm only.
*/

#pragma once

#include "AppFiles.h"
#include "PluginProcessor.h"

namespace PageFiles
{
/** The page keeps these files in its memory. */
constexpr juce::int64 maxSampleBytes = 256 << 20;

inline juce::int64 sizeOf (const juce::File& folder)
{
    juce::int64 size = 0;
    for (const auto& entry : juce::RangedDirectoryIterator (folder, true, "*", juce::File::findFiles))
        size += entry.getFileSize();
    return size;
}

/** Moves a file into the folder, as "name (2)" if something else has that name. Returns where it is now, nothing if it couldn't. */
inline juce::File move (const juce::File& file, const juce::File& folder)
{
    // getChildFile() takes a name that starts with "~" for an absolute path
    juce::File target (folder.getFullPathName() + "/" + file.getFileName());
    if (target.existsAsFile() && target.hasIdenticalContentTo (file))
        return target;
    if (target.exists())
        target = target.getNonexistentSibling (true);
    return folder.createDirectory().wasOk() && file.moveFileTo (target) ? target : juce::File();
}

inline juce::File folderFor (const juce::File& file)
{
    if (AppFiles::isPresetFile (file))
        return AppFiles::getPresetsDir();
    if (file.hasFileExtension ("intersectstyle"))
        return AppFiles::getSettingsDir().getChildFile ("themes");
    return AppFiles::isSupportedAudioFile (file) ? AppFiles::getSamplesDir() : juce::File();
}

/** Returns the audio files and presets, where they are now. */
inline std::vector<juce::File> keep (const juce::Array<juce::File>& picked, IntersectProcessor& processor)
{
    std::vector<juce::File> files;
    auto room = maxSampleBytes - sizeOf (AppFiles::getSamplesDir());
    juce::String theme;
    for (const auto& file : picked)
    {
        const auto folder = folderFor (file);
        if (folder == juce::File())
            continue;
        if (folder == AppFiles::getSamplesDir() && (room -= file.getSize()) < 0)
        {
            processor.showTransientStatusMessage ("Samples can hold " + juce::File::descriptionOfSizeInBytes (maxSampleBytes) + " - not everything was opened", true);
            break;
        }
        const auto kept = move (file, folder);
        if (file.hasFileExtension ("intersectstyle"))
            theme = kept.getFileNameWithoutExtension();
        else if (kept != juce::File())
            files.push_back (kept);
    }
    if (theme.isNotEmpty())
        processor.showTransientStatusMessage ("Added theme " + theme + ", choose it in the settings", false);
    return files;
}

/** The audio files of a folder, with its folders. Returns where it is now. */
inline juce::File keepFolder (const juce::File& picked)
{
    if (! picked.isDirectory())
        return {};

    const juce::File target (AppFiles::getSamplesDir().getFullPathName() + "/" + picked.getFileName());
    auto room = maxSampleBytes - sizeOf (AppFiles::getSamplesDir());
    juce::Array<juce::File> found;
    picked.findChildFiles (found, juce::File::findFiles, true);
    found.sort();
    for (const auto& file : found)
        if (AppFiles::isSupportedAudioFile (file) && (room -= file.getSize()) >= 0)
            move (file, juce::File (target.getFullPathName() + "/" + file.getParentDirectory().getRelativePathFrom (picked)));
    return target.isDirectory() ? target : juce::File();
}
} // namespace PageFiles
