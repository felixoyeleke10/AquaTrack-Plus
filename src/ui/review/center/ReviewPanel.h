#pragma once

#include "analytics/SurveyAnalytics.h"
#include "data/BrackishMotSequence.h"
#include "ui/review/center/ActivityPanel.h"
#include "ui/review/center/Timeline.h"
#include "ui/review/center/ReviewLine.h"

#include <QWidget>

#include <optional>

class ElidedLabel;
class FactStrip;
class QLabel;
class QPushButton;
class QSlider;
class QSplitter;
class QTableWidget;
class QStackedWidget;
class QTabBar;
class LogView;
class SequenceView;
namespace aquatrack::ui {
class SectionHeader;
}

// Centre column: the frame under review, transport, the sequence timeline,
// and the summary charts for whatever is currently loaded.
class ReviewPanel final : public QWidget {
    Q_OBJECT

public:
    explicit ReviewPanel(QWidget* parent = nullptr);

    [[nodiscard]] SequenceView* sequenceView() const { return m_view; }
    [[nodiscard]] aquatrack::ui::TrackLanes* timeline() const { return m_timeline; }
    [[nodiscard]] ActivityPanel* activity() const { return m_activity; }
    [[nodiscard]] LogView* activityLog() const { return m_log; }

    void configureSequence(int frames, int frameRate, qint64 durationMs = -1);
    // `sourceSize`: pixel space of `annotations` (see SequenceView::setFrame).
    void showFrame(const QImage& image, const QVector<aquatrack::GroundTruth>& annotations,
                   int frame, int total, qint64 timeMs, QSize sourceSize = {}, QRect area = {});

    // Header above the canvas: what is open, with short facts about it (the
    // most useful first), and how far its boxes are checked.
    void setMediaTitle(const QString& title, const QStringList& facts);
    // A line offering analysis of this footage found elsewhere, with Use /
    // Dismiss; empty hides it.
    void setReuseOffer(const QString& text);
    // The line above the picture while boxes are being drawn: what the next
    // box will be, and what is left before the frame can train a detector.
    struct DrawHint {
        QString text;          // empty hides the line
        QString trackAction;   // whose fish the next box is; empty for no choice
        bool canComplete = false;
        bool operator==(const DrawHint&) const = default;
    };
    void setDrawHint(const DrawHint& hint);
    // `details`: tooltip, for example which model produced the boxes.
    void setAnnotationSource(const QString& text, const QColor& accent,
                             const QString& details = {});
    void setPlaying(bool playing);
    // "full", "half" or "quarter", as named on the button under the picture.
    void setPlaybackResolution(const QString& id);
    void setEventsTable(const std::vector<aquatrack::analytics::SurveyEvent>& events);
    void clearAnalytics();
    // What is reviewed and what is not, one per frame, along the position
    // slider; `parts` are the clips, for the words under it.
    void setReviewLine(const QVector<aquatrack::ui::FrameReview>& frames,
                       const QVector<aquatrack::ui::ReviewPart>& parts);
    // This frame has now been seen: its place on the line turns green.
    void setFrameWatched(int frame);
    // Heights of the panels under the picture (0 = collapsed). Applied once
    // the panel has been laid out, so they are absolute, not shares.
    struct PanelHeights {
        int activity = 200;
        int log = 200;
    };
    [[nodiscard]] PanelHeights panelHeights() const;
    void setPanelHeights(PanelHeights heights);
    void clearPicture();
    // How wide this panel is when the picture, at the height it has now,
    // reaches both sides; 0 with nothing open.
    [[nodiscard]] int widthForPicture() const;
    // Panels folded to their header ("activity", "log").
    [[nodiscard]] QStringList foldedPanels() const;
    void setFoldedPanels(const QStringList& ids);

signals:
    void playToggled();
    void frameRequested(int frame);
    // A moment chosen by time (an event row), in milliseconds.
    void timestampRequested(qint64 milliseconds);
    void stepRequested(int delta);
    void snapshotRequested();
    void playbackResolutionChosen(QString id);
    void fullscreenRequested();
    void importAnnotationsRequested();
    void reuseAccepted();
    void reuseDismissed();
    void drawTrackActionRequested();
    void frameCompleteRequested();
    // Every box from `first` to `last` was looked at and is right.
    void partReviewed(int first, int last, QString name);
    // Red again: the reviewer wants to watch it once more.
    void partForgotten(int first, int last);
    // widthForPicture() may have changed.
    void pictureSpaceChanged();
    // The reviewer dragged a panel's edge.
    void panelHeightsChanged();
    // The reviewer folded or unfolded a panel.
    void foldingChanged();

protected:
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    // Narrow windows drop the status, so the title keeps its room.
    void setCompactHeader(bool compact);
    QWidget* buildHeader();
    QWidget* buildTransport();

    SequenceView* m_view = nullptr;
    ActivityPanel* m_activity = nullptr;
    aquatrack::ui::TrackLanes* m_timeline = nullptr;  // inside m_activity

    ElidedLabel* m_title = nullptr;
    FactStrip* m_facts = nullptr;
    QWidget* m_status = nullptr;  // a coloured dot and a few words
    QWidget* m_statusDot = nullptr;
    QLabel* m_source = nullptr;
    QWidget* m_reuseRow = nullptr;
    QLabel* m_reuseText = nullptr;
    QWidget* m_drawRow = nullptr;
    QLabel* m_drawText = nullptr;
    QPushButton* m_drawTrack = nullptr;
    QPushButton* m_drawComplete = nullptr;
    DrawHint m_drawHint;
    bool m_compactHeader = false;
    QString m_sourceText;

    QPushButton* m_play = nullptr;
    QVector<QPushButton*> m_transport;  // the controls around Play
    QPushButton* m_resolution = nullptr;
    QSize m_pictureSize;  // of what is open, for the sizes in its menu
    QSlider* m_frameSlider = nullptr;
    QLabel* m_clock = nullptr;       // timecode of the frame on screen
    QLabel* m_clockTotal = nullptr;  // "/ duration"
    QLabel* m_frameCounter = nullptr;
    void showClock(int frame, int total, qint64 timeMs);
    // "● 1,204 to check in this clip  [Mark as checked]", for the clip on
    // screen.
    QWidget* m_partRow = nullptr;
    QLabel* m_partDot = nullptr;
    QLabel* m_partText = nullptr;
    QPushButton* m_partDone = nullptr;
    void refreshPart();

    QSplitter* m_logSplit = nullptr;      // picture | activity | log
    std::optional<PanelHeights> m_pendingHeights;  // to apply once laid out
    void applyPanelHeights();
    // Height each lower panel opens to (index 1: activity, 2: log).
    int m_openHeight[3] = {0, 200, 200};
    aquatrack::ui::SectionHeader* m_logFold = nullptr;
    bool m_logFolded = false;
    bool m_logAutoFolded = false;  // folded for want of height
    bool m_logChosen = false;      // the user has folded or opened it
    void fitLogToHeight();
    [[nodiscard]] bool isPaneFolded(int index) const;
    // Fixes a folded pane to its header's height and returns it.
    int fitFoldedPane(int index);
    // Shrinks a splitter pane to its header (its body already hidden), or
    // opens it back to its remembered height.
    void foldPane(int index, bool folded);
    void setLogFolded(bool folded, bool fromUser);
    QTabBar* m_tabs = nullptr;            // Log | Events
    QStackedWidget* m_tabPages = nullptr;  // their pages
    LogView* m_log = nullptr;
    QTableWidget* m_eventTable = nullptr;

    int m_frameRate = 15;
    int m_totalFrames = 0;
    qint64 m_durationMs = 0;
};
