#pragma once

#include "analytics/SurveyAnalytics.h"
#include "application/DuplicateTracks.h"
#include "application/TrackQuality.h"
#include "domain/ScientificTypes.h"

#include <QHash>
#include <QFrame>
#include <QImage>
#include <QVector>

#include <vector>

class DetectorBar;
class QCheckBox;
class QLabel;
class QListWidget;
class QMenu;
class QModelIndex;
class QPushButton;

namespace aquatrack::ui {
class Badge;
class InspectorSections;
}

// Right rail, an inspector of the moment under review and the tools to fix
// it, one section per concern: what is annotated in this frame (and its edits),
// what is left to check, likely identity switches and duplicates. Whole-sequence lists
// (tracks, events, charts) live in the tabs under the timeline instead.
class InsightPanel final : public QFrame {
    Q_OBJECT

public:
    explicit InsightPanel(QWidget* parent = nullptr);

    // Detect & track and Retrain, at the foot of the panel.
    [[nodiscard]] DetectorBar* detectorBar() const { return m_detectorBar; }
    // The order the reviewer dragged the sections into, by id.
    [[nodiscard]] QStringList sectionOrder() const;
    void setSectionOrder(const QStringList& ids);

    void setIdSwitches(const std::vector<aquatrack::analytics::IdSwitchCandidate>& candidates);
    // Tracks that may be one fish boxed twice, the closest first.
    void setDuplicates(std::vector<aquatrack::application::DuplicatePair> pairs);
    // The pair on show while its section is open, nullptr otherwise.
    [[nodiscard]] const aquatrack::application::DuplicatePair* shownDuplicate() const;
    // A frame came up: the picture of the pair, if it is the one it needs.
    // Boxes are in pixels of `sourceSize`.
    void setFramePicture(int frame, const QImage& image, const QSize& sourceSize);
    void showDuplicatesPage();
    // Boxes nobody has confirmed yet.
    void setUncheckedBoxes(int boxes);
    // Per-track reliability, and the run's detection threshold (0 unknown):
    // the In frame list shows each fish's track verdict and marks boxes the
    // tracker kept below the threshold. Call before setCurrentObservations.
    void setTrackQuality(QHash<qint64, aquatrack::application::TrackQuality> tracks, double threshold);
    void setCurrentObservations(const std::vector<aquatrack::domain::Observation>& observations);
    void setEditingEnabled(bool enabled);
    void setHistoryState(bool canUndo, bool canRedo, bool dirty);

    // ---- Evidence for one fish (shown under the sections)
    struct EvidencePoint {
        qint64 frame = 0;
        float confidence = 0.0F;
        bool verified = false;
    };
    // Every box of `track`, in frame order; an empty list hides the card.
    void setTrackEvidence(qint64 track, QVector<EvidencePoint> points);
    void setCurrentFrame(qint64 frame);  // marked on the evidence strip
    // Select this track in the In frame list when it next fills.
    void focusTrack(qint64 track) { m_focusTrack = track; }
    // Select this fish in the In frame list now (0 clears the selection).
    void selectTrack(qint64 track);
    // Add this fish to the selection, or take it out (Shift-click on the picture).
    void toggleTrack(qint64 track);
    // The fish selected in the In frame list, the current one first.
    [[nodiscard]] QList<qint64> selectedFrameTracks() const;
    // ---- Commands (keyboard, menu bar, command bar)
    // Accept / reject what is selected: the review queue's selection when it
    // has the focus, else the fish selected in the frame, else the fish in
    // the evidence card.
    void decideSelection(bool accept);
    void selectAllInFrame();
    // The next (+1) or previous (-1) track in the review queue, shown on its
    // best frame.
    void stepQueue(int delta);
    // The box selected in the In frame list (empty if none).
    [[nodiscard]] QString selectedBoxId() const { return selectedObservationId(); }
    [[nodiscard]] int queueSize() const;
    // Boxes nobody has confirmed, in tracks already looked at or not.
    [[nodiscard]] int uncheckedBoxes() const { return m_unchecked; }
    void showFramePage();

signals:
    // Go to the next frame that has a box nobody has checked.
    void nextUncheckedRequested();
    // The reviewer picked a fish (In frame list or review queue): show its evidence.
    void trackSelected(qint64 track);
    // Go to the frame where this track is best seen.
    void trackRequested(qint64 track);
    // A verdict on a whole track: verify all its boxes, or delete them.
    // (one or several: Shift/Ctrl select in the lists, Shift-click on the picture)
    void acceptTracksRequested(QList<qint64> tracks);
    void rejectTracksRequested(QList<qint64> tracks);
    // The fish selected in the In frame list changed (for the picture's highlight).
    void frameSelectionChanged(QList<qint64> tracks);
    // Accept every unverified track at once (or only those rated Reliable).
    void bulkAcceptRequested(bool reliableOnly);
    void relabelRequested(QString observationId);
    void deleteRequested(QString observationId);
    void undoRequested();
    void redoRequested();
    void saveRequested();
    void mergeTracksRequested(qint64 source, qint64 target);
    // The pair to look at changed: show its frame.
    void duplicateShown();
    // The reviewer's answer; `pair.keep` is the track whose boxes stay.
    void sameFishRequested(aquatrack::application::DuplicatePair pair);
    void twoFishRequested(aquatrack::application::DuplicatePair pair);
    void noFishRequested(aquatrack::application::DuplicatePair pair);
    // A moment in the sequence, as a timestamp in milliseconds.
    void frameRequested(int timestampMs);

protected:
    // Delete in the review queue rejects the selected tracks.
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    class EvidenceStrip;
    class PairPicture;

