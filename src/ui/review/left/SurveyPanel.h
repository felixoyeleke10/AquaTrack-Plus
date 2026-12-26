#pragma once

#include <QFrame>
#include <QStringList>
#include <QVector>

class QComboBox;
class QLabel;
class QListWidget;
class QSlider;

namespace aquatrack::ui {
class ToggleSwitch;
}

// Left rail: what is loaded, what it adds up to, and what is drawn on it.
namespace aquatrack::ui {
class RatioBar;
class SectionHeader;
class SectionSorter;
}

class SurveyPanel final : public QFrame {
    Q_OBJECT

public:
    // Which overlays the review canvas should draw, and which observations
    // pass the reviewer's filter.
    struct Filters {
        bool showDetections = true;
        bool showTracks = true;
        bool showIds = true;
        int speciesClassId = -1;  // -1 = every species; 0 = Unknown
        double minConfidence = 0.0;
    };

    // One row of the sequence's contents: a clip, or a file of an image
    // sequence. `frame` is where it starts (0: not a place on the timeline).
    struct Entry {
        QString label;
        QString trailing;  // right-aligned, e.g. the clip's duration
        int frame = 0;
        QString path;      // the file it is
        bool takesNotes = false;  // a video that can be commented on and tagged
        QString comment;
        QStringList tags;
    };

    // What the left rail's summary shows.
    struct Totals {
        int annotations = 0;  // boxes, model and reviewed alike
        int verified = 0;     // boxes a reviewer confirmed
        int tracks = 0;
        int peakInFrame = 0;
        int species = 0;
        int events = 0;
        QString dominantSpecies;
    };

    explicit SurveyPanel(QWidget* parent = nullptr);

    // `detail` is one line under the name, e.g. "4 clips · 2,264 frames".
    void setSequence(const QString& name, const QString& location, const QString& detail,
                     const QVector<Entry>& entries);
    void clearSequence();
    // A video's comment and tags changed.
    void setNote(const QString& path, const QString& comment, const QStringList& tags);
    // The tags its right-click menu offers.
    void setTagChoices(const QStringList& tags) { m_tagChoices = tags; }
    // Highlights the file (or clip) the playhead is in.
    void setCurrentFrame(int frame);
    void setTotals(const Totals& totals);
    // Frames marked complete, ready to train a detector on: in the whole
    // project, from how many separate videos, and in the open media.
    void setTrainingReady(int frames, int videos, int here);
    void setSpecies(const QVector<QPair<int, QString>>& species);

    [[nodiscard]] Filters filters() const;
    // Lifts every filter that keeps a box off the picture.
    void showEveryBox();

    // Folded sections ("sequence", "summary", "display"), remembered
    // between sessions.
    [[nodiscard]] QStringList foldedSections() const;
    void setFoldedSections(const QStringList& ids);
    // The order the reviewer dragged the sections into, by id.
    [[nodiscard]] QStringList sectionOrder() const;
    void setSectionOrder(const QStringList& ids);

signals:
    void filtersChanged();
    void sequenceFileRequested(int frame);
    void commentRequested(const QString& path);
    void tagToggled(const QString& path, const QString& tag, bool on);
    void newTagRequested(const QString& path);
    void foldingChanged();

private:
    struct Section {
        QString id;
        aquatrack::ui::SectionHeader* header = nullptr;
        QWidget* body = nullptr;
    };
    QVector<Section> m_sections;
    aquatrack::ui::SectionSorter* m_sorter = nullptr;
    // A folding header above `body`, added to `column`.
    void addSection(const QString& id, const QString& title, QWidget* body,
                    class QVBoxLayout* column, QWidget* parent);

    QLabel* m_sequenceName = nullptr;
    QLabel* m_sequenceDetail = nullptr;
    QListWidget* m_sequenceFiles = nullptr;
    QStringList m_tagChoices;
    void showNote(class QListWidgetItem* item, const QString& comment, const QStringList& tags);
    // As tall as its rows, up to a limit; longer lists scroll.
    void fitSequenceFiles();
    // (first frame, row) for rows that map to frames, sorted by frame.
    QVector<QPair<int, int>> m_rowsByFrame;
    int m_highlightedRow = -1;
    QLabel* m_annotationCount = nullptr;
    QLabel* m_checked = nullptr;  // "99% checked"
    QLabel* m_left = nullptr;     // "53 left"
    aquatrack::ui::RatioBar* m_progress = nullptr;
    QLabel* m_trainingReady = nullptr;
    QLabel* m_trackCount = nullptr;
    QLabel* m_peakCount = nullptr;
    QLabel* m_speciesCount = nullptr;
    QLabel* m_eventCount = nullptr;

    QWidget* m_speciesFilter = nullptr;
    QComboBox* m_species = nullptr;
    QSlider* m_confidence = nullptr;
    QLabel* m_confidenceValue = nullptr;
    aquatrack::ui::ToggleSwitch* m_showDetections = nullptr;
    aquatrack::ui::ToggleSwitch* m_showTracks = nullptr;
    aquatrack::ui::ToggleSwitch* m_showIds = nullptr;
};
