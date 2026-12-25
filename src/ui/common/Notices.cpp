#include "ui/common/Notices.h"

#include "ui/AppTheme.h"
#include "ui/common/Glyphs.h"
#include "ui/common/Widgets.h"

#include <QCoreApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace aquatrack::ui {
namespace {

constexpr int kKept = 100;         // notices and jobs remembered
constexpr int kToastWidth = 380;
constexpr int kToastsShown = 3;
constexpr int kLongText = 260;     // beyond this a toast shows the start

QColor kindInk(NoticeKind kind)
{
    switch (kind) {
    case NoticeKind::Success: return palette::Success;
    case NoticeKind::Warning: return palette::Warning;
    case NoticeKind::Error:   return palette::Danger;
    case NoticeKind::Info:    break;
    }
    return palette::AccentHover;
}

Glyph kindGlyph(NoticeKind kind)
{
    switch (kind) {
    case NoticeKind::Success: return Glyph::Accept;
    case NoticeKind::Warning:
    case NoticeKind::Error:   return Glyph::Alert;
    case NoticeKind::Info:    break;
    }
    return Glyph::Help;
}

// What to do next, for problems whose own message stops at what went wrong.
QString nextStepFor(const QString& title)
{
    static const QHash<QString, QString> steps{
        {QStringLiteral("Could not save project"),
         QStringLiteral("Check that the project folder is not read-only or on a disconnected drive, then save again.")},
        {QStringLiteral("Could not save annotations"),
         QStringLiteral("Check free disk space and that no other program has the project open, then press Ctrl+S.")},
        {QStringLiteral("Observation storage failed"),
         QStringLiteral("Check free disk space and that the project folder can be written to.")},
        {QStringLiteral("Could not open project"),
         QStringLiteral("Check that the file has not been moved, or open another project from the Dashboard.")},
        {QStringLiteral("Could not open observation store"),
         QStringLiteral("Restore observations.json from a backup, or open another project.")},
        {QStringLiteral("Could not open annotations"),
         QStringLiteral("Editing is off for this media so nothing is overwritten. Restore observations.json from a backup.")},
        {QStringLiteral("Export failed"),
         QStringLiteral("Close the file if it is open in another program, or choose another folder.")},
        {QStringLiteral("Snapshot failed"), QStringLiteral("Choose a folder you can write to and try again.")},
        {QStringLiteral("Could not copy media"),
         QStringLiteral("Check free disk space, or add the media again and choose Link in place.")},
        {QStringLiteral("Detection failed"),
         QStringLiteral("The log under the video has the details. Check Settings > Environment if Python is the problem.")},
        {QStringLiteral("Python not found"),
         QStringLiteral("Choose the Python program in Settings > Environment.")},
        {QStringLiteral("Review error"),
         QStringLiteral("Check that the file still exists and plays elsewhere, then open it again.")},
        {QStringLiteral("Could not remove media"), QStringLiteral("Save the project and try again.")},
        {QStringLiteral("Could not create project"),
         QStringLiteral("Choose a folder you can write to, such as Documents.")},
        {QStringLiteral("Could not load detections"), QStringLiteral("Run Detect & track again.")},
        {QStringLiteral("Could not import annotations"),
         QStringLiteral("Choose a MOTChallenge gt.txt or a COCO tracking JSON made for this media.")},
    };
    return steps.value(title);
}

QLabel* wrapped(const QString& text, const char* type, QWidget* parent)
{
    auto* label = typedLabel(text, type, parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}

QString timeText(const QDateTime& at)
{
    return QLocale::system().toString(at.time(), QLocale::ShortFormat);
}

QString durationText(qint64 seconds)
{
    if (seconds < 60)
        return QStringLiteral("%1 s").arg(seconds);
    if (seconds < 3600)
        return QStringLiteral("%1 min %2 s").arg(seconds / 60).arg(seconds % 60);
    return QStringLiteral("%1 h %2 min").arg(seconds / 3600).arg(seconds % 3600 / 60);
}

}  // namespace

// ---------------------------------------------------------- NoticeCenter

NoticeCenter& NoticeCenter::instance()
{
    static NoticeCenter center;
    return center;
}

void NoticeCenter::post(Notice notice)
{
    notice.at = QDateTime::currentDateTime();
    notice.id = m_nextId++;
    if (notice.next.isEmpty())
        notice.next = nextStepFor(notice.title);
    if (notice.kind == NoticeKind::Error && !m_jobs.isEmpty() && m_jobs.first().ended.isNull())
        m_jobs.first().failed = true;
    m_notices.prepend(notice);
    while (m_notices.size() > kKept)
        m_notices.removeLast();
    emit posted(notice);
    emit changed();
}

void NoticeCenter::retire(const QString& tag)
{
    bool any = false;
    for (auto& notice : m_notices)
        if (notice.tag == tag && notice.action) {
            notice.action = nullptr;
            any = true;
        }
    if (any) {
        emit retired(tag);
        emit changed();
    }
}

void NoticeCenter::setJob(const QString& text, int percent)
{
    const bool running = !m_jobs.isEmpty() && m_jobs.first().ended.isNull();
    if (text.isEmpty()) {
        if (!running)
            return;
        auto& job = m_jobs.first();
        job.ended = QDateTime::currentDateTime();
        if (job.started.msecsTo(job.ended) < 2000)
            m_jobs.removeFirst();
        while (m_jobs.size() > kKept)
            m_jobs.removeLast();
        emit changed();
        return;
    }
    if (!running) {
        Job job;
        job.started = QDateTime::currentDateTime();
        m_jobs.prepend(job);
    }
    m_jobs.first().text = text;
    m_jobs.first().percent = percent;
    emit changed();
}

void NoticeCenter::clear()
{
    m_notices.clear();
    m_jobs.erase(std::remove_if(m_jobs.begin(), m_jobs.end(),
                                [](const Job& job) { return !job.ended.isNull(); }),
                 m_jobs.end());
    emit changed();
}

namespace notify {

void warning(QObject* owner, const QString& title, const QString& text)
{
    Notice notice;
    // "Could not ..." and "... failed" are errors: they stay until read.
    notice.kind = title.startsWith(QStringLiteral("Could not")) ||
                          title.contains(QStringLiteral("failed")) || title.contains(QStringLiteral("error"))
                      ? NoticeKind::Error
                      : NoticeKind::Warning;
    notice.title = title;
    notice.text = text;
    notice.owner = owner;
    NoticeCenter::instance().post(std::move(notice));
}

void information(QObject* owner, const QString& title, const QString& text)
{
    Notice notice;
    notice.title = title;
    notice.text = text;
    notice.owner = owner;
    NoticeCenter::instance().post(std::move(notice));
}

void success(QObject* owner, const QString& title, const QString& text)
{
    Notice notice;
    notice.kind = NoticeKind::Success;
    notice.title = title;
    notice.text = text;
    notice.owner = owner;
    NoticeCenter::instance().post(std::move(notice));
}

void offer(QObject* owner, NoticeKind kind, const QString& title, const QString& text,
           const QString& actionText, std::function<void()> action, const QString& tag)
{
    Notice notice;
    notice.kind = kind;
    notice.title = title;
    notice.text = text;
    notice.actionText = actionText;
    notice.action = std::move(action);
    notice.owner = owner;
    notice.tag = tag;
    NoticeCenter::instance().post(std::move(notice));
}

}  // namespace notify

// ------------------------------------------------------------- ToastHost

ToastHost::ToastHost(QWidget* parent, int bottomMargin)
    : QWidget(parent), m_bottomMargin(bottomMargin)
{
    setObjectName(QStringLiteral("toastHost"));
    setAttribute(Qt::WA_NoSystemBackground);
    m_column = new QVBoxLayout(this);
    m_column->setContentsMargins(0, 0, 0, 0);
    m_column->setSpacing(8);
    m_column->addStretch();
    parent->installEventFilter(this);
    connect(&NoticeCenter::instance(), &NoticeCenter::posted, this, &ToastHost::show);
    connect(&NoticeCenter::instance(), &NoticeCenter::retired, this, [this](const QString& tag) {
        for (auto* toast : findChildren<QFrame*>(QStringLiteral("toast"), Qt::FindDirectChildrenOnly))
            if (toast->property("tag").toString() == tag) {
                toast->hide();
                toast->deleteLater();
            }
        QTimer::singleShot(0, this, &ToastHost::place);
    });
    QWidget::hide();
}

void ToastHost::show(const Notice& notice)
{
    auto toasts = findChildren<QFrame*>(QStringLiteral("toast"), Qt::FindDirectChildrenOnly);
    while (toasts.size() >= kToastsShown)
        delete toasts.takeFirst();

    auto* toast = new QFrame(this);
    toast->setObjectName(QStringLiteral("toast"));
    toast->setProperty("role", "toast");
    toast->setProperty("tag", notice.tag);
    toast->setFixedWidth(kToastWidth);
    toast->setAccessibleName(notice.title);
    toast->setAccessibleDescription(notice.text);
    auto* row = new QHBoxLayout(toast);
    row->setContentsMargins(12, 12, 8, 12);
    row->setSpacing(12);
    auto* icon = new QLabel(toast);
    icon->setPixmap(glyphPixmap(kindGlyph(notice.kind), 18, kindInk(notice.kind)));
    row->addWidget(icon, 0, Qt::AlignTop);
    auto* words = new QVBoxLayout;
    words->setSpacing(4);
    auto* title = wrapped(notice.title, "reviewTitle", toast);
    title->setObjectName(QStringLiteral("toastTitle"));
    words->addWidget(title);
    if (!notice.text.isEmpty()) {
        const bool cut = notice.text.size() > kLongText;
        words->addWidget(wrapped(cut ? notice.text.left(kLongText).trimmed() +
                                           QStringLiteral("…  (all of it under the bell)")
                                     : notice.text,
                                 "small", toast));
    }
    if (!notice.next.isEmpty())
        words->addWidget(wrapped(notice.next, "dim", toast));
    if (notice.action) {
        auto* act = textButton(notice.actionText, toast);
        act->setObjectName(QStringLiteral("toastAction"));
        connect(act, &QPushButton::clicked, toast, [this, toast, notice] {
            toast->hide();
            toast->deleteLater();
            QTimer::singleShot(0, this, &ToastHost::place);
            if (notice.owner)
                notice.action();
        });
        words->addWidget(act, 0, Qt::AlignLeft);
    }
    row->addLayout(words, 1);
    auto* close = iconButton(Glyph::Close, QStringLiteral("Close"), toast, "ghost", 12);
    close->setObjectName(QStringLiteral("toastClose"));
    close->setAccessibleName(QStringLiteral("Close this message"));
    connect(close, &QPushButton::clicked, toast, [this, toast] {
        toast->hide();
        toast->deleteLater();
        QTimer::singleShot(0, this, &ToastHost::place);
    });
    row->addWidget(close, 0, Qt::AlignTop);
    m_column->addWidget(toast);

    if (notice.kind != NoticeKind::Error) {
        // Long enough to read; the pointer over it holds it open.
        const int words100 = int(notice.text.size() + notice.next.size()) * 40;
        auto* timer = new QTimer(toast);
        timer->setSingleShot(true);
        timer->setInterval(std::clamp(5000 + words100, 6000, 20000));
        connect(timer, &QTimer::timeout, toast, [this, toast, timer] {
            if (toast->underMouse()) {
                timer->start(2000);
                return;
            }
            toast->deleteLater();
            QTimer::singleShot(0, this, &ToastHost::place);
        });
        timer->start();
    }
    toast->show();
    place();
}

void ToastHost::place()
{
    auto toasts = findChildren<QFrame*>(QStringLiteral("toast"), Qt::FindDirectChildrenOnly);
    toasts.removeIf([](const QFrame* toast) { return toast->isHidden(); });  // on its way out
    if (toasts.isEmpty()) {
        QWidget::hide();
        return;
    }
    m_column->activate();
    int height = 0;
    for (auto* toast : toasts)
        height += toast->layout()->heightForWidth(kToastWidth) + m_column->spacing();
    auto* area = parentWidget();
    height = std::min(height, area->height() - m_bottomMargin - 16);
    setGeometry(area->width() - kToastWidth - 24, area->height() - m_bottomMargin - 16 - height,
                kToastWidth, height);
    QWidget::show();
    raise();
}

bool ToastHost::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == parentWidget() && event->type() == QEvent::Resize)
        place();
    return QWidget::eventFilter(watched, event);
}