    QWidget* buildFramePage();
    QWidget* buildQueuePage();
    QWidget* buildSwitchPage();
    QWidget* buildDuplicatePage();
    void fillDuplicates();
    void showDuplicate(int row);
    void refreshDuplicate();
    using DuplicateAnswer = void (InsightPanel::*)(aquatrack::application::DuplicatePair);
    void answerDuplicate(DuplicateAnswer answer);
    QWidget* buildEvidenceCard();
    void rebuildQueue();
    void showQueueEmptyState();
    void updateQueueAlert();
    void showSwitch(int index);
    [[nodiscard]] QString selectedObservationId() const;
    [[nodiscard]] qint64 selectedTrack() const;
    // The tracks of a list's selected rows (the current row if none).
    [[nodiscard]] QList<qint64> tracksIn(const QListWidget* list) const;
    // Accept or reject what is selected in `list`; from the queue, the next
    // track follows.
    void decide(QListWidget* list, bool accept);
    // Accept / reject these tracks; the review queue moves on if its current
    // track is among them.
    void emitVerdict(const QList<qint64>& tracks, bool accept);
    void fillTrackMenu(QMenu& menu, QListWidget* list, const QModelIndex& index);
    void decideQueue(const QList<qint64>& tracks, int row, bool accept);

    QHash<qint64, aquatrack::application::TrackQuality> m_trackQuality;
    double m_threshold = 0.0;
    aquatrack::ui::InspectorSections* m_sections = nullptr;
    DetectorBar* m_detectorBar = nullptr;
    int m_framePage = -1;
    int m_queuePage = -1;
    int m_switchPage = -1;
    int m_duplicatePage = -1;
    qint64 m_focusTrack = 0;

    // ---- Review queue: unverified tracks, most doubtful first
    QListWidget* m_queue = nullptr;
    QLabel* m_queueEmpty = nullptr;
    bool m_advanceQueue = false;  // after a verdict, go on to the next track
    int m_queueRow = 0;
    int m_reliableCount = 0;      // unverified tracks rated Reliable
    QPushButton* m_acceptReliable = nullptr;
    QPushButton* m_acceptAll = nullptr;

    // ---- Evidence for the selected fish
    QWidget* m_evidence = nullptr;
    QLabel* m_evidenceTitle = nullptr;
    EvidenceStrip* m_evidenceStrip = nullptr;
    QLabel* m_evidenceFacts = nullptr;
    qint64 m_evidenceTrack = 0;

    // ---- In this frame
    QWidget* m_frameHead = nullptr;
    QLabel* m_frameSummary = nullptr;
    QWidget* m_queueHead = nullptr;
    QWidget* m_queueEmptyPage = nullptr;
    QPushButton* m_nextUnchecked = nullptr;
    int m_unchecked = 0;  // boxes nobody has confirmed
    QLabel* m_queueSummary = nullptr;
    QListWidget* m_observations = nullptr;
    QLabel* m_observationsEmpty = nullptr;
    QLabel* m_editHint = nullptr;

    // ---- ID switches
    std::vector<aquatrack::analytics::IdSwitchCandidate> m_candidates;
    int m_selectedSwitch = -1;
    QWidget* m_switchContent = nullptr;
    QLabel* m_switchEmpty = nullptr;
    QLabel* m_switchSummary = nullptr;
    QLabel* m_switchAt = nullptr;
    QLabel* m_switchGap = nullptr;
    QLabel* m_switchSimilarity = nullptr;
    aquatrack::ui::Badge* m_switchBadge = nullptr;
    QPushButton* m_merge = nullptr;
    QPushButton* m_reviewClip = nullptr;
    QLabel* m_switchListTitle = nullptr;
    QListWidget* m_switchList = nullptr;

    // ---- Duplicates
    std::vector<aquatrack::application::DuplicatePair> m_pairs;  // all of them
    aquatrack::application::DuplicatePair m_pair;                // the one on show
    bool m_pairShown = false;
    int m_pairsListed = 0;
    QLabel* m_pairEmpty = nullptr;
    QWidget* m_pairContent = nullptr;
    PairPicture* m_pairPicture = nullptr;
    QLabel* m_pairFacts = nullptr;
    QPushButton* m_sameFish = nullptr;
    QPushButton* m_twoFish = nullptr;
    QPushButton* m_noFish = nullptr;
    QPushButton* m_swapPair = nullptr;
    QListWidget* m_pairList = nullptr;
    QCheckBox* m_loosePairs = nullptr;

    bool m_editingEnabled = false;
};
