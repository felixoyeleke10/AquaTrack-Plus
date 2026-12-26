#include "ui/review/right/DetectorBar.h"

#include "application/Retraining.h"
#include "ui/AppTheme.h"
#include "ui/common/Glyphs.h"
#include "ui/common/Widgets.h"
#include "ui/common/ContextMenu.h"

#include <QActionGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QResizeEvent>

#include <algorithm>

using namespace aquatrack::ui;

// The run's progress in one line; the whole of it on hover when cut.
class DetectorBar::ElidedText final : public QLabel {
public:
    explicit ElidedText(QWidget* parent) : QLabel(parent)
    {
        setProperty("role", "dim");
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }
    void setFull(const QString& text)
    {
        m_full = text;
        fit();
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QLabel::resizeEvent(event);
        fit();
    }

private:
    void fit()
    {
        const QString shown = fontMetrics().elidedText(m_full, Qt::ElideRight, width());
        setText(shown);
        setToolTip(shown == m_full ? QString() : m_full);
    }
    QString m_full;
};

namespace {

// The detector half of the Detect & track capsule: the model's name and a
// chevron, painted over the capsule's own gradient so the two halves read
// as one control. Lights up while hovered or while its menu is open.
class ModelMenuButton final : public QPushButton {
public:
    using QPushButton::QPushButton;

    [[nodiscard]] QSize sizeHint() const override
    {
        const int name = text().isEmpty() ? 0 : fontMetrics().horizontalAdvance(text()) + 12;
        return {name + 30, QPushButton::sizeHint().height()};
    }
    [[nodiscard]] QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF area = rect();
        const bool open = menu() && menu()->isVisible();
        if (isEnabled() && (underMouse() || isDown() || open)) {
            // Rounded on the capsule's outer side only.
            QPainterPath shape;
            shape.setFillRule(Qt::WindingFill);
            shape.addRoundedRect(area.adjusted(0, 0, -1, 0), 7, 7);
            shape.addRect(area.adjusted(0, 0, -area.width() / 2, 0));
            painter.fillPath(shape, QColor(255, 255, 255, isDown() || open ? 34 : 24));
        }
        const QColor ink = isEnabled() ? QColor(255, 255, 255, underMouse() || open ? 255 : 220)
                                       : palette::TextDisabled;
        if (!text().isEmpty()) {
            painter.setPen(ink);
            painter.setFont(font());
            painter.drawText(area.adjusted(12, 0, -28, 0), Qt::AlignLeft | Qt::AlignVCenter,
                             fontMetrics().elidedText(text(), Qt::ElideRight,
                                                      int(area.width()) - 40));
        }
        // A light chevron rather than the style's solid triangle.
        const QPointF centre(area.right() - 15, area.center().y() + (open ? -1 : 1));
        QPen pen(ink, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        const qreal flip = open ? -1 : 1;
        painter.drawPolyline(QVector<QPointF>{centre + QPointF(-4, -2 * flip),
                                              centre + QPointF(0, 2 * flip),
                                              centre + QPointF(4, -2 * flip)});
    }
};

constexpr int kHeight = 58;

}  // namespace

