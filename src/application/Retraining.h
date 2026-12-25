#pragma once

#include "application/AnalysisRunner.h"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>

#include <atomic>
#include <memory>

namespace aquatrack::application {

// Fewer complete frames than this teach a detector nothing reliable.
inline constexpr int MinimumRetrainFrames = 20;
// Below this it can work, but the gain is likely to be small.
inline constexpr int RecommendedRetrainFrames = 200;

struct RetrainRequest {
    QString python;
    QString packageRoot;
    // The detector to start from.
    QString modelId;
    QString modelName;
    QString weights;
    int imageSize = 640;
    double confidence = 0.0;  // the threshold it is used at
    // The project.
    QStringList media;
    QString store;           // observations.json
    QString trainingFolder;  // pictures of complete frames; runs/ is made in it
    QString modelsFolder;    // where a new model is registered
};

struct DetectorScore {
    double precision = 0.0;
    double recall = 0.0;
    double f1 = 0.0;
};

struct RetrainResult {
    enum class Verdict { Better, Unclear, Worse, TooFew };
    Verdict verdict = Verdict::TooFew;
    DetectorScore current;
    DetectorScore retrained;
    double confidence = 0.0;
    int trainFrames = 0;
    int testFrames = 0;
    int testVideos = 0;
    int seenScenes = 0;  // test videos that show a place it was trained on
    int testFish = 0;
    double seconds = 0.0;
    QString weights;    // the checkpoint while the run lasts
    QString modelId;    // in the registry; empty when it was worse and not kept
    QString modelName;
};

// Retrains the detector on the project's complete frames, in the background:
// writes them out as a training set, runs `python -m aquatrack.retrain`
// (which also tests both models on held-out videos), and registers the new
// model unless it is worse. Which model is used is left to the caller.
class Retraining final : public QObject {
    Q_OBJECT

public:
    explicit Retraining(QObject* parent = nullptr);
    ~Retraining() override;

    [[nodiscard]] bool isRunning() const { return m_running; }
    void start(const RetrainRequest& request);
    void cancel();

    [[nodiscard]] static bool readResults(const QString& path, RetrainResult& result,
                                          QString* error = nullptr);

signals:
    void progress(QString text, int percent);  // -1: no telling
    void output(QString text, int kind);       // an OutputKind
    void finished(aquatrack::application::RetrainResult result);
    void failed(QString error);  // "Cancelled" when it was

private:
    void train();
    void trained(const QString& resultsPath);
    void stop(const QString& error);
    void cleanUp();

    RetrainRequest m_request;
    AnalysisRunner* m_runner = nullptr;
    QThreadPool m_pool;
    std::shared_ptr<std::atomic_bool> m_cancelled;
    QString m_folder;  // this run's training set and checkpoints
    int m_seenScenes = 0;
    bool m_running = false;
};

}  // namespace aquatrack::application
