enable_testing()
add_executable(aquatrack-tracker-tests tests/unit/native/TrackerTests.cpp tests/unit/native/TestSupport.h)
target_link_libraries(aquatrack-tracker-tests PRIVATE aquatrack-domain)
add_test(NAME AquaTrackTracker COMMAND aquatrack-tracker-tests)

add_executable(aquatrack-frame-analysis-tests
    tests/unit/native/FrameAnalysisPipelineTests.cpp
    tests/unit/native/TestSupport.h
)
target_include_directories(aquatrack-frame-analysis-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-frame-analysis-tests PRIVATE aquatrack-pipeline)
add_test(NAME AquaTrackFrameAnalysis COMMAND aquatrack-frame-analysis-tests)

add_executable(aquatrack-data-tests tests/unit/native/BrackishMotSequenceTests.cpp tests/unit/native/TestSupport.h)
target_link_libraries(aquatrack-data-tests PRIVATE aquatrack-data)
add_test(NAME AquaTrackData COMMAND aquatrack-data-tests)

add_executable(aquatrack-dataset-catalog-tests
    tests/unit/native/DatasetCatalogTests.cpp
    tests/unit/native/TestSupport.h
)
target_include_directories(aquatrack-dataset-catalog-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-dataset-catalog-tests PRIVATE aquatrack-data)
add_test(NAME AquaTrackDatasetCatalog COMMAND aquatrack-dataset-catalog-tests)

add_executable(aquatrack-observation-repository-tests
    tests/unit/native/JsonObservationRepositoryTests.cpp
    tests/unit/native/TestSupport.h
)
target_include_directories(aquatrack-observation-repository-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-observation-repository-tests PRIVATE aquatrack-data)
add_test(NAME AquaTrackObservationRepository COMMAND aquatrack-observation-repository-tests)

add_executable(aquatrack-scientific-types-tests
    tests/unit/native/ScientificTypesTests.cpp tests/unit/native/TestSupport.h)
target_link_libraries(aquatrack-scientific-types-tests PRIVATE aquatrack-domain)
add_test(NAME AquaTrackScientificTypes COMMAND aquatrack-scientific-types-tests)

add_executable(aquatrack-annotation-session-tests
    tests/unit/native/AnnotationSessionTests.cpp
    tests/unit/native/TestSupport.h
)
target_include_directories(aquatrack-annotation-session-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-annotation-session-tests PRIVATE aquatrack-domain)
add_test(NAME AquaTrackAnnotationSession COMMAND aquatrack-annotation-session-tests)

add_executable(aquatrack-annotation-controller-tests
    tests/unit/native/AnnotationControllerTests.cpp
    tests/unit/native/TestSupport.h
)
target_include_directories(aquatrack-annotation-controller-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-annotation-controller-tests PRIVATE aquatrack-application)
add_test(NAME AquaTrackAnnotationController COMMAND aquatrack-annotation-controller-tests)

add_executable(aquatrack-project-store-tests
    tests/unit/native/ProjectFileStoreTests.cpp tests/unit/native/TestSupport.h)
target_link_libraries(aquatrack-project-store-tests PRIVATE aquatrack-data)
add_test(NAME AquaTrackProjectStore COMMAND aquatrack-project-store-tests)

add_executable(aquatrack-media-importer-tests
    tests/unit/native/MediaImporterTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-media-importer-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-media-importer-tests PRIVATE aquatrack-application)
add_test(NAME AquaTrackMediaImporter COMMAND aquatrack-media-importer-tests)

add_executable(aquatrack-media-pipeline-tests
    tests/unit/native/MediaPipelineTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-media-pipeline-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-media-pipeline-tests PRIVATE aquatrack-application)
add_test(NAME AquaTrackMediaPipeline COMMAND aquatrack-media-pipeline-tests)

add_executable(aquatrack-project-controller-tests
    tests/unit/native/ProjectControllerTests.cpp tests/unit/native/TestSupport.h)
target_link_libraries(aquatrack-project-controller-tests PRIVATE aquatrack-application)
add_test(NAME AquaTrackProjectController COMMAND aquatrack-project-controller-tests)

add_executable(aquatrack-analytics-tests
    tests/unit/native/SurveyAnalyticsTests.cpp tests/unit/native/TestSupport.h)
target_link_libraries(aquatrack-analytics-tests PRIVATE aquatrack-analytics)
add_test(NAME AquaTrackAnalytics COMMAND aquatrack-analytics-tests)

add_executable(aquatrack-export-tests tests/unit/native/ObservationExportTests.cpp tests/unit/native/TestSupport.h)
target_link_libraries(aquatrack-export-tests PRIVATE aquatrack-export)
add_test(NAME AquaTrackExport COMMAND aquatrack-export-tests)

