/*
    INTERSECT as module.wasm: the original's processor, wrapped by the kit's plugin.cpp. INTERSECT_HEADLESS leaves out the
    editor, which is ui.wasm (editor.cpp). sync.h lists what the two exchange beside parameters and states.

    The original saves the paths of the samples. Nobody can look them up here, so the session carries the files, behind what the
    original writes; sessions of the original open as after a move to another machine: their samples can be relinked.
*/

#include "host_folder.h"
#include "state/SessionState.h"
#include "sync.h"

#include <wclap_juce/plugin.h>

#include <clap/plugin-features.h>

#include <atomic>
#include <set>

namespace
{
using namespace intersect_sync;

constexpr char filesMagic[] = "INTERSECT kit 01"; // 16 characters, the last bytes of a session
constexpr juce::int64 maxKitBytes = 384 << 20;

juce::File getPreviewFolder() { return juce::File ("/preview"); }

//==============================================================================
class ModuleProcessor final : public IntersectProcessor
{
public:
    //==============================================================================
    void getStateInformation (juce::MemoryBlock& block) override
    {
        auto state = captureSessionState();
        if (state.sessionSamples.empty() && restoring())
        {
            // The first block takes the samples of a restored session over. Until then they are what was restored
            if (auto restored = StateFormat::read (restoredState.getData(), restoredState.getSize()).state)
            {
                restored->apvtsXml = state.apvtsXml;
                state = std::move (*restored);
            }
        }

        juce::MemoryOutputStream out (block, false);
        StateFormat::write (state, out);
        if (savingPreset)
            return; // which embeds the samples itself

        juce::StringArray paths;
        for (const auto& sample : state.sessionSamples)
            paths.addIfNotAlreadyThere (sample.filePath);
        paths.addIfNotAlreadyThere (state.filePath);

        const auto start = out.getPosition();
        for (const auto& path : paths)
        {
            // A session of the original has any path, or none that a File could be made of
            const auto folder = getKitFolder().getFullPathName() + "/";
            const auto file = path.startsWith (folder) ? juce::File (path) : juce::File();
            juce::MemoryBlock contents;
            if (! file.getFullPathName().startsWith (folder) || ! file.loadFileAsData (contents))
                continue;
            writePath (out, file, getKitFolder());
            out.writeInt ((int) contents.getSize());
            out.write (contents.getData(), contents.getSize());
        }
        if (out.getPosition() == start)
            return;
        out.writeInt ((int) (out.getPosition() - start));
        out.write (filesMagic, 16);
    }

    void setStateInformation (const void* data, int size) override
    {
        size = juce::jmax (0, size);
        const auto* bytes = static_cast<const char*> (data);
        if (size > 20 && std::memcmp (bytes + size - 16, filesMagic, 16) == 0)
        {
            const auto length = juce::ByteOrder::littleEndianInt (bytes + size - 20);
            if (length <= (juce::uint32) (size - 20))
            {
                size -= 20 + (int) length;
                unpack (bytes + size, length);
            }
        }

        restoredState.replaceAll (data, (size_t) size);
        IntersectProcessor::setStateInformation (data, size);
        restoredGeneration = presetLoadGeneration.load();
    }

    /** With the samples: they are nowhere else. */
    void savePresetAsync (const juce::File& destination, bool) override
    {
        const juce::ScopedValueSetter<bool> saving (savingPreset, true);
        IntersectProcessor::savePresetAsync (destination, true);
    }

    void prepareToPlay (double sampleRate, int blockSize) override
    {
        IntersectProcessor::prepareToPlay (sampleRate, blockSize);
        prepared = true;

        // What waits for the first block, now: a bounce doesn't leave the main thread time to decode for this rate
        applyWaitingEdits();
        startRequestedLoads();
        applyWaitingEdits();
    }

