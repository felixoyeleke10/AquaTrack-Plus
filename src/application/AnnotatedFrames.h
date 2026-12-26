#pragma once

#include "domain/DetectionTypes.h"

#include <QString>
#include <QStringList>

#include <vector>

namespace aquatrack::application {

// What a frame somebody has worked on still needs before it can train a
// detector.
enum class FrameState {
    Ready,         // marked complete: every fish is boxed
    NeedsConfirm,  // every box is checked, but nobody has said none is missing
    PartlyChecked, // some boxes are checked, some are not
};

struct AnnotatedFrame {
    struct Box {
        BoundingBox box;
        bool checked = false;
    };
    QString mediaPath;
    QString media;     // the item's name in the project
    QString clip;      // the video within a sequence; empty otherwise
    int frame = 0;     // as Review numbers it
    int localFrame = 0;// within the clip
    int checked = 0;
    FrameState state = FrameState::PartlyChecked;
    std::vector<Box> boxes;
};

struct AnnotatedFrames {
    // Every ready frame, and of the others the best one in each second of
    // video: neighbouring frames teach a detector almost the same thing.
    // Ready ones first; the others take turns between videos.
    std::vector<AnnotatedFrame> frames;
    int ready = 0;          // of all frames, shown or not
    int needsConfirm = 0;
    int partlyChecked = 0;
};

// Reads the store and media from disk: not for the UI thread.
[[nodiscard]] AnnotatedFrames annotatedFrames(const QStringList& mediaPaths,
                                              const QString& observationStore);

}  // namespace aquatrack::application
