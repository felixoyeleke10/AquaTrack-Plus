#pragma once

#include "ui/review/center/Timeline.h"
#include "ui/review/center/ReviewLine.h"

#include <QImage>
#include <QVector>
#include <QWidget>

class QComboBox;
class QLabel;
class QStackedWidget;

class ActivityStrip;
namespace aquatrack::ui {
class SectionHeader;
}

// The sequence timeline under the frame: how busy the water is, second by
// second, as a heat strip from quiet (violet) to busy (red), with the
// playhead on it. A mode menu switches the measure (tracks per second,
// detections per second) or shows the individual track lanes instead, which
// suit sequences with few tracks. Clicking or dragging seeks.
class ActivityPanel final : public QWidget {
    Q_OBJECT

public:
    explicit ActivityPanel(QWidget* parent = nullptr);

    // Per-second series over the whole sequence (index = second).
    void setActivity(const QVector<int>& tracksPerSecond, const QVector<int>& detectionsPerSecond,
                     int totalTracks);
    // One per frame: drawn as a line under the strip.
    void setReview(QVector<aquatrack::ui::FrameReview> frames);
    void setDuration(qint64 milliseconds);
    void setPlayhead(qint64 milliseconds);
    void clear();

    // Frames from across the sequence, shown along the timeline (the strip
    // and the filmstrip in one). Times are where each frame sits.
    struct Thumbnail {
        qint64 timeMs = 0;
        QImage image;  // null while loading or if it could not be decoded
    };
    void setThumbnails(QVector<Thumbnail> thumbnails);

    [[nodiscard]] aquatrack::ui::TrackLanes* lanes() const { return m_lanes; }

    // Folded to its header line (with a one-line summary), as in VS Code.
    [[nodiscard]] bool isFolded() const { return m_folded; }
    void setFolded(bool folded);

signals:
    void timestampRequested(qint64 milliseconds);
    // The reviewer folded or unfolded the panel from its header.
    void foldToggled(bool folded);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void applyMode();
    // Narrow panels drop the subtitle, tile captions and bucket list so the
    // figures and the strip stay readable.
    void setCompact(bool compact);

    aquatrack::ui::SectionHeader* m_header = nullptr;
    QLabel* m_subtitle = nullptr;  // the header's detail: subtitle, or summary when folded
    QString m_subtitleText;
    QString m_summaryText;
    QList<QWidget*> m_figures;
    bool m_folded = false;
    void showFoldState();
    QLabel* m_totalValue = nullptr;
    QLabel* m_peakValue = nullptr;
    QLabel* m_averageValue = nullptr;
    QComboBox* m_mode = nullptr;
    QStackedWidget* m_views = nullptr;
    ActivityStrip* m_strip = nullptr;
    aquatrack::ui::TrackLanes* m_lanes = nullptr;
    QWidget* m_legend = nullptr;
    QLabel* m_buckets = nullptr;
    QWidget* m_lowLabel = nullptr;
    QWidget* m_highLabel = nullptr;
    bool m_compact = false;

    QVector<int> m_tracks;
    QVector<int> m_detections;
    int m_totalTracks = 0;
};
