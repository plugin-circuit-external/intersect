/*
    What this build doesn't have, behind the original's headers: stem separation (ONNX Runtime and downloaded models), Import from
    URL (yt-dlp and ffmpeg as processes) and REX2 files (VelociLoops). Nothing here starts a thread or a process or contacts a
    server. The editor doesn't offer any of it (INTERSECT_WEBCLAP in the original's sources).
*/

#include "HttpFetch.h"
#include "audio/OrtBundleDownloadJob.h"
#include "audio/Rex2Import.h"
#include "audio/StemModelDownloadJob.h"
#include "audio/StemSeparationJob.h"
#include "urlimport/UrlImportJob.h"

juce::String fetchText (const juce::URL&, juce::Thread&, const juce::String&, int) { return {}; }

bool Rex2Import::decodeFile (const juce::File&, double, DecodedLoop&) { return false; }
bool Rex2Import::readInfo (const juce::File&, FileInfo&) { return false; }

//==============================================================================
juce::String getStemGpuAvailabilityError() { return "Stem separation isn't part of this build"; }

StemManifestRefreshJob::StemManifestRefreshJob() : juce::Thread ("stem manifest") {}
StemManifestRefreshJob::~StemManifestRefreshJob() = default;
bool StemManifestRefreshJob::start (juce::File) { return false; }
void StemManifestRefreshJob::run() {}

StemModelDownloadJob::StemModelDownloadJob() : juce::Thread ("stem models") {}
StemModelDownloadJob::~StemModelDownloadJob() = default;
bool StemModelDownloadJob::start (juce::File, std::vector<StemModelId>) { return false; }
void StemModelDownloadJob::cancel() {}
void StemModelDownloadJob::run() {}
juce::String StemModelDownloadJob::getStatusText() const { return {}; }
StemModelId StemModelDownloadJob::getCurrentModelId() const { return {}; }
juce::String StemModelDownloadJob::consumeResultMessage() { return {}; }

OrtBundleDownloadJob::OrtBundleDownloadJob() : juce::Thread ("onnx runtime") {}
OrtBundleDownloadJob::~OrtBundleDownloadJob() = default;
bool OrtBundleDownloadJob::start (juce::File, OrtBundleId, juce::String) { return false; }
void OrtBundleDownloadJob::cancel() {}
void OrtBundleDownloadJob::run() {}
juce::String OrtBundleDownloadJob::getStatusText() const { return {}; }
juce::String OrtBundleDownloadJob::consumeResultMessage() { return {}; }

StemSeparationJob::StemSeparationJob() : juce::Thread ("stem separation") {}
StemSeparationJob::~StemSeparationJob() = default;
bool StemSeparationJob::start (const juce::AudioBuffer<float>&, double, int, const juce::String&, const StemModelCatalogEntry&,
                               const StemSelection&, StemExportMode, StemComputeDevice, const juce::File&, const juce::File&)
{
    return false;
}
StemJobResult StemSeparationJob::consumeResult() { return {}; }
void StemSeparationJob::cancel() {}
void StemSeparationJob::run() {}

//==============================================================================
namespace UrlImport
{
ToolInstall::ToolInstall (juce::File rootFolder) : root (std::move (rootFolder)) {}
juce::File ToolInstall::getDefaultRoot() { return {}; }

UrlImportJob::UrlImportJob (juce::File toolsRoot) : juce::Thread ("url import"), install (std::move (toolsRoot)) {}
UrlImportJob::~UrlImportJob() = default;
bool UrlImportJob::startImport (ImportRequest) { return false; }
bool UrlImportJob::startPlace (juce::File, juce::File, juce::File, juce::String) { return false; }
bool UrlImportJob::startUpdate (Channel) { return false; }
bool UrlImportJob::startRemove() { return false; }
void UrlImportJob::cancel() {}
void UrlImportJob::run() {}
std::optional<JobResult> UrlImportJob::consumeResult() { return {}; }
} // namespace UrlImport

//==============================================================================
#if ! INTERSECT_HEADLESS
#include "ui/UrlImportPanel.h"
#include "ui/stems/StemView.h"

class StemView::ModelList final : public juce::Component {};
class StemView::StemChecklist final : public juce::Component {};

StemView::StemView (IntersectProcessor& p) : processor (p) {}
StemView::~StemView() = default;
void StemView::openForSample (int) {}
void StemView::refreshThemeColours() {}
juce::String StemView::getLastModelId() const { return {}; }
juce::StringArray StemView::getRememberedSelections() const { return {}; }
void StemView::setRememberedSelections (const juce::StringArray&) {}
void StemView::paint (juce::Graphics&) {}
void StemView::resized() {}
bool StemView::keyPressed (const juce::KeyPress&) { return false; }
void StemView::mouseDown (const juce::MouseEvent&) {}
void StemView::visibilityChanged() {}
void StemView::timerCallback() {}

UrlImportPanel::UrlImportPanel (IntersectProcessor& p) : processor (p) {}
UrlImportPanel::~UrlImportPanel() = default;
void UrlImportPanel::open (const juce::String&) {}
void UrlImportPanel::startWithUrl (const juce::String&) {}
void UrlImportPanel::close() {}
void UrlImportPanel::tick() {}
int UrlImportPanel::getPreferredHeight() const { return 0; }
void UrlImportPanel::paint (juce::Graphics&) {}
void UrlImportPanel::resized() {}
bool UrlImportPanel::keyPressed (const juce::KeyPress&) { return false; }
void UrlImportPanel::refreshThemeColours() {}
#endif
