/*
    INTERSECT's editor as ui.wasm.

    The original editor runs on PageProcessor, the original's processor without its audio: what the editor does to it goes to
    the module (sync.h), and what the module has published is put where the original's audio thread puts it. The kit's samples are
    decoded here once more, from the same files, for the waveforms, chopping and exports.

    The editor is created once the module has sent the files and its state.

    The exports at the end are called from webclap-ui.js.
*/

#include <emscripten.h>

#include <wclap_juce/editor.h>
#include <juce_cryptography/juce_cryptography.h>
#include <wclap_juce/editor_bridge.h>

#include "BinaryData.h"
#include "PluginEditor.h"
#include "Themes.h"
#include "sync.h"

EM_JS (void, wclap_js_send, (const void* data, int size), {
    const host = Module["webclapHost"];
    if (host && host.send) host.send (HEAPU8.slice (data, data + size));
});

namespace
{
using namespace intersect_sync;

//==============================================================================
class PageProcessor final : public IntersectProcessor
{
public:
    std::function<void (juce::uint8 type, const void* data, size_t size)> sendFrame;

    //==============================================================================
    void pushCommand (Command command) override
    {
        sendShared();
        send (kCommand, &command, sizeof (command));
    }

    bool enqueueUiUndoSnapshot() override
    {
        sendShared();
        send (kUndoStep, nullptr, 0);
        return true;
    }

    void loadFilesAsync (const std::vector<juce::File>& paths, bool append, bool importSlices) override
    {
        sendShared();
        juce::MemoryOutputStream out;
        out.writeBool (append);
        out.writeBool (importSlices);
        const auto kept = putInKit (paths);
        out.writeInt ((int) kept.size());
        for (const auto& file : kept)
            writePath (out, file, getKitFolder());
        send (kLoad, out);
    }

    void relinkSessionSamplesAsync (const std::vector<std::pair<int, juce::File>>& relinks) override
    {
        juce::MemoryOutputStream out;
        for (const auto& [id, file] : relinks)
            if (const auto kept = putInKit ({ file }); ! kept.empty())
            {
                out.writeInt (id);
                writePath (out, kept.front(), getKitFolder());
            }
        send (kRelink, out);
    }

    void reorderSessionSampleAsync (int id, int index) override { sendInts (kReorder, { id, index }); }
    void duplicateSessionSampleAsync (int id) override { sendInts (kDuplicate, { id }); }
    void deleteSessionSamplesAsync (const std::vector<int>& ids) override { sendInts (kDelete, ids); }

    void loadPresetAsync (const juce::File& preset) override { sendPreset (kLoadPreset, preset); }
    void savePresetAsync (const juce::File& preset, bool) override { sendPreset (kSavePreset, preset); }

    void setUiStatusMessage (const juce::String& text, bool isWarning, UiStatusMessage::Source source) override
    {
        juce::MemoryOutputStream out;
        out.writeBool (isWarning);
        out.writeInt ((int) source);
        out.writeString (text);
        send (kMessage, out);
    }

    void sessionChanged() override {} // the module's business

    // The module saves and restores the session. The file system of the page holds what it needs of it
    void getStateInformation (juce::MemoryBlock& block) override { block.reset(); }
    void setStateInformation (const void*, int) override {}

    //==============================================================================
    void auditionFileAsync (const juce::File& file) override
    {
        auditionFile = file;
        juce::MemoryOutputStream out;
        // Samples has its own place in the module, so that a preset's or another folder's file doesn't pass for this one
        out.writeString (file.getFullPathName().trimCharactersAtStart ("/"));
        if (clip == nullptr || clip->file != file)
        {
            const auto rate = currentSampleRate > 0.0 ? currentSampleRate : 44100.0;
            clip = AuditionClip::decode (file, rate, kMaxAuditionSeconds, [] { return false; });
            juce::MemoryBlock contents;
            file.loadFileAsData (contents);
            out.write (contents.getData(), contents.getSize());
        }
        send (kPreviewFile, out);
    }

    void pauseAudition() override { sendPreview (previewPause); }
    void resumeAudition() override { sendPreview (previewResume); }
    void stopAudition() override { sendPreview (previewStop); }
    void setAuditionGainDb (float db) override { sendPreview (previewGain, db); }

    AuditionStatus pollAuditionStatus() override
    {
        AuditionStatus result;
        result.file = auditionFile;
        result.clip = clip;
        result.state = clip == nullptr && auditionFile != juce::File() ? AuditionStatus::State::failed : (AuditionStatus::State) status.previewState;
        result.position = status.previewPosition;
        return result;
    }

