#pragma once

#include "analytics/SurveyAnalytics.h"
#include "data/BrackishMotSequence.h"
#include "ui/review/center/ActivityPanel.h"
#include "ui/review/center/Timeline.h"

#include <QWidget>

#include <optional>

class QActionGroup;
class ElidedLabel;
class QLabel;
class QProgressBar;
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
    // A detector Detect & track can run.
    struct DetectorOption {
        QString id;
        QString name;
    };

    explicit ReviewPanel(QWidget* parent = nullptr);

    [[nodiscard]] SequenceView* sequenceView() const { return m_view; }
    [[nodiscard]] aquatrack::ui::TrackLanes* timeline() const { return m_timeline; }
    [[nodiscard]] ActivityPanel* activity() const { return m_activity; }
    [[nodiscard]] LogView* activityLog() const { return m_log; }

    void configureSequence(int frames, int frameRate, qint64 durationMs = -1);
    // `sourceSize`: pixel space of `annotations` (see SequenceView::setFrame).
    void showFrame(const QImage& image, const QVector<aquatrack::GroundTruth>& annotations,
                   int frame, int total, qint64 timeMs, QSize sourceSize = {});

    // Header above the canvas: what is open, and where its boxes come from.
    void setMediaTitle(const QString& title, const QString& detail);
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
    // The picker beside Detect & track. `forProject`: the open project
    // remembers the choice (otherwise it is the app's active detector).
    void setDetectorChoices(const QVector<DetectorOption>& options, const QString& current,
                            bool forProject);
    void setMediaActionsEnabled(bool enabled);
    // Detection/tracking run state. `total` <= 0 shows a busy indicator.
    void setAnalysisRunning(bool running);
    // The Retrain button: complete frames so far, and how far a retraining is.
    void setTrainingReady(int frames);
    void setRetraining(std::optional<int> percent);
    void setAnalysisProgress(int done, int total, const QString& text);
    void setPlaying(bool playing);
    void setEventsTable(const std::vector<aquatrack::analytics::SurveyEvent>& events);
    void clearAnalytics();
    // Heights of the panels under the picture (0 = collapsed). Applied once
    // the panel has been laid out, so they are absolute, not shares.
    struct PanelHeights {
        int activity = 200;
        int log = 200;
    };
    [[nodiscard]] PanelHeights panelHeights() const;
    void setPanelHeights(PanelHeights heights);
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
    void fullscreenRequested();
    void importAnnotationsRequested();
    void analyzeRequested();
    void retrainRequested();
    void analysisCancelRequested();
    void reuseAccepted();
    void reuseDismissed();
    void drawTrackActionRequested();
    void frameCompleteRequested();
    // The reviewer dragged a panel's edge.
    void panelHeightsChanged();
    // The reviewer folded or unfolded a panel.
    void foldingChanged();
    void detectorChosen(QString modelId);
    void manageModelsRequested();

protected:
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    // Narrow windows: icon-only Import, a shorter Detect, no source pill,
    // so the buttons keep their labels readable and the title shortens.
    void setCompactHeader(bool compact);
    QWidget* buildHeader();
    QWidget* buildTransport();

    SequenceView* m_view = nullptr;
    ActivityPanel* m_activity = nullptr;
    aquatrack::ui::TrackLanes* m_timeline = nullptr;  // inside m_activity

    QWidget* m_titleRow = nullptr;  // the title with its status badge beside it
    ElidedLabel* m_title = nullptr;
    ElidedLabel* m_detail = nullptr;
    QLabel* m_source = nullptr;
    QPushButton* m_analyze = nullptr;
    QWidget* m_split = nullptr;  // Detect & track and its detector, one capsule
    QPushButton* m_detector = nullptr;
    QActionGroup* m_detectorGroup = nullptr;
    QString m_detectorCurrent;
    QString m_detectorName;
    void updateDetectorButton();
    QPushButton* m_retrain = nullptr;
    int m_trainingFrames = 0;
    std::optional<int> m_retraining;
    void updateRetrainButton();
    QWidget* m_progressRow = nullptr;
    QWidget* m_reuseRow = nullptr;
    QLabel* m_reuseText = nullptr;
    QWidget* m_drawRow = nullptr;
    QLabel* m_drawText = nullptr;
    QPushButton* m_drawTrack = nullptr;
    QPushButton* m_drawComplete = nullptr;
    DrawHint m_drawHint;
    QProgressBar* m_progress = nullptr;
    QLabel* m_progressText = nullptr;
    bool m_analysisRunning = false;
    bool m_compactHeader = false;
    QString m_sourceText;

    QPushButton* m_play = nullptr;
    QVector<QPushButton*> m_transport;  // the controls around Play
    QSlider* m_frameSlider = nullptr;
    QLabel* m_clock = nullptr;       // timecode of the frame on screen
    QLabel* m_clockTotal = nullptr;  // "/ duration"
    QLabel* m_frameCounter = nullptr;
    void showClock(int frame, int total, qint64 timeMs);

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