DetectorBar::DetectorBar(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("detectorBar"));
    setProperty("role", "bare");
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(12, 11, 12, 11);
    column->setSpacing(0);
    // Said here because the count on Retrain is where it is missed.
    m_finishRow = new QWidget(this);
    m_finishRow->setObjectName(QStringLiteral("framesToFinish"));
    m_finishRow->setProperty("role", "bare");
    auto* finish = new QHBoxLayout(m_finishRow);
    finish->setContentsMargins(0, 0, 0, 8);
    finish->setSpacing(8);
    m_finishText = new ElidedText(m_finishRow);
    m_finishText->setObjectName(QStringLiteral("framesToFinishText"));
    finish->addWidget(m_finishText, 1);
    auto* next = textButton(QStringLiteral("Finish them"), m_finishRow);
    next->setObjectName(QStringLiteral("finishFrames"));
    next->setToolTip(QStringLiteral("Go to the next frame you drew on (Shift+F).\nBox any fish still missing, then press F: "
                                    "only then does the frame count for Retrain, because a fish left without a box "
                                    "teaches the detector to miss it."));
    connect(next, &QPushButton::clicked, this, &DetectorBar::finishFramesRequested);
    finish->addWidget(next);
    m_finishRow->hide();
    column->addWidget(m_finishRow);
    m_buttons = new QWidget(this);
    m_buttons->setProperty("role", "bare");
    auto* row = new QHBoxLayout(m_buttons);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(8);
    column->addWidget(m_buttons);

    // Next to detection, since it is how detection gets better.
    m_retrain = textButton(QString(), m_buttons);
    m_retrain->setObjectName(QStringLiteral("retrainModel"));
    setLabelIcon(m_retrain, Glyph::Train, 15, palette::TextSecondary, palette::TextPrimary);
    connect(m_retrain, &QPushButton::clicked, this, &DetectorBar::retrainRequested);
    row->addWidget(m_retrain, 0, Qt::AlignVCenter);
    updateRetrainButton();

    // Detect & track with its detector as one split button: the action on
    // the left, which model runs it on the right.
    auto* split = new QFrame(m_buttons);
    split->setObjectName(QStringLiteral("detectCapsule"));
    m_split = split;
    split->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto* splitRow = new QHBoxLayout(split);
    splitRow->setContentsMargins(0, 0, 0, 0);
    splitRow->setSpacing(0);
    m_analyze = textButton(QStringLiteral("Detect && track"), split);
    m_analyze->setObjectName(QStringLiteral("analyzeMedia"));
    setLabelIcon(m_analyze, Glyph::Sparkle, 15, palette::OnAccent, palette::OnAccent);
    connect(m_analyze, &QPushButton::clicked, this, &DetectorBar::analyzeRequested);
    splitRow->addWidget(m_analyze, 1);
    auto* divider = new QFrame(split);
    divider->setObjectName(QStringLiteral("detectCapsuleDivider"));
    divider->setFixedWidth(1);
    splitRow->addWidget(divider);
    // Which detector Detect & track runs, switchable without leaving Review.
    m_detector = new ModelMenuButton(QString(), split);
    m_detector->setObjectName(QStringLiteral("detectorPicker"));
    m_detector->setCursor(Qt::PointingHandCursor);
    m_detector->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    auto* menu = new QMenu(m_detector);
    aquatrack::ui::roundMenu(menu);
    connect(menu, &QMenu::aboutToShow, m_detector, qOverload<>(&QWidget::update));
    connect(menu, &QMenu::aboutToHide, m_detector, qOverload<>(&QWidget::update));
    m_detector->setMenu(menu);
    splitRow->addWidget(m_detector);
    splitRow->setAlignment(divider, Qt::AlignVCenter);
    divider->setFixedHeight(18);
    row->addWidget(split, 1, Qt::AlignVCenter);
    setDetectorChoices({}, {}, false);
    setMediaOpen(false);

    // While the detector runs its progress takes the buttons' place.
    m_progressRow = new QWidget(this);
    m_progressRow->setProperty("role", "bare");
    auto* progressLayout = new QHBoxLayout(m_progressRow);
    progressLayout->setContentsMargins(0, 0, 0, 0);
    progressLayout->setSpacing(12);
    auto* facts = new QVBoxLayout;
    facts->setSpacing(6);
    m_progressText = new ElidedText(m_progressRow);
    m_progress = new QProgressBar(m_progressRow);
    m_progress->setObjectName(QStringLiteral("analysisProgress"));
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(6);
    facts->addStretch(1);
    facts->addWidget(m_progressText);
    facts->addWidget(m_progress);
    facts->addStretch(1);
    progressLayout->addLayout(facts, 1);
    auto* cancel = textButton(QStringLiteral("Cancel"), m_progressRow);
    cancel->setObjectName(QStringLiteral("cancelAnalysis"));
    connect(cancel, &QPushButton::clicked, this, &DetectorBar::analysisCancelRequested);
    progressLayout->addWidget(cancel, 0, Qt::AlignVCenter);
    m_progressRow->hide();
    column->addWidget(m_progressRow);
    // Swapping the two rows must not move the sections above.
    setFixedHeight(kHeight);
}

void DetectorBar::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.fillRect(0, 0, width(), 1, palette::LineSoft);
}