    //==============================================================================
    /** Edits and loads take effect at the start of a block. Without blocks, this does it. */
    void applyWhileStopped (bool pageOpen)
    {
        const auto now = juce::Time::getMillisecondCounter();
        if (const auto blocks = numBlocks.load(); blocks != lastBlocks)
        {
            lastBlocks = blocks;
            lastBlockTime = now;
        }
        if (now - lastBlockTime < 300 || ! (prepared || pageOpen))
            return;

        // A block that starts now is silent instead of waiting
        const juce::ScopedLock lock (getCallbackLock());
        if (numBlocks.load() != lastBlocks || isSuspended())
            return;
        applyWaitingEdits();
        startRequestedLoads();
        if (uiSnapshotDirty.exchange (false))
            publishUiSliceSnapshot();
    }

    /** Audio thread, after every block: true if the main thread has something to do. */
    bool countBlock() noexcept
    {
        // Every now and then: the original's timer frees what the audio thread is done with
        return numBlocks.fetch_add (1) % 16 == 0 || loadRequests.getNumWaiting() > 0
               || pendingParamRestoreIndex.load (std::memory_order_relaxed) >= 0;
    }

    /** What the audio thread changes, the main thread tells the host. */
    void sessionChanged() override { changed = true; }
    std::atomic<bool> changed { false };

    using IntersectProcessor::getStateSampleFilePaths;
    using IntersectProcessor::setUiStatusMessage;

private:
    bool restoring() const
    {
        return restoredState.getSize() > 0 && presetLoadGeneration.load() == restoredGeneration // no newer load
               && (completedLoadData.load() != nullptr || loadRequests.getNumWaiting() > 0);
    }

    static void unpack (const void* data, size_t size)
    {
        juce::MemoryInputStream in (data, size, false);
        while (! in.isExhausted())
        {
            const auto file = readPath (in, getKitFolder());
            const auto length = in.readInt();
            if (length < 0 || length > in.getNumBytesRemaining())
                return;
            // The folder has the checksum of the contents in its name: a file that is there is the same
            if (file != juce::File() && AppFiles::isSupportedAudioFile (file) && ! (file.existsAsFile() && file.getSize() == length)
                && file.getParentDirectory().createDirectory().wasOk())
                file.replaceWithData (static_cast<const char*> (in.getData()) + in.getPosition(), (size_t) length);
            in.skipNextBytes (length);
        }
    }

    juce::MemoryBlock restoredState;
    int restoredGeneration = 0;
    bool savingPreset = false;
    std::atomic<juce::uint32> numBlocks { 0 };
    juce::uint32 lastBlocks = 0, lastBlockTime = 0;
    bool prepared = false;
};

//==============================================================================
/** Runs on the main thread, while the audio thread may be processing. */
class Page final : public wclap_juce::PageExtension
{
public:
    void receive (juce::AudioProcessor& processor, std::uint8_t type, const void* payload, std::size_t size) override
    {
        auto& p = static_cast<ModuleProcessor&> (processor);
        ++received;
        juce::MemoryInputStream in (payload, size, false);
        execute (p, type, in, payload, size);
        p.applyWhileStopped (true);
    }

    void opened() override
    {
        loadFromHost();
        files.forget();
        kit.forget();
        justOpened = true;
        filesSent = false;
        received = 0;
        lastUpdate = juce::Time::getMillisecondCounter();
    }

    void releaseHeld (juce::AudioProcessor& processor) override
    {
        auto& p = static_cast<ModuleProcessor&> (processor);
        if (p.liveDragOwner.load() == 1)
        {
            p.liveDragSliceIdx = -1;
            p.liveDragOwner = 0;
        }
        if (std::exchange (dragPreview, false))
            p.shiftPreviewRequest = -1;
        p.pendingEndGesture = true;
        p.stopAudition();
    }

    void update (juce::AudioProcessor& processor, const Sender& send) override
    {
        auto& p = static_cast<ModuleProcessor&> (processor);
        lastUpdate = juce::Time::getMillisecondCounter();

        const auto version = p.getUiSliceSnapshotVersion();
        const auto saved = p.getPresetSaveVersion();
        if (justOpened || version != sentVersion || saved != sentPreset || ! filesSent)
        {
            // The page draws the samples from the files: they have to be there first
            filesSent = files.sendChanges ([&] (const auto& frame) { send (kFile, frame.data(), frame.size()); }, 1 << 20)
                        && kit.sendChanges ([&] (const auto& frame) { send (kKitFile, frame.data(), frame.size()); }, 1 << 20);
            if (filesSent)
            {
                if (std::exchange (justOpened, false))
                    send (kReady, nullptr, 0);
                sendEngine (p, send);
                sentVersion = version;
                sentPreset = saved;
            }
        }
        sendStatus (p, send);
    }

