#pragma once

#include "data/media/MediaSource.h"
#include "domain/ScientificTypes.h"

#include <QElapsedTimer>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>

#include <vector>

namespace aquatrack::application {

// Everything the Python analysis needs, resolved by the caller from settings
// and the model registry.
struct AnalysisRequest {
    QString python;        // interpreter
    QString packageRoot;   // folder holding the aquatrack package (added to PYTHONPATH)
    QString source;        // media path, as Review opened it
    QString weights;
    QString backend;       // "ultralytics", "torchvision", ...
    QString modelId;       // registry id, recorded with the results
    QString modelName;
    QStringList classNames;  // the model's classes, in index order
    double confidence = 0.35;
    double iou = 0.7;
    int imageSize = 640;
    QString tracker = QStringLiteral("botsort");  // or "bytetrack", "iou"
    double matchIou = 0.3;
    int minimumHits = 3;
    int maximumMissed = 90;
    double shortestTrackSeconds = 1.0;  // briefer tracks are left out (0: none)
    int clip = 0;          // of a video sequence, 1-based; 0: all of it
    QString output;        // results JSON to write
};

// What a line of the run's console output is, for colouring it.
enum class OutputKind {
    Command,  // the command line that was started
    Info,     // the app's own account: loading, stages, progress
    Output,   // what Python and its libraries print
    Warning,
    Error,
    Success,
};

// One of the package's modules, run as `python -m <module> <arguments>`.
struct PythonJob {
    QString python;
    QString packageRoot;
    QString module;
    QStringList arguments;
    QString output;  // the file it writes on success
};

struct AnalysisResult {
    std::vector<domain::Observation> observations;
    QString modelName;
    int tracks = 0;
    double seconds = 0.0;
    QStringList warnings;  // e.g. a damaged video read only part way
};

// Runs `python -m aquatrack.analyze` (or another of the package's modules that
// reports the same way) without blocking the UI, passing on its JSON-lines
// progress, and reads the results it writes.
class AnalysisRunner final : public QObject {
    Q_OBJECT

public:
    explicit AnalysisRunner(QObject* parent = nullptr);
    ~AnalysisRunner() override;

    [[nodiscard]] bool isRunning() const;
    void start(const AnalysisRequest& request);
    void run(const PythonJob& job);
    void cancel();

    // Finds an interpreter that can import aquatrack: `configured` if set,
    // else a .venv next to (or above) the app or the source tree, else
    // python on PATH. Also reports where the package lives.
    [[nodiscard]] static bool locatePython(const QString& configured, QString* python,
                                           QString* packageRoot, QString* error);
    // Reads a results file into observations of `source`.
    [[nodiscard]] static bool readResults(const QString& path, const media::MediaSource& source,
                                          AnalysisResult& result, QString* error = nullptr);

signals:
    void progress(int done, int total, QString text);
    // Every line worth showing in a console: the command, what Python
    // prints on either stream, and the run's milestones. `kind` is an
    // OutputKind.
    void output(QString text, int kind);
    void finished(QString resultsPath);
    void failed(QString error);

private:
    void readOutput();
    void processFinished(int exitCode, QProcess::ExitStatus status);

    QProcess* m_process = nullptr;
    QByteArray m_buffer;
    QStringList m_stderrTail;
    QString m_output;
    QString m_reportedError;
    QString m_stage;
    bool m_cancelled = false;
    int m_loggedTenth = -1;  // progress is logged every 10 %, not every frame
    QElapsedTimer m_clock;
    void say(const QString& text, OutputKind kind) { emit output(text, int(kind)); }
};

}  // namespace aquatrack::application
