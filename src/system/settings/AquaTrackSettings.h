#pragma once
#include <cstddef>
#include <string>
#include <vector>
namespace aquatrack::system::settings {
struct VideoSettings {
  int decodeThreads = 2;
  int frameBufferSize = 8;
  bool hardwareDecode = true;
  // Review's picture while playing: "full", "half" or "quarter" size.
  std::string playbackResolution = "full";
};
struct DetectionSettings {
  std::string modelId;
  double confidenceThreshold = 0.35;
  double nmsThreshold = 0.70;
  int inputSize = 960;
};
struct TrackingSettings {
  double matchIou = 0.30;
  int minimumHits = 3;
  // How long a lost fish keeps its ID: 3 s at 30 fps, long enough to
  // cover a pass behind weed (1 s let most such fish come back renamed).
  int maximumMissedFrames = 90;
  // Briefer tracks are left out of the results: most are weed and flicker,
  // and each would count as a fish. 0 keeps them all.
  double shortestTrackSeconds = 1.0;
};
struct PipelineSettings {
  int heavyJobLimit = 2;
  bool processVisibleFirst = true;
};
struct StorageSettings {
  std::string defaultProjectDirectory;
  // What adding media to a project does: "ask" each time, "copy" it into
  // the project's media folder, or "link" to it where it is.
  std::string mediaImport = "ask";
  // Most recent first. Capped so the settings file cannot grow without bound.
  std::vector<std::string> recentProjects;
};
inline constexpr std::size_t MaxRecentProjects = 10;
struct ExportSettings {
  bool includeConfidence = true;
  bool includeUnverified = true;
};
// How "Detect & track" runs. An empty interpreter means auto-detect (the
// checkout's .venv, then python on PATH).
struct AnalysisSettings {
  std::string pythonExecutable;
  // "botsort" (BoT-SORT with camera motion compensation), "bytetrack" or
  // "iou". BoT-SORT keeps IDs through camera pans; see aquatrack/analyze.py.
  std::string tracker = "botsort";
};
struct AppearanceSettings {
  std::string theme = "dark";
  double interfaceScale = 1.0;
};
// Who is working: put on verified boxes, the project history and reports.
struct ReviewerSettings {
  std::string name;          // empty: the Windows account name
  std::string organisation;  // heads the PDF report; may be empty
};
// Window layout the user chose by dragging, restored next session.
struct LayoutSettings {
  // The Review page's panels under the picture, in pixels; 0 = collapsed.
  int reviewActivityHeight = 200;
  int reviewLogHeight = 200;
  // Review sections folded to their header ("sequence", "summary",
  // "display", "activity", "log").
  std::vector<std::string> foldedSections;
  // Side panel sections as the reviewer arranged them.
  std::vector<std::string> sectionOrder;
};
inline constexpr int MaxReviewPanelHeight = 4000;
struct AquaTrackSettings {
  VideoSettings video;
  DetectionSettings detection;
  TrackingSettings tracking;
  PipelineSettings pipeline;
  StorageSettings storage;
  ExportSettings exportSettings;
  AnalysisSettings analysis;
  AppearanceSettings appearance;
  ReviewerSettings reviewer;
  LayoutSettings layout;
};
[[nodiscard]] bool isValid(const AquaTrackSettings &,
                           std::string *reason = nullptr);
} // namespace aquatrack::system::settings