    bool needsMainThread (juce::AudioProcessor& processor) const noexcept override
    {
        return static_cast<ModuleProcessor&> (processor).countBlock();
    }

    void runMainThread (juce::AudioProcessor& processor) override
    {
        auto& p = static_cast<ModuleProcessor&> (processor);
        const auto isOpen = lastUpdate != 0 && juce::Time::getMillisecondCounter() - lastUpdate < 1000;
        p.applyWhileStopped (isOpen);
        p.applyDeferredParamRestore();
        keepSavedPreset (p);

        // With a page, its kSeen does this: telling the host here would send the whole session to the page
        if (! isOpen && p.changed.exchange (false))
            p.updateHostDisplay (juce::AudioProcessorListener::ChangeDetails {}.withNonParameterStateChanged (true));
    }

private:
    void execute (ModuleProcessor& p, std::uint8_t type, juce::MemoryInputStream& in, const void* payload, size_t size)
    {
        const auto readFile = [&] { return readPath (in, AppFiles::getSettingsDir()); };

        switch (type)
        {
            case kFile:
                if (const auto path = files.receive (payload, size); path.isNotEmpty())
                    storeInHost (path);
                break;
            case kKitFile:
                if (const auto path = kit.receive (payload, size); path.isNotEmpty())
                {
                    fresh.insert (path);
                    tidyKit (p);
                }
                break;
            case kCommand:
                if (Command command; read (payload, size, command) && command.type > Processor::CmdNone && command.type <= Processor::CmdSetMemberOutput
                    && juce::isPositiveAndNotGreaterThan (command.numPositions, (int) command.positions.size()) && std::isfinite (command.floatParam1))
                    p.pushCommand (command);
                break;
            case kUndoStep:
                p.enqueueUiUndoSnapshot();
                break;
            case kLoad:
            {
                const auto append = in.readBool(), importSlices = in.readBool();
                p.loadFilesAsync (readPaths (in), append, importSlices);
                fresh.clear();
                break;
            }
            case kRelink:
            {
                std::vector<std::pair<int, juce::File>> pairs;
                while (! in.isExhausted())
                {
                    const auto id = in.readInt();
                    if (const auto file = readPath (in, getKitFolder()); file != juce::File())
                        pairs.emplace_back (id, file);
                }
                p.relinkSessionSamplesAsync (pairs);
                fresh.clear();
                break;
            }
            case kReorder:
            {
                const auto id = in.readInt();
                p.reorderSessionSampleAsync (id, in.readInt());
                break;
            }
            case kDuplicate:
                p.duplicateSessionSampleAsync (in.readInt());
                break;
            case kDelete:
            {
                std::vector<int> ids;
                while (in.getNumBytesRemaining() >= 4)
                    ids.push_back (in.readInt());
                p.deleteSessionSamplesAsync (ids);
                break;
            }
            case kLoadPreset:
                if (const auto file = readFile(); file != juce::File())
                    p.loadPresetAsync (file);
                break;
            case kSavePreset:
                if (const auto file = readFile(); file != juce::File() && AppFiles::isPresetFile (file))
                    p.savePresetAsync (file, true);
                break;
            case kPreviewFile:
                preview (p, in);
                break;
            case kPreview:
            {
                const auto call = in.readInt();
                const auto gain = in.readFloat();
                if (call == previewPause)
                    p.pauseAudition();
                else if (call == previewResume)
                    p.resumeAudition();
                else if (call == previewStop)
                    p.stopAudition();
                else if (call == previewGain && std::isfinite (gain))
                    p.setAuditionGainDb (juce::jlimit (-100.0f, 24.0f, gain));
                break;
            }
            case kMessage:
            {
                const auto isWarning = in.readBool();
                const auto source = in.readInt() == (int) Processor::UiStatusMessage::Source::progress
                                        ? Processor::UiStatusMessage::Source::progress : Processor::UiStatusMessage::Source::generic;
                p.setUiStatusMessage (in.readString(), isWarning, source);
                break;
            }
            case kShared:
            {
                const auto mask = (juce::uint32) in.readInt();
                if (Shared shared; in.read (&shared, (int) sizeof (shared)) == (int) sizeof (shared))
                {
                    const auto before = Shared::of (p);
                    shared.applyTo (p, mask);
                    p.markUiSnapshotDirty(); // it has the selected sample
                    constexpr auto unimportant = 0xfu << 9 | 0xbu; // drags, the name of middle C, the view
                    pageEditedState = (before.differences (Shared::of (p)) & ~unimportant) != 0;
                }
                break;
            }
            case kDragPreview:
                p.shiftPreviewRequest = juce::jmax (-1, in.readInt());
                dragPreview = p.shiftPreviewRequest.load() >= 0;
                break;
            case kEndGesture:
                p.pendingEndGesture = true;
                break;
            case kPalette:
            {
                auto& next = palettes[(size_t) (currentPalette = 1 - currentPalette)];
                if (size < next.size() * 4)
                    break;
                for (auto& colour : next)
                    colour = juce::Colour ((juce::uint32) in.readInt());
                p.sliceManager.setSlicePalette (next.data());
                p.sliceManager.recolourFromPalette();
                p.markUiSnapshotDirty();
                break;
            }
            case kSeen:
                pageEditedState = p.changed.exchange (false);
                break;
            default:
                break;
        }
    }

