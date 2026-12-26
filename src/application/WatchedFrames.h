#pragma once

#include <QBitArray>
#include <QHash>
#include <QString>

#include <functional>
#include <limits>

namespace aquatrack::application {

// The frames a reviewer has watched with their boxes showing, per video. It
// says what has been looked at, never that a box is right: that is
// Observation::humanVerified. Frames are 1-based.
class WatchedFrames {
public:
    // Reads what is kept in `path` (nothing if there is no such file). Kept
    // in memory only while `path` is empty.
    void open(const QString& path);
    // False when there is nothing new to write or it could not be written.
    bool save(QString* error = nullptr);
    [[nodiscard]] bool isDirty() const { return m_dirty; }

    // True when the frame was not marked yet.
    bool mark(const QString& video, int frame);
    [[nodiscard]] bool contains(const QString& video, int frame) const;
    // Its boxes were replaced, or the reviewer wants to start over.
    void clear(const QString& video, int first = 1, int last = std::numeric_limits<int>::max());
    // A renamed or rearranged sequence: `place` gives each frame's new
    // number, 0 when it is gone.
    void move(const QString& from, const QString& to, const std::function<int(int)>& place);

private:
    QString m_path;
    QHash<QString, QBitArray> m_frames;  // bit = frame - 1
    bool m_dirty = false;
};

}  // namespace aquatrack::application
