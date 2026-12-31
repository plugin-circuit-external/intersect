/*
    The folder a host gives the module to keep things in ("/presets"), if it has one. The module's own files are in memory
    (circuit_forge_memfs), which also works where there is none; this keeps a copy of the user's presets, themes and settings.
    Main thread only. Every call does nothing without such a folder.
*/

#pragma once

#include <juce_core/juce_core.h>

#include <map>

class HostFolder
{
public:
    /** Everything below `name` in the host's folder. */
    explicit HostFolder (const juce::String& name);

    bool exists() const noexcept { return descriptor >= 0; }
    /** Paths below the folder, with their sizes. */
    std::map<juce::String, juce::int64> list() const;
    bool read (const juce::String& path, juce::MemoryBlock& contents) const;
    /** Writes beside the file first: other instances never see half of it. */
    bool write (const juce::String& path, const juce::MemoryBlock& contents) const;
    void remove (const juce::String& path) const;

private:
    void list (const juce::String& folder, int depth, std::map<juce::String, juce::int64>& files) const;

    int descriptor = -1;
    juce::String root;
};