    //==============================================================================
    /** Once per frame: what the editor sets without a call. */
    void sendEdits()
    {
        sendShared();
        if (const auto position = shiftPreviewRequest.exchange (-2); position != -2)
            sendInts (kDragPreview, { position });
        if (pendingEndGesture.exchange (false))
            send (kEndGesture, nullptr, 0);

        const auto& palette = getTheme().slicePalette;
        juce::MemoryOutputStream out;
        for (size_t i = 0; i < 16; ++i)
            out.writeInt ((int) palette[i].getARGB());
        if (out.getMemoryBlock() != sentPalette)
        {
            sentPalette = out.getMemoryBlock();
            send (kPalette, out);
        }
    }

    void send (juce::uint8 type, const void* data, size_t size)
    {
        ++sent;
        sendFrame (type, data, size);
    }

    //==============================================================================
    void takeStatus (const Status& next)
    {
        constexpr auto relaxed = std::memory_order_relaxed;
        status = next;
        if (next.received == sent)
        {
            // It has everything from here: what differs is its doing. What the user has set since then waits for sendShared()
            const auto mine = Shared::of (*this);
            next.shared.applyTo (*this, ~mine.differences (known));
            const auto now = Shared::of (*this);
            auto words = known.words();
            for (size_t i = 0; i < words.size(); ++i)
                if (mine.words()[i] == words[i])
                    words[i] = now.words()[i];
            known = std::bit_cast<Shared> (words);
        }

        if (next.sampleRate > 0.0 && ! juce::exactlyEqual (next.sampleRate, currentSampleRate))
        {
            currentSampleRate = next.sampleRate;
            setRateAndBufferSizeDetails (next.sampleRate, 512);
        }
        dawBpm.store (next.bpm, relaxed);
        lazyChop.showState (next.lazyActive != 0, next.lazyPlaying != 0, next.lazyPosition);
        midiBoundaryPreviewSliceIdx.store (next.boundarySlice, relaxed);
        midiBoundaryPreviewStart.store (next.boundaryStart, relaxed);
        midiBoundaryPreviewEnd.store (next.boundaryEnd, relaxed);
        midiBoundaryPreviewEditedEdge.store (next.boundaryEdge, relaxed);
        midiBoundaryPreviewActive.store (next.boundaryActive != 0);
        for (size_t i = 0; i < next.positions.size(); ++i)
        {
            voicePool.voicePositions[i].store (next.positions[i], relaxed);
            voicePool.xfadeSourcePositions[i].store (next.crossfades[i], relaxed);
            voicePool.getVoice ((int) i).sliceIdx = next.slices[i];
        }
    }

    void takeEngine (const void* data, size_t size, bool isFirst)
    {
        juce::MemoryInputStream in (data, size, false);
        const auto next = std::make_unique<Snapshot>();
        if (in.readInt() != (int) sizeof (Snapshot) || in.read (static_cast<void*> (next.get()), (int) sizeof (Snapshot)) != (int) sizeof (Snapshot))
            return;

        const auto version = (juce::uint32) in.readInt();
        const auto preset = readPath (in, AppFiles::getSettingsDir());
        if (preset != juce::File())
            lastSavedPresetFile = preset;
        if (! isFirst || preset == juce::File())
            presetSaveVersion = version;
        savedBefore = version;

        const auto rate = in.readDouble();
        std::vector<Entry> kit;
        for (auto left = in.readInt(); left > 0 && ! in.isExhausted(); --left)
        {
            Entry entry;
            entry.id = in.readInt();
            entry.path = in.readString();
            entry.numFrames = in.readInt();
            kit.push_back (entry);
        }
        showSamples (kit, rate);

        // What publishUiSliceSnapshot does, and what the editor reads from the engine itself
        sliceManager.setNumSlices (next->numSlices);
        for (int i = 0; i < SliceManager::kMaxSlices; ++i)
            sliceManager.getSlice (i) = next->slices[(size_t) i];
        sliceManager.selectedSlice = next->selectedSlice;
        sliceManager.rootNote = next->rootNote;

        const auto index = 1 - uiSliceSnapshotIndex.load();
        uiSliceSnapshots[(size_t) index] = *next;
        uiSliceSnapshotIndex = index;
        ++uiSnapshotVersion;
        send (kSeen, nullptr, 0);
    }

private:
    struct Entry
    {
        int id = 0;
        juce::String path;
        int numFrames = 0;
        bool operator== (const Entry&) const = default;
    };