add_executable(aquatrack-export-controller-tests
    tests/unit/native/ExportControllerTests.cpp
    tests/unit/native/TestSupport.h
)
target_include_directories(aquatrack-export-controller-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-export-controller-tests PRIVATE aquatrack-application)
add_test(NAME AquaTrackExportController COMMAND aquatrack-export-controller-tests)

add_executable(aquatrack-model-registry-tests tests/unit/native/ModelRegistryTests.cpp tests/unit/native/TestSupport.h)
target_link_libraries(aquatrack-model-registry-tests PRIVATE aquatrack-data)
add_test(NAME AquaTrackModelRegistry COMMAND aquatrack-model-registry-tests)

add_executable(aquatrack-settings-store-tests tests/unit/native/SettingsStoreTests.cpp tests/unit/native/TestSupport.h)
target_link_libraries(aquatrack-settings-store-tests PRIVATE aquatrack-data aquatrack-system)
add_test(NAME AquaTrackSettingsStore COMMAND aquatrack-settings-store-tests)

add_executable(aquatrack-pipeline-manager-tests tests/unit/native/PipelineManagerTests.cpp tests/unit/native/TestSupport.h)
target_link_libraries(aquatrack-pipeline-manager-tests PRIVATE aquatrack-system)
add_test(NAME AquaTrackPipelineManager COMMAND aquatrack-pipeline-manager-tests)

add_executable(aquatrack-structured-logger-tests
    tests/unit/native/StructuredLoggerTests.cpp
    tests/unit/native/TestSupport.h
)
target_include_directories(aquatrack-structured-logger-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-structured-logger-tests PRIVATE aquatrack-system)
add_test(NAME AquaTrackStructuredLogger COMMAND aquatrack-structured-logger-tests)

add_executable(aquatrack-ui-smoke-tests tests/ui/MainWindowSmokeTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-ui-smoke-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-ui-smoke-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackUiSmoke COMMAND aquatrack-ui-smoke-tests)

add_executable(aquatrack-ui-wiring-tests tests/ui/MainWindowWiringTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-ui-wiring-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-ui-wiring-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackUiWiring COMMAND aquatrack-ui-wiring-tests)

add_executable(aquatrack-workspace-tools-tests tests/ui/WorkspaceToolsTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-workspace-tools-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-workspace-tools-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackWorkspaceTools COMMAND aquatrack-workspace-tools-tests)

add_executable(aquatrack-project-flow-tests tests/ui/ProjectFlowTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-project-flow-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-project-flow-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackProjectFlow COMMAND aquatrack-project-flow-tests)

add_executable(aquatrack-dashboard-progress-tests tests/ui/DashboardProgressTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-dashboard-progress-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-dashboard-progress-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackDashboardProgress COMMAND aquatrack-dashboard-progress-tests)

add_executable(aquatrack-datasets-page-tests tests/ui/DatasetsPageTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-datasets-page-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-datasets-page-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackDatasetsPage COMMAND aquatrack-datasets-page-tests)

add_executable(aquatrack-glyph-tests tests/ui/GlyphTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-glyph-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-glyph-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackGlyphs COMMAND aquatrack-glyph-tests)

add_executable(aquatrack-models-page-tests tests/ui/ModelsPageTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-models-page-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-models-page-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackModelsPage COMMAND aquatrack-models-page-tests)

add_executable(aquatrack-videos-page-tests tests/ui/VideosPageTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-videos-page-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-videos-page-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackVideosPage COMMAND aquatrack-videos-page-tests)
add_test(NAME AquaTrackCliHelp COMMAND aquatrack-cli --help)

add_executable(aquatrack-review-video-tests tests/ui/ReviewVideoTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-review-video-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-review-video-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackReviewVideo COMMAND aquatrack-review-video-tests)
# It times 1080p playback, so nothing else may compete for the processor.
set_tests_properties(AquaTrackReviewVideo PROPERTIES RUN_SERIAL TRUE)

add_executable(aquatrack-project-switch-tests tests/ui/ProjectSwitchTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-project-switch-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-project-switch-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackProjectSwitch COMMAND aquatrack-project-switch-tests)

add_executable(aquatrack-sequence-editing-tests
    tests/unit/native/SequenceEditingTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-sequence-editing-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-sequence-editing-tests PRIVATE aquatrack-application)
add_test(NAME AquaTrackSequenceEditing COMMAND aquatrack-sequence-editing-tests)

add_executable(aquatrack-sequence-edit-flow-tests tests/ui/SequenceEditFlowTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-sequence-edit-flow-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-sequence-edit-flow-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackSequenceEditFlow COMMAND aquatrack-sequence-edit-flow-tests)

add_executable(aquatrack-project-frames-tests tests/ui/ProjectFramesTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-project-frames-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-project-frames-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackProjectFrames COMMAND aquatrack-project-frames-tests)

