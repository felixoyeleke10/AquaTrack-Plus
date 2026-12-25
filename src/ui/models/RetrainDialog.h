#pragma once

#include "application/Retraining.h"

#include <QDialog>

class QLabel;
class QProgressBar;
class QPushButton;
class QStackedWidget;

namespace aquatrack::ui {

// Retraining the detector, start to finish: what it would learn from, how far
// it is, and whether the result is better. Closing the window leaves a
// running retraining going.
class RetrainDialog final : public QDialog {
    Q_OBJECT

public:
    struct Setup {
        QString detector;
        int trainFrames = 0;
        int testFrames = 0;
        int videos = 0;
        QStringList unreachable;  // media whose frames cannot be read
        QString problem;          // why it cannot start; empty when it can
    };

    explicit RetrainDialog(QWidget* parent);

    void showSetup(const Setup& setup);
    void showProgress(const QString& text, int percent);
    void showResult(const application::RetrainResult& result);
    // Back to the start, with what went wrong.
    void showFailure(const QString& error);

signals:
    void startRequested();
    void cancelRequested();
    void useRequested(const QString& modelId);

private:
    void showStep(int step, const QString& summary);

    QLabel* m_summary = nullptr;
    QStackedWidget* m_steps = nullptr;
    QLabel* m_failure = nullptr;
    QLabel* m_detector = nullptr;
    QLabel* m_frames = nullptr;
    QLabel* m_advice = nullptr;
    QPushButton* m_start = nullptr;
    QLabel* m_stage = nullptr;
    QProgressBar* m_bar = nullptr;
    QPushButton* m_cancel = nullptr;
    QLabel* m_verdict = nullptr;
    QLabel* m_reason = nullptr;
    QLabel* m_scores[3][2] = {};
    QLabel* m_basis = nullptr;
    QPushButton* m_use = nullptr;
    QPushButton* m_keep = nullptr;
    QString m_modelId;
};

}  // namespace aquatrack::ui