    void showSamples (const std::vector<Entry>& kit, double rate)
    {
        if (kit == shownKit && juce::exactlyEqual (rate, shownRate))
            return;

        const auto current = sampleData.getSnapshot();
        if (kit.empty())
        {
            sampleData.clear().reset();
        }
        else if (auto shorter = current != nullptr && juce::exactlyEqual (rate, shownRate) ? withoutRemoved (*current, kit) : nullptr)
        {
            sampleData.applyDecodedSample (std::move (shorter)).reset();
        }
        else
        {
            std::vector<juce::File> paths;
            std::vector<int> ids;
            for (const auto& entry : kit)
            {
                paths.push_back (juce::File::createFileWithoutCheckingPath (entry.path));
                ids.push_back (entry.id);
            }
            sampleData.applyDecodedSample (SampleData::decodeFromFiles (paths, rate, &ids)).reset();
        }
        shownKit = kit;
        shownRate = rate;
        updateSampleMissingState();
    }

    /** Removing or reordering samples needs no decoding. */
    static std::unique_ptr<SampleData::DecodedSample> withoutRemoved (const SampleData::DecodedSample& current, const std::vector<Entry>& kit)
    {
        std::vector<SampleData::SessionSample> samples;
        for (const auto& entry : kit)
        {
            const auto found = std::find_if (current.sessionSamples.begin(), current.sessionSamples.end(), [&] (const auto& s)
            {
                return s.sampleId == entry.id && s.filePath == entry.path && s.numFrames == entry.numFrames;
            });
            if (found == current.sessionSamples.end())
                return nullptr;
            samples.push_back (*found);
        }
        return SampleData::rebuildWithSessionSamples (current, samples);
    }

    //==============================================================================
    void sendShared()
    {
        const auto mine = Shared::of (*this);
        const auto mask = mine.differences (known);
        if (mask == 0)
            return;
        known = mine;
        juce::MemoryOutputStream out;
        out.writeInt ((int) mask);
        out.write (&mine, sizeof (mine));
        send (kShared, out);
    }

    void send (juce::uint8 type, const juce::MemoryOutputStream& out) { send (type, out.getData(), out.getDataSize()); }

    void sendInts (juce::uint8 type, const std::vector<int>& values)
    {
        sendShared();
        juce::MemoryOutputStream out;
        for (const auto value : values)
            out.writeInt (value);
        send (type, out);
    }

    void sendPreset (juce::uint8 type, const juce::File& preset)
    {
        sendShared();
        if (sendFiles)
            sendFiles();
        juce::MemoryOutputStream out;
        writePath (out, preset, AppFiles::getSettingsDir());
        send (type, out);
    }

    void sendPreview (PreviewCall call, float gain = 0.0f)
    {
        juce::MemoryOutputStream out;
        out.writeInt (call);
        out.writeFloat (gain);
        send (kPreview, out);
    }

    /** Copies the files into the kit's folder and sends them. */
    std::vector<juce::File> putInKit (const std::vector<juce::File>& paths)
    {
        std::vector<juce::File> kept;
        for (const auto& file : paths)
        {
            juce::MemoryBlock contents;
            if (file.isAChildOf (getKitFolder()))
            {
                kept.push_back (file);
            }
            else if (file.loadFileAsData (contents))
            {
                const juce::File target (getKitFolder().getFullPathName() + "/" + juce::MD5 (contents).toHexString() + "/" + file.getFileName());
                if (target.existsAsFile() || (target.getParentDirectory().createDirectory().wasOk() && target.replaceWithData (contents.getData(), contents.getSize())))
                    kept.push_back (target);
            }
        }
        kitFiles.sendChanges ([this] (const auto& frame) { send (kKitFile, frame.data(), frame.size()); }, std::numeric_limits<size_t>::max());
        return kept;
    }

public:
    std::function<void()> sendFiles; // the settings folder's
    wclap_juce::FileSync kitFiles { getKitFolder() };

private:
    juce::uint32 sent = 0, savedBefore = 0;
    Shared known = Shared::of (*this);
    Status status;
    std::shared_ptr<const AuditionClip> clip;
    juce::MemoryBlock sentPalette;
    std::vector<Entry> shownKit;
    double shownRate = 0.0;
};

//==============================================================================
/** The original zooms with a transform, which a window of the desktop can't have. */
struct Window final : juce::Component
{
    explicit Window (juce::AudioProcessorEditor* e) : editor (e)
    {
        addAndMakeVisible (*editor);
        childBoundsChanged (editor.get());
    }