    template <typename Value>
    static bool read (const void* data, size_t size, Value& value)
    {
        if (size != sizeof (value))
            return false;
        std::memcpy (static_cast<void*> (&value), data, size);
        return true;
    }

    /** One file of the browser at a time, with the path it has there. */
    void preview (ModuleProcessor& p, juce::MemoryInputStream& in)
    {
        const auto file = readPath (in, getPreviewFolder());
        if (file == juce::File())
            return;
        if (! in.isExhausted())
        {
            p.stopAudition();
            getPreviewFolder().deleteRecursively();
            file.getParentDirectory().createDirectory();
            file.replaceWithData (static_cast<const char*> (in.getData()) + in.getPosition(), (size_t) in.getNumBytesRemaining());
        }
        p.auditionFileAsync (file);
    }

    //==============================================================================
    void sendEngine (ModuleProcessor& p, const Sender& send)
    {
        juce::MemoryOutputStream out;
        const auto& snapshot = p.getUiSliceSnapshot();
        out.writeInt ((int) sizeof (snapshot));
        out.write (&snapshot, sizeof (snapshot));
        out.writeInt ((int) p.getPresetSaveVersion());
        const auto preset = p.getLastSavedPresetFile();
        out.writeString (preset != juce::File() ? preset.getRelativePathFrom (AppFiles::getSettingsDir()) : juce::String());

        const auto sample = p.sampleData.getSnapshot();
        out.writeDouble (sample != nullptr ? sample->decodedSampleRate : 0.0);
        out.writeInt (sample != nullptr ? (int) sample->sessionSamples.size() : 0);
        if (sample != nullptr)
            for (const auto& s : sample->sessionSamples)
            {
                out.writeInt (s.sampleId);
                out.writeString (s.filePath);
                out.writeInt (s.numFrames);
            }
        send (kEngine, out.getData(), out.getDataSize());
    }

    void sendStatus (ModuleProcessor& p, const Sender& send)
    {
        constexpr auto relaxed = std::memory_order_relaxed;
        const auto audition = p.pollAuditionStatus();
        Status s;
        std::memset (static_cast<void*> (&s), 0, sizeof (s));
        s.received = received;
        s.shared = Shared::of (p);
        s.sampleRate = p.getSampleRate();
        s.bpm = p.dawBpm.load (relaxed);
        s.lazyActive = p.lazyChop.isActive();
        s.lazyPlaying = p.lazyChop.isPlaying();
        s.lazyPosition = p.lazyChop.getChopPos();
        s.previewState = (int) audition.state;
        s.previewPosition = audition.position;
        s.boundaryActive = p.midiBoundaryPreviewActive.load();
        s.boundarySlice = p.midiBoundaryPreviewSliceIdx.load (relaxed);
        s.boundaryStart = p.midiBoundaryPreviewStart.load (relaxed);
        s.boundaryEnd = p.midiBoundaryPreviewEnd.load (relaxed);
        s.boundaryEdge = p.midiBoundaryPreviewEditedEdge.load (relaxed);
        for (size_t i = 0; i < s.positions.size(); ++i)
        {
            s.positions[i] = p.voicePool.voicePositions[i].load (relaxed);
            s.crossfades[i] = p.voicePool.xfadeSourcePositions[i].load (relaxed);
            s.slices[i] = p.voicePool.getVoice ((int) i).sliceIdx;
        }
        send (kStatus, &s, sizeof (s));
    }

