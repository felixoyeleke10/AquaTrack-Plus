#pragma once

#include "data/media/MediaSource.h"
#include "domain/ScientificTypes.h"

#include <QImage>
#include <QSize>
#include <QString>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace aquatrack::application {

// Which piece of footage a frame is from: one video file, or one image
// sequence. By size and length, not name: a copy in the project folder may
// have been renamed, and is still the same fish.
[[nodiscard]] QString footageAt(const media::MediaSource& source, int frame);

// The picture of one frame, exactly and at full size: an image sequence's
// file, or the decoded video frame Review shows under that number.
[[nodiscard]] QImage frameImage(const media::MediaSource& source, int frame);

// The project's training/ folder: the whole picture of every frame marked
// complete, with its boxes beside it, kept from the moment it is marked. The
// training set can then be exported even if the video has moved since.
//
//   training/images/<video>-<footage>_<frame>.jpg
//   training/boxes/<the same>.json
//
// Named by footage and the frame within it, so renaming or reordering a
// sequence leaves the pictures valid. The observation store stays the
// authority on which frames are complete and what is boxed on them.
class TrainingPictures final {
public:
    struct Saved {
        QString picture;
        QString footage;
        QSize size;  // pixel space of the boxes
    };

    explicit TrainingPictures(QString folder) : m_folder(std::move(folder)) {}

    // Saved picture of the frame; empty when there is none.
    [[nodiscard]] QString pictureOf(const media::MediaSource& source, int frame) const;
    // Saves what is missing or out of date. Decodes a video: not for the UI thread.
    bool save(const media::MediaSource& source, int frame,
              const std::vector<domain::Observation>& boxes, QString* error = nullptr) const;
    void remove(const media::MediaSource& source, int frame) const;
    // By frame, what was saved for a media item, for when the item itself
    // can no longer be opened.
    [[nodiscard]] std::map<std::int64_t, Saved> savedFor(const std::string& mediaId) const;

private:
    [[nodiscard]] QString imagePath(const QString& stem) const;
    [[nodiscard]] QString recordPath(const QString& stem) const;

    QString m_folder;
};

}  // namespace aquatrack::application