    void childBoundsChanged (juce::Component*) override
    {
        const auto bounds = getLocalArea (editor.get(), editor->getLocalBounds());
        editor->setTopLeftPosition (0, 0);
        setSize (bounds.getWidth(), bounds.getHeight());
    }

    std::unique_ptr<juce::AudioProcessorEditor> editor;
};

struct App
{
    std::unique_ptr<juce::ScopedJuceInitialiser_GUI> juce;
    std::unique_ptr<PageProcessor> processor;
    std::unique_ptr<juce::webclap::ProcessorBridge> bridge;
    std::unique_ptr<Window> editor;

    wclap_juce::FileSync files { AppFiles::getSettingsDir() };

    bool filesReceived = false, engineReceived = false;
    int lastWidth = 0, lastHeight = 0;
    double pixelRatio = 1.0, startTime = -1.0;
};

App* app = nullptr;

void sendToHost (const void* data, size_t size) { wclap_js_send (data, (int) size); }

void sendFiles()
{
    app->files.sendChanges ([] (const auto& frame) { app->processor->send (kFile, frame.data(), frame.size()); }, 64 << 20);
}

/** The original's, but for two whose colours are another program's. They are there without the user, so the module needn't keep them. */
void writeThemes()
{
    const auto folder = AppFiles::getSettingsDir().getChildFile ("themes");
    folder.createDirectory();
    for (int i = 0; i < Themes::namedResourceListSize; ++i)
    {
        int size = 0;
        const auto* data = Themes::getNamedResource (Themes::namedResourceList[i], size);
        folder.getChildFile (Themes::originalFilenames[i]).replaceWithData (data, (size_t) size);
    }
    folder.getChildFile ("dark.intersectstyle").replaceWithText (ThemeData::darkTheme().toThemeFile());
    folder.getChildFile ("light.intersectstyle").replaceWithText (ThemeData::lightTheme().toThemeFile());
    app->files.setShipped();
}

void createEditor()
{
    app->editor = std::make_unique<Window> (app->processor->createEditorIfNeeded());
    app->editor->setTopLeftPosition (0, 0);
    app->lastWidth = app->editor->getWidth();
    app->lastHeight = app->editor->getHeight();
    juce::webclap::setDesktop (app->lastWidth, app->lastHeight, app->pixelRatio);

    app->editor->addToDesktop (0);
    app->editor->setVisible (true);
    app->bridge->sendResize (app->lastWidth, app->lastHeight);
}

void followSize()
{
    const auto width = app->editor->getWidth(), height = app->editor->getHeight();

    if (width == app->lastWidth && height == app->lastHeight)
        return;

    app->lastWidth = width;
    app->lastHeight = height;
    app->bridge->sendResize (width, height);
}

void receiveFrame (juce::uint8 type, const juce::uint8* payload, size_t size)
{
    auto& p = *app->processor;

    if (type == kFile)
    {
        app->files.receive (payload, size);
    }
    else if (type == kKitFile)
    {
        p.kitFiles.receive (payload, size);
    }
    else if (type == kReady)
    {
        // The settings may come late, when the host starts the module
        if (! std::exchange (app->filesReceived, true) && app->editor != nullptr)
        {
            p.editorBeingDeleted (app->editor->editor.get()); // as a plugin wrapper does
            app->editor.reset();
            createEditor();
        }
    }
    else if (type == kEngine)
    {
        p.takeEngine (payload, size, ! std::exchange (app->engineReceived, true));
    }
    else if (type == kStatus && size == sizeof (Status))
    {
        Status status;
        std::memcpy (static_cast<void*> (&status), payload, size);
        p.takeStatus (status);
    }
}
} // namespace

