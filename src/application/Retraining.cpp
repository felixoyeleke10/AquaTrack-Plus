#include "application/Retraining.h"

#include "application/ModelImporter.h"
#include "application/TrainingExport.h"

#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace aquatrack::application {
namespace {

// A run's folder holds copies of the pictures and large checkpoints. One
// left behind by a crash is cleared the next time, once it is surely over.
void clearAbandonedRuns(const QDir& runs)
{
    static const QRegularExpression stamp(QStringLiteral("^\\d{8}_\\d{6}$"));
    const auto old = QDateTime::currentDateTime().addDays(-3);
    for (const auto& folder : runs.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
        if (stamp.match(folder.fileName()).hasMatch() && folder.lastModified() < old)
            QDir(folder.absoluteFilePath()).removeRecursively();
}

}  // namespace

Retraining::Retraining(QObject* parent)
    : QObject(parent),
      m_runner(new AnalysisRunner(this)),
      m_cancelled(std::make_shared<std::atomic_bool>(false))
{
    m_pool.setMaxThreadCount(1);
    connect(m_runner, &AnalysisRunner::output, this, &Retraining::output);
    connect(m_runner, &AnalysisRunner::progress, this, [this](int done, int total, const QString& text) {
        emit progress(text, total > 0 ? int(qint64(done) * 100 / total) : -1);
    });
    connect(m_runner, &AnalysisRunner::finished, this, &Retraining::trained);
    connect(m_runner, &AnalysisRunner::failed, this, &Retraining::stop);
}

Retraining::~Retraining()
{
    m_cancelled->store(true);
    m_pool.waitForDone();
    m_runner->disconnect(this);
    delete m_runner;  // ends Python, so that its files can go
    cleanUp();
}

void Retraining::cleanUp()
{
    if (!m_folder.isEmpty())
        QDir(m_folder).removeRecursively();
    m_folder.clear();
}

void Retraining::stop(const QString& error)
{
    cleanUp();
    m_running = false;
    emit failed(error);
}

void Retraining::cancel()
{
    m_cancelled->store(true);
    m_runner->cancel();
}

void Retraining::start(const RetrainRequest& request)
{
    if (m_running)
        return;
    m_running = true;
    m_request = request;
    m_cancelled = std::make_shared<std::atomic_bool>(false);
    const QDir runs(QDir(request.trainingFolder).filePath(QStringLiteral("runs")));
    clearAbandonedRuns(runs);
    m_folder = runs.filePath(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
    emit progress(QStringLiteral("Preparing the frames"), 0);

    // Reads its own copy of the store, so the open one stays with the UI.
    m_pool.start([this, request, folder = m_folder, cancelled = m_cancelled] {
        data::JsonObservationRepository store(request.store);
        std::string openError;
        QString error;
        TrainingExportResult result;
        bool ok = store.open(openError);
        if (!ok)
            error = QString::fromStdString(openError);
        else
            ok = exportTrainingSet(
                request.media, store, QDir(folder).filePath(QStringLiteral("set")), HoldOutFraction,
                [this, cancelled](int done, int total) {
                    QMetaObject::invokeMethod(
                        this,
                        [this, done, total] {
                            emit progress(QStringLiteral("Preparing frame %1 of %2").arg(done).arg(total),
                                          total > 0 ? done * 100 / total : -1);
                        },
                        Qt::QueuedConnection);
                    return !cancelled->load();
                },
                result, &error, request.trainingFolder);
        if (ok && (result.trainFrames == 0 || result.valFrames == 0)) {
            ok = false;
            error = QStringLiteral("Retraining needs complete frames from at least two videos: one to "
                                   "train on, and another to test on.");
        }
        QMetaObject::invokeMethod(
            this,
            [this, ok, error, cancelled, seen = result.seenScenes] {
                m_seenScenes = seen;
                if (cancelled->load())
                    stop(QStringLiteral("Cancelled"));
                else if (!ok)
                    stop(error);
                else
                    train();
            },
            Qt::QueuedConnection);
    });
}

void Retraining::train()
{
    PythonJob job;
    job.python = m_request.python;
    job.packageRoot = m_request.packageRoot;
    job.module = QStringLiteral("aquatrack.retrain");
    // Beside the run's folder: the results stay when the folder goes.
    job.output = m_folder + QStringLiteral(".json");
    const QDir folder(m_folder);
    job.arguments = {QStringLiteral("--data"), folder.filePath(QStringLiteral("set/dataset.yaml")),
                     QStringLiteral("--weights"), m_request.weights,
                     QStringLiteral("--model-name"), m_request.modelName,
                     QStringLiteral("--imgsz"), QString::number(m_request.imageSize),
                     QStringLiteral("--confidence"), QString::number(m_request.confidence),
                     QStringLiteral("--work"), folder.filePath(QStringLiteral("work")),
                     QStringLiteral("--output"), job.output};
    m_runner->run(job);
}

bool Retraining::readResults(const QString& path, RetrainResult& result, QString* error)
{
    QFile file(path);
    QJsonObject root;
    if (file.open(QIODevice::ReadOnly))
        root = QJsonDocument::fromJson(file.readAll()).object();
    if (root.value(QStringLiteral("format")).toString() != QLatin1String("aquatrack-retrain")) {
        if (error)
            *error = QStringLiteral("The results of the retraining could not be read");
        return false;
    }
    const auto score = [&root](const char* key) {
        const auto object = root.value(QLatin1String(key)).toObject();
        return DetectorScore{object.value(QStringLiteral("precision")).toDouble(),
                             object.value(QStringLiteral("recall")).toDouble(),
                             object.value(QStringLiteral("f1")).toDouble()};
    };
    const QString verdict = root.value(QStringLiteral("verdict")).toString();
    result = {};
    result.verdict = verdict == QLatin1String("better")    ? RetrainResult::Verdict::Better
                     : verdict == QLatin1String("worse")   ? RetrainResult::Verdict::Worse
                     : verdict == QLatin1String("unclear") ? RetrainResult::Verdict::Unclear
                                                           : RetrainResult::Verdict::TooFew;
    result.current = score("current");
    result.retrained = score("new");
    result.confidence = root.value(QStringLiteral("confidence")).toDouble();
    result.trainFrames = root.value(QStringLiteral("trainFrames")).toInt();
    result.testFrames = root.value(QStringLiteral("testFrames")).toInt();
    result.testVideos = root.value(QStringLiteral("testVideos")).toInt();
    result.testFish = root.value(QStringLiteral("testFish")).toInt();
    result.seconds = root.value(QStringLiteral("seconds")).toDouble();
    result.weights = root.value(QStringLiteral("weights")).toString();
    return true;
}

void Retraining::trained(const QString& resultsPath)
{
    RetrainResult result;
    QString error;
    if (!readResults(resultsPath, result, &error)) {
        stop(error);
        return;
    }
    if (result.verdict != RetrainResult::Verdict::Worse) {
        // Retraining a retrained model replaces the date, not adds another.
        static const QRegularExpression earlierId(QStringLiteral("_retrained_\\d{8}(-\\d+)?$"));
        static const QRegularExpression earlierName(QStringLiteral(" \\(retrained [^)]*\\)$"));
        const QDate today = QDate::currentDate();
        ModelCandidate model;
        model.weights = result.weights;
        model.id = QString(m_request.modelId).remove(earlierId) + QStringLiteral("_retrained_") +
                   today.toString(QStringLiteral("yyyyMMdd"));
        model.runName = model.id;
        model.name = QString(m_request.modelName).remove(earlierName) +
                     QStringLiteral(" (retrained %1)").arg(QDateTime::currentDateTime().toString(QStringLiteral("d MMM yyyy, HH:mm")));
        model.backend = QStringLiteral("ultralytics");
        model.inputSize = m_request.imageSize;
        model.classes = {QStringLiteral("fish")};
        model.dataset = resultsPath;
        model.confidence = result.confidence;
        model.basedOn = m_request.modelId;
        // Not "f1": models are ranked by that, measured on other footage.
        model.metrics = {{QStringLiteral("project_f1"), result.retrained.f1},
                         {QStringLiteral("project_precision"), result.retrained.precision},
                         {QStringLiteral("project_recall"), result.retrained.recall}};
        QString manifest;
        if (!ModelImporter::import(model, m_request.modelsFolder, &manifest, &error)) {
            stop(QStringLiteral("The new model could not be added to the project: %1").arg(error));
            return;
        }
        result.modelId = QFileInfo(manifest).absoluteDir().dirName();
        result.modelName = model.name;
    }
    result.seenScenes = m_seenScenes;
    result.weights.clear();
    cleanUp();
    m_running = false;
    emit finished(result);
}

}  // namespace aquatrack::application
