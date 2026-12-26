#pragma once

#include <QString>
#include <QVector>
#include <QWidget>

#include <optional>

class QActionGroup;
class QProgressBar;
class QPushButton;

// The foot of the right rail: run the detector, choose which one, and teach
// it. While it runs, its progress and Cancel are here instead.
class DetectorBar final : public QWidget {
    Q_OBJECT

public:
    // A detector Detect & track can run.
    struct DetectorOption {
        QString id;
        QString name;
    };

    explicit DetectorBar(QWidget* parent = nullptr);

    // The arrow's menu. `forProject`: the open project remembers the choice
    // (otherwise it is the app's active detector).
    void setDetectorChoices(const QVector<DetectorOption>& options, const QString& current,
                            bool forProject);
    // There is footage to run the detector on.
    void setMediaOpen(bool open);
    void setAnalysisRunning(bool running);
    // `total` <= 0 shows a busy indicator.
    void setAnalysisProgress(int done, int total, const QString& text);
    // The Retrain button: complete frames so far, and how far a retraining is.
    void setTrainingReady(int frames);
    // Frames drawn on but not marked complete, which Retrain cannot use yet:
    // a line above the buttons leads to them. 0 hides it.
    void setFramesToFinish(int frames);
    void setRetraining(std::optional<int> percent);

signals:
    void analyzeRequested();
    void retrainRequested();
    void finishFramesRequested();
    void analysisCancelRequested();
    void detectorChosen(QString modelId);
    void manageModelsRequested();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    class ElidedText;
    void updateRetrainButton();

    QWidget* m_finishRow = nullptr;
    ElidedText* m_finishText = nullptr;
    QWidget* m_buttons = nullptr;
    QPushButton* m_retrain = nullptr;
    QWidget* m_split = nullptr;  // Detect & track and its detector, one capsule
    QPushButton* m_analyze = nullptr;
    QPushButton* m_detector = nullptr;
    QActionGroup* m_detectorGroup = nullptr;
    QString m_detectorCurrent;
    QString m_detectorName;
    QWidget* m_progressRow = nullptr;
    QProgressBar* m_progress = nullptr;
    ElidedText* m_progressText = nullptr;
    int m_trainingFrames = 0;
    std::optional<int> m_retraining;
    bool m_mediaOpen = false;
    bool m_analysisRunning = false;
};