extern "C"
{
EMSCRIPTEN_KEEPALIVE void wclap_ui_set_screen (int width, int height)
{
    juce::webclap::setScreenSize (width, height);
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_init (double pixelRatio)
{
    if (app != nullptr)
        return 1;

    app = new App();
    app->pixelRatio = pixelRatio;

    juce::webclap::registerFont (BinaryData::Inter_24ptRegular_ttf, (size_t) BinaryData::Inter_24ptRegular_ttfSize, true);
    juce::webclap::registerFont (BinaryData::Inter_24ptBold_ttf, (size_t) BinaryData::Inter_24ptBold_ttfSize);
    juce::webclap::setDesktop (16, 16, pixelRatio);

    app->juce = std::make_unique<juce::ScopedJuceInitialiser_GUI>();
    writeThemes();
    app->processor = std::make_unique<PageProcessor>();
    app->bridge = std::make_unique<juce::webclap::ProcessorBridge> (*app->processor, sendToHost);
    app->processor->sendFrame = [] (juce::uint8 type, const void* data, size_t size) { app->bridge->sendPluginFrame (type, data, size); };
    app->processor->sendFiles = sendFiles;
    app->bridge->sendStateChange = [] { return true; }; // frames of our own carry everything but the parameters
    app->bridge->onPluginFrame = receiveFrame;
    app->bridge->sendHello();
    return 1;
}

/** Returns the number of dirty rectangles to copy to the canvas. */
EMSCRIPTEN_KEEPALIVE int wclap_ui_frame (double timeMs)
{
    if (app == nullptr)
        return 0;

    if (app->startTime < 0)
        app->startTime = timeMs;

    // Without an answer from the module after a second, it shows an empty kit
    if (app->editor == nullptr && (app->engineReceived || timeMs - app->startTime > 1000.0))
        createEditor();

    const auto changed = juce::webclap::tick (timeMs);

    if (app->editor != nullptr)
    {
        followSize();
        app->processor->sendEdits();
        sendFiles();
    }

    app->bridge->flush();

    return changed ? (int) juce::webclap::getDirtyRects().size() : 0;
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_set_desktop (int width, int height, double pixelRatio)
{
    if (app != nullptr)
        app->pixelRatio = pixelRatio;

    juce::webclap::setDesktop (width, height, pixelRatio);
}

EMSCRIPTEN_KEEPALIVE const uint8_t* wclap_ui_framebuffer() { return juce::webclap::getFramebuffer(); }
EMSCRIPTEN_KEEPALIVE int wclap_ui_framebuffer_width()      { return juce::webclap::getFramebufferWidth(); }
EMSCRIPTEN_KEEPALIVE int wclap_ui_framebuffer_height()     { return juce::webclap::getFramebufferHeight(); }

/** x, y, width, height per rectangle, physical pixels. */
EMSCRIPTEN_KEEPALIVE const int* wclap_ui_dirty_rects()
{
    return reinterpret_cast<const int*> (juce::webclap::getDirtyRects().data());
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_mouse (int type, float x, float y, int buttons, int modifiers)
{
    juce::webclap::mouse ((juce::webclap::MouseEventType) type, x, y, buttons, modifiers);
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_wheel (float x, float y, float deltaX, float deltaY, int isSmooth, int modifiers)
{
    return juce::webclap::wheel (x, y, deltaX, deltaY, isSmooth != 0, modifiers) ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_key (int isDown, int keyCode, int textCharacter, int modifiers)
{
    return juce::webclap::key (isDown != 0, keyCode, (juce::juce_wchar) textCharacter, modifiers) ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_focus (int hasFocus) { juce::webclap::focus (hasFocus != 0); }

EMSCRIPTEN_KEEPALIVE void wclap_ui_clipboard (const char* utf8)
{
    juce::webclap::setClipboardText (juce::String::fromUTF8 (utf8));
}

/** A protocol frame from the DSP side (relayed by the host). */
EMSCRIPTEN_KEEPALIVE void wclap_ui_receive (const uint8_t* data, int size)
{
    if (app != nullptr)
        app->bridge->receive (data, (size_t) size);
}

/** Parameter list as JSON, for test hosts that have no DSP module to ask. Not part of the protocol. */
EMSCRIPTEN_KEEPALIVE const char* wclap_ui_describe()
{
    static std::string json;

    if (app == nullptr)
        return "[]";

    juce::Array<juce::var> list;

    for (auto* parameter : app->processor->getParameters())
    {
        auto* object = new juce::DynamicObject();
        object->setProperty ("id", (juce::int64) juce::webclap::ProcessorBridge::clapIdFor (*parameter));
        object->setProperty ("name", parameter->getName (64));
        object->setProperty ("value", parameter->getValue());
        object->setProperty ("text", parameter->getCurrentValueAsText());
        list.add (juce::var (object));
    }

    json = juce::JSON::toString (juce::var (list), true).toStdString();
    return json.c_str();
}

/** Display text for a normalised value, for the same test hosts. */
EMSCRIPTEN_KEEPALIVE const char* wclap_ui_value_text (uint32_t clapId, double value)
{
    static std::string text;

    if (app == nullptr)
        return "";

    if (auto* parameter = app->bridge->findParameter (clapId))
        text = parameter->getText ((float) value, 32).toStdString();
    else
        text.clear();

    return text.c_str();
}
}