void DetectorBar::setDetectorChoices(const QVector<DetectorOption>& options,
                                     const QString& current, bool forProject)
{
    QMenu* menu = m_detector->menu();
    menu->clear();
    if (m_detectorGroup)
        m_detectorGroup->deleteLater();
    m_detectorGroup = new QActionGroup(menu);
    m_detectorCurrent = current;
    m_detectorName.clear();

    menu->addSection(forProject ? QStringLiteral("Detector for this project")
                                : QStringLiteral("Detector"));
    for (const auto& option : options) {
        QAction* action = menu->addAction(QString(option.name).replace(QLatin1Char('&'), QStringLiteral("&&")));
        action->setCheckable(true);
        action->setChecked(option.id == current);
        action->setToolTip(option.id);
        m_detectorGroup->addAction(action);
        if (option.id == current)
            m_detectorName = option.name;
        connect(action, &QAction::triggered, this, [this, id = option.id] {
            if (id != m_detectorCurrent)
                emit detectorChosen(id);
        });
    }
    if (options.isEmpty())
        menu->addAction(QStringLiteral("No usable detectors in the registry"))->setEnabled(false);
    menu->addSeparator();
    menu->addAction(options.isEmpty() ? QStringLiteral("Import models...")
                                      : QStringLiteral("Manage models..."),
                    this, &DetectorBar::manageModelsRequested);

    // The bar has no room for the name, so both halves tell it on hover.
    const bool ready = !m_detectorName.isEmpty();
    const QString none = options.isEmpty()
        ? QStringLiteral("Import a fish detector on the Models page to run Detect & track")
        : QStringLiteral("Choose a detector with the arrow first");
    m_analyze->setToolTip(ready ? QStringLiteral("Find and track the fish with %1").arg(m_detectorName) : none);
    m_detector->setToolTip(ready ? QStringLiteral("Detector: %1%2. Click to switch.")
                                       .arg(m_detectorName, forProject ? QStringLiteral(" (this project)")
                                                                       : QString())
                                 : none);
}

void DetectorBar::setTrainingReady(int frames)
{
    m_trainingFrames = frames;
    updateRetrainButton();
}

void DetectorBar::setFramesToFinish(int frames)
{
    m_finishText->setFull(frames == 1 ? QStringLiteral("1 frame you drew on isn't counted yet")
                                      : QStringLiteral("%1 frames you drew on aren't counted yet")
                                            .arg(QLocale::system().toString(frames)));
    m_finishRow->setVisible(frames > 0);
    setFixedHeight(kHeight + (frames > 0 ? m_finishRow->sizeHint().height() : 0));
}

void DetectorBar::setRetraining(std::optional<int> percent)
{
    m_retraining = percent;
    updateRetrainButton();
}

void DetectorBar::updateRetrainButton()
{
    const int needed = aquatrack::application::MinimumRetrainFrames;
    QString text = QStringLiteral("Retrain");
    QString tip = QStringLiteral("Teach the detector with your %1 complete frames, and see whether it got better")
                      .arg(m_trainingFrames);
    if (m_retraining) {
        text = QStringLiteral("Retraining");
        if (*m_retraining >= 0)
            text += QStringLiteral(" %1%").arg(*m_retraining);
        tip = QStringLiteral("The detector is being retrained. Click to see how far it is, or to stop it.");
    } else if (m_trainingFrames < needed) {
        text += QStringLiteral("  %1/%2").arg(m_trainingFrames).arg(needed);
        tip = QStringLiteral("Retrain: teach the detector with frames you have checked.\n%1 of the %2 it needs are "
                             "complete: box every fish in a frame, then press F.")
                  .arg(m_trainingFrames)
                  .arg(needed);
    }
    m_retrain->setText(text);
    m_retrain->setToolTip(tip);
}

void DetectorBar::setMediaOpen(bool open)
{
    m_mediaOpen = open;
    // One capsule: both halves enable together.
    for (QWidget* part : {static_cast<QWidget*>(m_analyze), static_cast<QWidget*>(m_detector), m_split})
        part->setEnabled(open && !m_analysisRunning);
}

void DetectorBar::setAnalysisRunning(bool running)
{
    m_analysisRunning = running;
    m_buttons->setVisible(!running);
    m_progressRow->setVisible(running);
    setMediaOpen(m_mediaOpen);
    if (running)
        setAnalysisProgress(0, 0, QStringLiteral("Starting the detector..."));
}

void DetectorBar::setAnalysisProgress(int done, int total, const QString& text)
{
    if (total > 0) {
        m_progress->setRange(0, total);
        m_progress->setValue(std::clamp(done, 0, total));
    } else {
        m_progress->setRange(0, 0);  // busy indicator
    }
    m_progressText->setFull(text);
}