    //==============================================================================
    void loadFromHost()
    {
        if (! host.exists())
            return;
        const auto stored = host.list();
        for (const auto& [path, entry] : files.list())
            if (stored.count (juce::String::fromUTF8 (path.c_str())) == 0)
                getSettingsFile (juce::String::fromUTF8 (path.c_str())).deleteFile(); // another instance has deleted it
        for (const auto& [path, size] : stored)
        {
            juce::MemoryBlock contents;
            const auto file = getSettingsFile (path);
            if (host.read (path, contents) && file.isAChildOf (AppFiles::getSettingsDir()) && file.getParentDirectory().createDirectory().wasOk())
                file.replaceWithData (contents.getData(), contents.getSize());
        }
    }

    void storeInHost (const juce::String& path)
    {
        juce::MemoryBlock contents;
        if (const auto file = getSettingsFile (path); file.existsAsFile() && file.loadFileAsData (contents))
            host.write (path, contents);
        else
            host.remove (path);
    }

    void keepSavedPreset (ModuleProcessor& p)
    {
        if (const auto version = p.getPresetSaveVersion(); version != storedPreset)
        {
            storedPreset = version;
            storeInHost (p.getLastSavedPresetFile().getRelativePathFrom (AppFiles::getSettingsDir()));
        }
    }

    static juce::File getSettingsFile (const juce::String& path) { return juce::File (AppFiles::getSettingsDir().getFullPathName() + "/" + path); }

    /** Undo steps and presets leave files behind. When they become too many, those the kit doesn't use go. */
    void tidyKit (ModuleProcessor& p)
    {
        const auto all = kit.list();
        juce::int64 bytes = 0;
        for (const auto& [path, entry] : all)
            bytes += entry.first;
        if (bytes <= maxKitBytes)
            return;
        const auto used = p.getStateSampleFilePaths();
        for (const auto& [path, entry] : all)
            if (const juce::File file (getKitFolder().getFullPathName() + "/" + juce::String::fromUTF8 (path.c_str()));
                fresh.count (juce::String::fromUTF8 (path.c_str())) == 0 && ! used.contains (file.getFullPathName()))
                file.deleteFile();
    }

    wclap_juce::FileSync files { AppFiles::getSettingsDir() }, kit { getKitFolder() };
    HostFolder host { "INTERSECT" };
    std::set<juce::String> fresh; // received for a load that hasn't come yet
    std::array<std::array<juce::Colour, 16>, 2> palettes {};
    int currentPalette = 0;
    juce::uint32 received = 0, sentVersion = 0, sentPreset = 0, storedPreset = 0, lastUpdate = 0;
    bool justOpened = false, filesSent = false, dragPreview = false;
};
} // namespace

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ModuleProcessor(); }

std::unique_ptr<wclap_juce::PageExtension> wclap_juce::createPageExtension() { return std::make_unique<Page>(); }

const wclap_juce::PluginInfo& wclap_juce::getPluginInfo()
{
    static const char* const features[] = { CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SAMPLER, CLAP_PLUGIN_FEATURE_STEREO, nullptr };

    static const PluginInfo info {
        "com.tucktuckg00se.intersect",
        "INTERSECT",
        "tucktuckg00se",
        "https://github.com/tucktuckg00se/INTERSECT",
        JucePlugin_VersionString,
        "Sampler that slices, with time stretching for every slice",
        features,
        "/ui/index.html",
        800,
        400
    };

    return info;
}
