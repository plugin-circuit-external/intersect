#pragma once
#include <juce_core/juce_core.h>

// The WebAssembly build (wclap/): no threads, no processes, no network, and files live in memory.
#ifndef INTERSECT_WEBCLAP
 #define INTERSECT_WEBCLAP 0
#endif

// File-type rules and on-disk locations shared by the processor, the editor and the browser.
namespace AppFiles
{
constexpr const char* kPresetExtension = ".intersectpreset";

inline bool isSupportedAudioExtension (const juce::String& extension)
{
    const auto ext = extension.toLowerCase();
    if (ext == ".rx2" || ext == ".ogg")
        return ! INTERSECT_WEBCLAP;   // built without VelociLoops and Ogg Vorbis
    return ext == ".wav" || ext == ".ogg" || ext == ".aiff"
        || ext == ".aif" || ext == ".flac" || ext == ".mp3";
}

inline bool isSupportedAudioFile (const juce::File& file)
{
    return isSupportedAudioExtension (file.getFileExtension());
}

/** REX2 loop files are decoded with VelociLoops, not the JUCE audio format readers. */
inline bool isRex2File (const juce::File& file)
{
    return file.getFileExtension().toLowerCase() == ".rx2";
}

inline bool isPresetFile (const juce::File& file)
{
    return file.hasFileExtension (kPresetExtension);
}

/** Per-user INTERSECT folder: settings.yaml, themes/, presets/, downloaded runtimes and models. */
inline juce::File getSettingsDir()
{
   #if INTERSECT_WEBCLAP
    return juce::File ("/INTERSECT");
   #endif
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
               .getChildFile ("INTERSECT");
}

/** Per-user folder for downloaded tools: ~/.local/share/INTERSECT on Linux (like the ONNX Runtime
    bundles), the settings folder elsewhere. */
inline juce::File getDataDir()
{
   #if JUCE_LINUX
    return juce::File::getSpecialLocation (juce::File::userHomeDirectory)
               .getChildFile (".local").getChildFile ("share").getChildFile ("INTERSECT");
   #else
    return getSettingsDir();
   #endif
}

inline juce::File getPresetsDir()
{
    return getSettingsDir().getChildFile ("presets");
}

/** Where audio embedded in presets is unpacked on load, one content-hash folder per file. */
inline juce::File getPresetSampleCacheDir()
{
   #if INTERSECT_WEBCLAP
    return juce::File ("/kit");   // outside the settings folder: what it holds is saved in the session
   #endif
    return getSettingsDir().getChildFile ("preset-samples");
}

#if INTERSECT_WEBCLAP
/** The audio files the user has opened in the page. */
inline juce::File getSamplesDir() { return juce::File ("/Samples"); }
#endif

/** A file or folder in a message: exports from the page are downloads, folders as a ZIP. */
inline juce::String displayPath (const juce::File& file)
{
   #if INTERSECT_WEBCLAP
    return file.isDirectory() ? file.getFileName() + ".zip" : file.getFileName();
   #else
    return file.getFullPathName();
   #endif
}
}
