/*
    What INTERSECT's two halves exchange beside parameters and the host's states. The module (module.cpp) has the engine, the
    kit, the undo history and does everything that changes them; the editor (editor.cpp) runs on a second processor, which shows
    what the module says and hands over what the user does.

    Numbers are little-endian, both halves are wasm32 and built from the same sources: plain structs go as they are.
*/

#pragma once

#include "AppFiles.h"
#include "PluginProcessor.h"

#include <wclap_juce/file_sync.h>
#include <wclap_juce/protocol.h>

#include <type_traits>

namespace intersect_sync
{
enum Frame : juce::uint8
{
    kFile = juce::webclap::protocol::firstPluginType, // both: a file in the settings folder (presets, themes, settings.yaml)
    kKitFile,      // both: a file of the kit, see getKitFolder()
    kReady,        // module: the page has all files now
    kEngine,       // module: Engine, the kit's samples, the last preset saved
    kStatus,       // module: Status

    kCommand,      // page: IntersectProcessor::Command
    kUndoStep,     // page: enqueueUiUndoSnapshot
    kLoad,         // page: append, paths
    kRelink,       // page: pairs of id and path
    kReorder,      // page: id, index
    kDuplicate,    // page: id
    kDelete,       // page: ids
    kLoadPreset,   // page: path below the settings folder
    kSavePreset,   // page: path below the settings folder
    kPreviewFile,  // page: path, contents (none if it is the one before)
    kPreview,      // page: PreviewCall, gain in dB
    kMessage,      // page: warning, source, text
    kShared,       // page: mask of what changed, Shared
    kDragPreview,  // page: position to play from while the mouse is held, -1 stops
    kEndGesture,   // page
    kPalette,      // page: 16 colours
    kSeen          // page: got the last Engine. Lets the module tell the host that there is something to save
};

enum PreviewCall { previewPause, previewResume, previewStop, previewGain };

using Processor = IntersectProcessor;
using Command = Processor::Command;
using Snapshot = Processor::UiSliceSnapshot;

static_assert (std::is_trivially_copyable_v<Command> && std::is_trivially_copyable_v<Snapshot>);

/** The kit's samples: <checksum>/<name>, as in the original's cache for the samples of presets. Every file has one place for ever,
    in every instance, so a path in a session or an undo step always means the same sound. */
inline juce::File getKitFolder() { return AppFiles::getPresetSampleCacheDir(); }

//==============================================================================
/** What the editor and the engine both set. */
struct Shared
{
    float zoom = 1.0f, scroll = 0.0f;
    juce::int32 selectedSample = -1, middleC = 4;
    juce::int32 midiSelectsSlice = 0, snapToZero = 0;
    juce::int32 nrpnEnabled = 0, nrpnChannel = 0, nrpnConsume = 1;
    juce::int32 dragStart = 0, dragEnd = 0, dragOwner = 0, dragSlice = -1; // in this order: the slice says that the rest is there

    static constexpr int size = 13;

    static Shared of (const Processor& p)
    {
        constexpr auto relaxed = std::memory_order_relaxed;
        return { p.zoom.load (relaxed), p.scroll.load (relaxed), p.selectedSessionSampleId.load (relaxed), p.middleCOctave.load (relaxed),
                 p.midiSelectsSlice.load (relaxed), p.snapToZeroCrossing.load (relaxed), p.midiEditState.enabled.load (relaxed),
                 p.midiEditState.channel.load (relaxed), p.midiEditState.consumeMidiEditCc.load (relaxed),
                 p.liveDragBoundsStart.load (relaxed), p.liveDragBoundsEnd.load (relaxed), p.liveDragOwner.load (relaxed), p.liveDragSliceIdx.load() };
    }

    std::array<juce::uint32, size> words() const
    {
        static_assert (sizeof (Shared) == size * sizeof (juce::uint32));
        return std::bit_cast<std::array<juce::uint32, size>> (*this);
    }

    juce::uint32 differences (const Shared& other) const
    {
        juce::uint32 mask = 0;
        for (size_t i = 0; i < size; ++i)
            mask |= words()[i] != other.words()[i] ? 1u << i : 0u;
        return mask;
    }

    void applyTo (Processor& p, juce::uint32 mask) const
    {
        auto set = [&, bit = 0] (auto& target, auto value) mutable
        {
            if ((mask & (1u << bit++)) != 0)
                target.store ((decltype (target.load())) value);
        };
        const auto fraction = [] (float value, float low, float high) { return std::isfinite (value) ? juce::jlimit (low, high, value) : low; };

        set (p.zoom, fraction (zoom, 1.0f, 16384.0f));
        set (p.scroll, fraction (scroll, 0.0f, 1.0f));
        set (p.selectedSessionSampleId, selectedSample);
        set (p.middleCOctave, juce::jlimit (3, 5, middleC));
        set (p.midiSelectsSlice, midiSelectsSlice != 0);
        set (p.snapToZeroCrossing, snapToZero != 0);
        set (p.midiEditState.enabled, nrpnEnabled != 0);
        set (p.midiEditState.channel, juce::jlimit (0, 16, nrpnChannel));
        set (p.midiEditState.consumeMidiEditCc, nrpnConsume != 0);
        set (p.liveDragBoundsStart, dragStart);
        set (p.liveDragBoundsEnd, dragEnd);
        set (p.liveDragOwner, dragOwner);
        set (p.liveDragSliceIdx, juce::jlimit (-1, SliceManager::kMaxSlices - 1, dragSlice));
    }
};

/** What moves by itself, about 30 times a second. */
struct Status
{
    juce::uint32 received = 0; // frames of the page, so that it doesn't take back what it has just set
    Shared shared;
    double sampleRate = 0.0;
    float bpm = 120.0f;
    juce::int32 lazyActive = 0, lazyPlaying = 0, lazyPosition = 0;
    juce::int32 previewState = 0; // AuditionStatus::State
    float previewPosition = 0.0f;
    juce::int32 boundaryActive = 0, boundarySlice = -1, boundaryStart = 0, boundaryEnd = 0, boundaryEdge = 0;
    std::array<float, VoicePool::kMaxVoices> positions {}, crossfades {};
    std::array<juce::int32, VoicePool::kMaxVoices> slices {};
};

//==============================================================================
inline void writePath (juce::OutputStream& out, const juce::File& file, const juce::File& folder)
{
    out.writeString (file.getRelativePathFrom (folder));
}

/** Nothing for a path that leaves the folder. */
inline juce::File readPath (juce::InputStream& in, const juce::File& folder)
{
    const auto path = in.readString();
    if (path.isEmpty() || juce::StringArray::fromTokens (path, "/", {}).contains (".."))
        return {};
    const juce::File file (folder.getFullPathName() + "/" + path);
    return file.isAChildOf (folder) ? file : juce::File();
}

/** The samples of a kit that are files. */
inline std::vector<juce::File> readPaths (juce::InputStream& in)
{
    std::vector<juce::File> files;
    for (auto left = in.readInt(); left > 0 && ! in.isExhausted(); --left)
        if (const auto file = readPath (in, getKitFolder()); file != juce::File())
            files.push_back (file);
    return files;
}
} // namespace intersect_sync