// -------------------------------------------------------- ActivityCentre

ActivityCentre::ActivityCentre(QWidget* parent) : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint)
{
    setObjectName(QStringLiteral("activityCentre"));
    setProperty("role", "popup");
    setFixedWidth(440);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(16, 12, 8, 12);
    outer->setSpacing(8);
    auto* head = new QHBoxLayout;
    head->addWidget(typedLabel(QStringLiteral("Activity"), "subtitle", this));
    head->addStretch();
    auto* clear = textButton(QStringLiteral("Clear"), this, "ghost");
    connect(clear, &QPushButton::clicked, &NoticeCenter::instance(), &NoticeCenter::clear);
    head->addWidget(clear);
    outer->addLayout(head);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* host = new QWidget(scroll);
    m_list = new QVBoxLayout(host);
    m_list->setContentsMargins(0, 0, 8, 0);
    m_list->setSpacing(8);
    scroll->setWidget(host);
    outer->addWidget(scroll, 1);
    connect(&NoticeCenter::instance(), &NoticeCenter::changed, this, [this] {
        if (isVisible())
            rebuild();
    });
}

void ActivityCentre::setProblems(const QStringList& problems)
{
    m_problems = problems;
    if (isVisible())
        rebuild();
}

void ActivityCentre::rebuild()
{
    while (QLayoutItem* item = m_list->takeAt(0)) {
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }
    QWidget* host = m_list->parentWidget();
    const auto heading = [&](const QString& text) { m_list->addWidget(sectionLabel(text, host)); };
    const auto line = [&](Glyph glyph, const QColor& ink, const QString& title, const QString& text,
                          const QString& when) {
        auto* row = new QWidget(host);
        row->setProperty("role", "bare");
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 4, 0, 4);
        layout->setSpacing(12);
        auto* icon = new QLabel(row);
        icon->setPixmap(glyphPixmap(glyph, 16, ink));
        layout->addWidget(icon, 0, Qt::AlignTop);
        auto* words = new QVBoxLayout;
        words->setSpacing(4);
        words->addWidget(wrapped(title, "body", row));
        if (!text.isEmpty()) {
            auto* detail = wrapped(text, "small", row);
            detail->setTextInteractionFlags(Qt::TextSelectableByMouse);
            words->addWidget(detail);
        }
        layout->addLayout(words, 1);
        layout->addWidget(typedLabel(when, "dim", row), 0, Qt::AlignTop);
        m_list->addWidget(row);
        return words;
    };

    const auto& center = NoticeCenter::instance();
    const auto& jobs = center.jobs();
    if (!jobs.isEmpty() && jobs.first().ended.isNull()) {
        heading(QStringLiteral("Running"));
        const auto& job = jobs.first();
        auto* words = line(Glyph::Events, palette::AccentHover, job.text, {}, timeText(job.started));
        auto* bar = new QProgressBar(host);
        bar->setTextVisible(false);
        bar->setFixedHeight(4);
        bar->setRange(0, job.percent < 0 ? 0 : 100);
        bar->setValue(std::max(0, job.percent));
        words->addWidget(bar);
    }
    if (!m_problems.isEmpty()) {
        heading(QStringLiteral("Needs attention"));
        for (const auto& problem : m_problems)
            line(Glyph::Alert, palette::Warning, problem, {}, {});
    }
    // Notices and finished jobs together, newest first.
    struct Past {
        QDateTime at;
        const Notice* notice;
        const Job* job;
    };
    QList<Past> past;
    for (const auto& notice : center.notices())
        past.append({notice.at, &notice, nullptr});
    for (const auto& job : jobs)
        if (!job.ended.isNull())
            past.append({job.ended, nullptr, &job});
    std::stable_sort(past.begin(), past.end(),
                     [](const Past& left, const Past& right) { return left.at > right.at; });
    if (!past.isEmpty())
        heading(QStringLiteral("Earlier"));
    for (const auto& item : std::as_const(past)) {
        if (item.job) {
            const auto took = durationText(item.job->started.secsTo(item.job->ended));
            line(item.job->failed ? Glyph::Alert : Glyph::Events,
                 item.job->failed ? palette::Danger : palette::TextDim, item.job->text,
                 item.job->failed ? QStringLiteral("Stopped by an error after %1").arg(took)
                                  : QStringLiteral("Ended after %1").arg(took),
                 timeText(item.at));
            continue;
        }
        QString text = item.notice->text;
        if (!item.notice->next.isEmpty())
            text += (text.isEmpty() ? QString() : QStringLiteral("\n")) + item.notice->next;
        line(kindGlyph(item.notice->kind), kindInk(item.notice->kind), item.notice->title, text,
             timeText(item.at));
    }
    if (m_list->count() == 0)
        m_list->addWidget(wrapped(QStringLiteral("Nothing to report. Detection runs, exports and "
                                                 "messages are listed here as they happen."),
                                  "dim", host));
    m_list->addStretch();
}

void ActivityCentre::popUpUnder(QWidget* anchor)
{
    rebuild();
    m_list->activate();
    auto* window = anchor->window();
    const int room = std::max(240, window->height() - 140);
    setFixedHeight(std::min(room, std::max(160, m_list->parentWidget()->sizeHint().height() + 80)));
    QPoint corner = anchor->mapToGlobal(QPoint(anchor->width(), anchor->height() + 8));
    corner.rx() -= width();
    if (const auto* screen = anchor->screen())
        corner.setX(std::clamp(corner.x(), screen->availableGeometry().left() + 8,
                               std::max(screen->availableGeometry().left() + 8,
                                        screen->availableGeometry().right() - width() - 8)));
    move(corner);
    show();
}

}  // namespace aquatrack::ui