add_executable(aquatrack-review-folding-tests tests/ui/ReviewFoldingTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-review-folding-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-review-folding-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackReviewFolding COMMAND aquatrack-review-folding-tests)

add_executable(aquatrack-inspector-sections-tests tests/ui/InspectorSectionsTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-inspector-sections-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-inspector-sections-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackInspectorSections COMMAND aquatrack-inspector-sections-tests)

add_executable(aquatrack-project-summary-tests
    tests/unit/native/ProjectSummaryTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-project-summary-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-project-summary-tests PRIVATE aquatrack-application)
add_test(NAME AquaTrackProjectSummary COMMAND aquatrack-project-summary-tests)

add_executable(aquatrack-blind-review-tests
    tests/unit/native/BlindReviewTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-blind-review-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-blind-review-tests PRIVATE aquatrack-application)
add_test(NAME AquaTrackBlindReview COMMAND aquatrack-blind-review-tests)

add_executable(aquatrack-footage-reuse-tests
    tests/unit/native/FootageReuseTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-footage-reuse-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-footage-reuse-tests PRIVATE aquatrack-application)
add_test(NAME AquaTrackFootageReuse COMMAND aquatrack-footage-reuse-tests)

add_executable(aquatrack-training-export-tests
    tests/unit/native/TrainingExportTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-training-export-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-training-export-tests PRIVATE aquatrack-application)
add_test(NAME AquaTrackTrainingExport COMMAND aquatrack-training-export-tests)

add_executable(aquatrack-track-quality-tests
    tests/unit/native/TrackQualityTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-track-quality-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-track-quality-tests PRIVATE aquatrack-application)
add_test(NAME AquaTrackTrackQuality COMMAND aquatrack-track-quality-tests)

add_executable(aquatrack-detection-merge-tests
    tests/unit/native/DetectionMergeTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-detection-merge-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-detection-merge-tests PRIVATE aquatrack-application)
add_test(NAME AquaTrackDetectionMerge COMMAND aquatrack-detection-merge-tests)

add_executable(aquatrack-duplicate-tracks-tests
    tests/unit/native/DuplicateTracksTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-duplicate-tracks-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-duplicate-tracks-tests PRIVATE aquatrack-application)
add_test(NAME AquaTrackDuplicateTracks COMMAND aquatrack-duplicate-tracks-tests)

add_executable(aquatrack-watched-frames-tests
    tests/unit/native/WatchedFramesTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-watched-frames-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-watched-frames-tests PRIVATE aquatrack-application)
add_test(NAME AquaTrackWatchedFrames COMMAND aquatrack-watched-frames-tests)

add_executable(aquatrack-clip-notes-tests
    tests/unit/native/ClipNotesTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-clip-notes-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-clip-notes-tests PRIVATE aquatrack-application)
add_test(NAME AquaTrackClipNotes COMMAND aquatrack-clip-notes-tests)

add_executable(aquatrack-project-report-tests tests/ui/ProjectReportTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-project-report-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-project-report-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackProjectReport COMMAND aquatrack-project-report-tests)

add_executable(aquatrack-duplicate-review-tests
    tests/ui/DuplicateReviewTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-duplicate-review-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-duplicate-review-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackDuplicateReview COMMAND aquatrack-duplicate-review-tests)

add_executable(aquatrack-context-menu-tests tests/ui/ContextMenuTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-context-menu-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-context-menu-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackContextMenus COMMAND aquatrack-context-menu-tests)

add_executable(aquatrack-frame-complete-tests tests/ui/FrameCompleteTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-frame-complete-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-frame-complete-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackFrameComplete COMMAND aquatrack-frame-complete-tests)

add_executable(aquatrack-retraining-tests tests/ui/RetrainingTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-retraining-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-retraining-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackRetraining COMMAND aquatrack-retraining-tests)

add_executable(aquatrack-draw-box-tests tests/ui/DrawBoxTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-draw-box-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/native)
target_link_libraries(aquatrack-draw-box-tests PRIVATE aquatrack-ui)
add_test(NAME AquaTrackDrawBox COMMAND aquatrack-draw-box-tests)

add_executable(aquatrack-cli-tests tests/unit/native/CliTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-cli-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-cli-tests PRIVATE aquatrack-data)
add_test(NAME AquaTrackCli COMMAND aquatrack-cli-tests $<TARGET_FILE:aquatrack-cli>)

add_executable(aquatrack-crash-report-tests tests/unit/native/CrashReportTests.cpp tests/unit/native/TestSupport.h)
target_include_directories(aquatrack-crash-report-tests PRIVATE tests/unit/native)
target_link_libraries(aquatrack-crash-report-tests PRIVATE aquatrack-system)
add_test(NAME AquaTrackCrashReport COMMAND aquatrack-crash-report-tests)
