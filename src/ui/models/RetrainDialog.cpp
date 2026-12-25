#include "ui/models/RetrainDialog.h"

#include "ui/common/Widgets.h"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QStackedWidget>
#include <QStyle>
#include <QVBoxLayout>

namespace aquatrack::ui {
namespace {

QString counted(int count, const char* one, const char* many)
{
    return QStringLiteral("%1 %2").arg(QLocale::system().toString(count),
                                       QLatin1String(count == 1 ? one : many));
}

QLabel* paragraph(const char* type, QWidget* parent)
{
    auto* label = typedLabel(QString(), type, parent);
    label->setWordWrap(true);
    return label;
}

void setRole(QPushButton* button, const char* role)
{
    button->setProperty("role", role);
    button->style()->unpolish(button);
    button->style()->polish(button);
}

}  // namespace

RetrainDialog::RetrainDialog(QWidget* parent) : QDialog(parent)
{
    setObjectName(QStringLiteral("retrainDialog"));
    setWindowTitle(QStringLiteral("Retrain model"));
    resize(560, 420);
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(24, 24, 24, 24);
    column->setSpacing(16);
    column->addWidget(pageHeader(QStringLiteral("Retrain model"), m_summary, this));
    m_steps = new QStackedWidget(this);
    column->addWidget(m_steps, 1);
    const auto step = [this] {
        auto* page = new QWidget(m_steps);
        page->setProperty("role", "bare");
        auto* layout = new QVBoxLayout(page);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(12);
        m_steps->addWidget(page);
        return layout;
    };
    const auto buttons = [](QVBoxLayout* page, std::initializer_list<QPushButton*> row) {
        page->addStretch();
        auto* line = new QHBoxLayout;
        line->setSpacing(8);
        line->addStretch();
        for (auto* button : row)
            line->addWidget(button);
        page->addLayout(line);
    };

    // ---- Before ------------------------------------------------------------
    auto* setup = step();
    m_failure = paragraph("body", this);
    m_failure->setObjectName(QStringLiteral("retrainFailure"));
    m_failure->setTextInteractionFlags(Qt::TextSelectableByMouse);
    setup->addWidget(m_failure);
    auto* facts = new QGridLayout;
    facts->setHorizontalSpacing(24);
    facts->setVerticalSpacing(8);
    facts->setColumnStretch(1, 1);
    facts->addWidget(typedLabel(QStringLiteral("Starts from"), "dim", this), 0, 0);
    m_detector = paragraph("body", this);
    facts->addWidget(m_detector, 0, 1);
    facts->addWidget(typedLabel(QStringLiteral("Learns from"), "dim", this), 1, 0, Qt::AlignTop);
    m_frames = paragraph("body", this);
    m_frames->setObjectName(QStringLiteral("retrainFrames"));
    facts->addWidget(m_frames, 1, 1);
    setup->addLayout(facts);
    m_advice = paragraph("small", this);
    m_advice->setObjectName(QStringLiteral("retrainAdvice"));
    setup->addWidget(m_advice);
    auto* close = textButton(QStringLiteral("Close"), this, "ghost");
    m_start = textButton(QStringLiteral("Start retraining"), this, "primary");
    m_start->setObjectName(QStringLiteral("retrainStart"));
    buttons(setup, {close, m_start});

    // ---- During ------------------------------------------------------------
    auto* running = step();
    m_stage = paragraph("body", this);
    m_stage->setObjectName(QStringLiteral("retrainStage"));
    running->addWidget(m_stage);
    m_bar = new QProgressBar(this);
    m_bar->setObjectName(QStringLiteral("retrainBar"));
    m_bar->setTextVisible(false);
    m_bar->setFixedHeight(6);
    running->addWidget(m_bar);
    auto* meanwhile = paragraph("small", this);
    meanwhile->setText(QStringLiteral("You can close this window and keep reviewing; progress stays at the "
                                      "bottom right. Detect & track waits until this is done, because both "
                                      "need the graphics card."));
    running->addWidget(meanwhile);
    m_cancel = textButton(QStringLiteral("Stop"), this, "ghost");
    m_cancel->setObjectName(QStringLiteral("retrainCancel"));
    auto* hide = textButton(QStringLiteral("Keep working"), this, "primary");
    buttons(running, {m_cancel, hide});

    // ---- After -------------------------------------------------------------
    auto* outcome = step();
    m_verdict = paragraph("subtitle", this);
    m_verdict->setObjectName(QStringLiteral("retrainVerdict"));
    outcome->addWidget(m_verdict);
    m_reason = paragraph("body", this);
    outcome->addWidget(m_reason);
    auto* table = new QGridLayout;
    table->setHorizontalSpacing(24);
    table->setVerticalSpacing(8);
    table->setColumnStretch(0, 1);
    const QString heads[] = {QStringLiteral("Current"), QStringLiteral("New")};
    for (int at = 0; at < 2; ++at)
        table->addWidget(typedLabel(heads[at], "label", this), 0, at + 1, Qt::AlignRight);
    const QString rows[] = {QStringLiteral("Real fish it found"), QStringLiteral("Its boxes that are fish"),
                            QStringLiteral("Overall score (F1)")};
    for (int row = 0; row < 3; ++row) {
        table->addWidget(typedLabel(rows[row], "body", this), row + 1, 0);
        for (int at = 0; at < 2; ++at) {
            m_scores[row][at] = typedLabel(QString(), "body", this);
            table->addWidget(m_scores[row][at], row + 1, at + 1, Qt::AlignRight);
        }
    }
    outcome->addLayout(table);
    m_basis = paragraph("small", this);
    outcome->addWidget(m_basis);
    m_keep = textButton(QStringLiteral("Keep the current model"), this, "ghost");
    m_use = textButton(QStringLiteral("Use the new model"), this, "primary");
    m_use->setObjectName(QStringLiteral("retrainUse"));
    buttons(outcome, {m_keep, m_use});

    // Enter must not start or stop hours of work by accident.
    for (auto* button : findChildren<QPushButton*>())
        button->setAutoDefault(false);
    for (auto* button : {close, hide, m_keep})
        connect(button, &QPushButton::clicked, this, &QDialog::close);
    connect(m_start, &QPushButton::clicked, this, &RetrainDialog::startRequested);
    connect(m_cancel, &QPushButton::clicked, this, [this] {
        m_cancel->setEnabled(false);
        emit cancelRequested();
    });
    connect(m_use, &QPushButton::clicked, this, [this] {
        emit useRequested(m_modelId);
        this->close();
    });
}

void RetrainDialog::showStep(int step, const QString& summary)
{
    m_summary->setText(summary);
    m_steps->setCurrentIndex(step);
}

void RetrainDialog::showSetup(const Setup& setup)
{
    showStep(0, QStringLiteral("Teach the detector with the frames you marked complete"));
    m_failure->hide();
    m_detector->setText(setup.detector.isEmpty() ? QStringLiteral("No detector chosen") : setup.detector);
    const int frames = setup.trainFrames + setup.testFrames;
    QString text = frames == 0
                       ? QStringLiteral("No complete frames yet")
                       : QStringLiteral("%1 from %2").arg(counted(frames, "complete frame", "complete frames"),
                                                          counted(setup.videos, "video", "videos"));
    if (setup.trainFrames > 0 && setup.testFrames > 0)
        text += QStringLiteral("\n%1 to train on, %2 kept back to test on")
                    .arg(QLocale::system().toString(setup.trainFrames), QLocale::system().toString(setup.testFrames));
    m_frames->setText(text);
    QStringList advice;
    if (!setup.problem.isEmpty()) {
        advice << setup.problem;
    } else {
        if (frames < application::RecommendedRetrainFrames)
            advice << QStringLiteral("This is a small set, so expect little or no improvement. Around %1 frames "
                                     "from many videos is a good start.")
                          .arg(application::RecommendedRetrainFrames);
        advice << QStringLiteral("Both models are then tested on videos the new one has not trained on. Your "
                                 "current model stays in use until you choose the new one.");
    }
    if (!setup.unreachable.isEmpty())
        advice << QStringLiteral("Some frames are left out because their video cannot be opened: %1.")
                      .arg(setup.unreachable.join(QStringLiteral(", ")));
    m_advice->setText(advice.join(QStringLiteral("\n\n")));
    m_start->setEnabled(setup.problem.isEmpty());
}

void RetrainDialog::showProgress(const QString& text, int percent)
{
    if (m_steps->currentIndex() != 1) {
        showStep(1, QStringLiteral("Working in the background"));
        m_cancel->setEnabled(true);
    }
    m_stage->setText(text);
    m_bar->setRange(0, percent < 0 ? 0 : 100);
    if (percent >= 0)
        m_bar->setValue(percent);
}

void RetrainDialog::showFailure(const QString& error)
{
    showStep(0, QStringLiteral("Retraining did not finish"));
    m_failure->setText(error);
    m_failure->show();
}

void RetrainDialog::showResult(const application::RetrainResult& result)
{
    using Verdict = application::RetrainResult::Verdict;
    showStep(2, QStringLiteral("Finished"));
    m_modelId = result.modelId;
    switch (result.verdict) {
    case Verdict::Better:
        m_verdict->setText(result.seenScenes >= result.testVideos && result.testVideos > 0
                               ? QStringLiteral("The new model is better at the places it trained on")
                               : QStringLiteral("The new model is better"));
        m_reason->setText(QStringLiteral("It is saved in Models as \"%1\".").arg(result.modelName));
        break;
    case Verdict::Unclear:
        m_verdict->setText(QStringLiteral("No clear difference"));
        m_reason->setText(QStringLiteral("The gap is small enough to be chance, so keep the current model. The new "
                                         "one is saved in Models. More complete frames, from more videos, are the "
                                         "way to improve it."));
        break;
    case Verdict::Worse:
        m_verdict->setText(QStringLiteral("The new model is worse"));
        m_reason->setText(QStringLiteral("It was not kept, and your current model is unchanged. Mark more frames "
                                         "complete, from more videos, before trying again."));
        break;
    case Verdict::TooFew:
        m_verdict->setText(QStringLiteral("Too few test frames to tell"));
        m_reason->setText(QStringLiteral("The scores below could be chance, so keep the current model. The new one "
                                         "is saved in Models. Complete more frames in several videos to compare "
                                         "them properly."));
        break;
    }
    const auto percent = [](double value) { return QLocale::system().toString(value * 100.0, 'f', 1) + QStringLiteral("%"); };
    const application::DetectorScore* models[] = {&result.current, &result.retrained};
    for (int at = 0; at < 2; ++at) {
        m_scores[0][at]->setText(percent(models[at]->recall));
        m_scores[1][at]->setText(percent(models[at]->precision));
        m_scores[2][at]->setText(percent(models[at]->f1));
    }
    const QString seen =
        result.seenScenes == 0 ? QString()
                               : QStringLiteral("\n\n%1 of the test videos show a place that is also in the training "
                                                "frames, so expect lower scores elsewhere. Complete frames from other "
                                                "places to test that.")
                                     .arg(result.seenScenes >= result.testVideos
                                              ? QStringLiteral("All")
                                              : QLocale::system().toString(result.seenScenes));
    m_basis->setText(QStringLiteral("Tested on %1 with %2, from %3 kept out of this training. If the current model "
                                    "learned from those videos earlier, its scores are flattered.")
                         .arg(counted(result.testFrames, "frame", "frames"),
                              QStringLiteral("%1 fish").arg(QLocale::system().toString(result.testFish)),
                              counted(result.testVideos, "video", "videos")) +
                     seen);
    const bool better = result.verdict == Verdict::Better;
    m_use->setVisible(!result.modelId.isEmpty());
    m_use->setText(better ? QStringLiteral("Use the new model") : QStringLiteral("Use the new model anyway"));
    m_keep->setText(result.modelId.isEmpty() ? QStringLiteral("Close") : QStringLiteral("Keep the current model"));
    setRole(m_use, better ? "primary" : "ghost");
    setRole(m_keep, better ? "ghost" : "primary");
}

}  // namespace aquatrack::ui
