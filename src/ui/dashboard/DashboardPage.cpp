#include "ui/dashboard/DashboardPage.h"

#include "application/ReviewSession.h"
#include "data/ProjectFileStore.h"
#include "data/media/MediaSource.h"
#include "data/media/ThumbnailCache.h"
#include "ui/AppTheme.h"
#include "ui/common/Glyphs.h"
#include "ui/common/Widgets.h"
#include "ui/dashboard/DashboardCards.h"
#include "ui/common/ContextMenu.h"

#include <QCollator>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHash>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QSignalBlocker>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <tuple>

using namespace aquatrack::ui;
using namespace aquatrack::ui::dashboard;
using aquatrack::application::MediaProgress;
using aquatrack::application::ClipProgress;
using aquatrack::application::ProjectSummary;

namespace {

constexpr int kPosterWidth = 480;
constexpr int kResumeWidth = 640;
constexpr int kHeroFrames = 5;

// A layout-only container. Plain QWidgets otherwise take the canvas colour
// from the application sheet.
QWidget* bare(QWidget* parent)
{
    auto* widget = new QWidget(parent);
    widget->setProperty("role", "bare");
    return widget;
}

// A page that scrolls when the window is short, with the page margins.
QScrollArea* scrollPage(QWidget* parent, QVBoxLayout*& body, QWidget*& content)
{
    auto* scroll = new QScrollArea(parent);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    content = bare(scroll);
    scroll->setWidget(content);
    body = new QVBoxLayout(content);
    body->setContentsMargins(24, 24, 24, 24);
    body->setSpacing(24);
    return scroll;
}

bool isSequence(const QString& path);

QLabel* eyebrow(const QString& text, QWidget* parent, bool accent = false)
{
    auto* label = sectionLabel(text, parent);
    if (accent)
        label->setStyleSheet(QStringLiteral("color:%1").arg(palette::AccentHover.name()));
    return label;
}

QPushButton* ghost(const QString& text, Glyph glyph, QWidget* parent)
{
    auto* button = textButton(text, parent, "ghost");
    setLabelIcon(button, glyph, 15, palette::TextSecondary, palette::TextPrimary);
    return button;
}

QPushButton* primary(const QString& text, Glyph glyph, QWidget* parent)
{
    auto* button = textButton(text, parent, "primary");
    setLabelIcon(button, glyph, 15, palette::OnAccent, palette::OnAccent);
    return button;
}

// "19 h ago", "yesterday", "12 Mar 2026".
QString ago(const QDateTime& when)
{
    const qint64 seconds = when.secsTo(QDateTime::currentDateTime());
    if (seconds < 60)
        return QStringLiteral("just now");
    if (seconds < 3600)
        return QStringLiteral("%1 min ago").arg(seconds / 60);
    if (seconds < 86400)
        return QStringLiteral("%1 h ago").arg(seconds / 3600);
    const qint64 days = when.date().daysTo(QDate::currentDate());
    if (days <= 1)
        return QStringLiteral("yesterday");
    if (days < 14)
        return QStringLiteral("%1 days ago").arg(days);
    return QLocale::system().toString(when.date(), QStringLiteral("d MMM yyyy"));
}

QString duration(qint64 milliseconds)
{
    const qint64 total = milliseconds / 1000;
    const qint64 hours = total / 3600;
    const qint64 minutes = (total / 60) % 60;
    const qint64 seconds = total % 60;
    return hours > 0 ? QStringLiteral("%1:%2:%3")
                           .arg(hours)
                           .arg(minutes, 2, 10, QLatin1Char('0'))
                           .arg(seconds, 2, 10, QLatin1Char('0'))
                     : QStringLiteral("%1:%2").arg(minutes).arg(seconds, 2, 10, QLatin1Char('0'));
}

QString count(int value, const QString& one, const QString& many)
{
    return QStringLiteral("%1 %2").arg(QLocale::system().toString(value), value == 1 ? one : many);
}

// Rounded down, as on the Review page: 100% means nothing is left.
QString checkedPercent(int checked, int boxes)
{
    return QStringLiteral("%1% checked").arg(boxes > 0 ? qint64(checked) * 100 / boxes : 0);
}

QString watchedPercent(int watched, int frames)
{
    return QStringLiteral("%1% watched").arg(frames > 0 ? qint64(watched) * 100 / frames : 0);
}

// The last two folders identify a project; the full path is the tooltip.
QString shortLocation(const QFileInfo& info)
{
    const auto segments = info.absolutePath().split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (segments.size() <= 2)
        return QDir::toNativeSeparators(info.absolutePath());
    return QDir::toNativeSeparators(QStringLiteral(".../%1").arg(
        QStringList(segments.mid(segments.size() - 2)).join(QLatin1Char('/'))));
}

bool samePath(const QString& left, const QString& right)
{
    if (left.isEmpty() || right.isEmpty())
        return false;
    return QDir::cleanPath(QFileInfo(left).absoluteFilePath())
               .compare(QDir::cleanPath(QFileInfo(right).absoluteFilePath()), Qt::CaseInsensitive) == 0;
}

// Where each project is, in a few words. Copies of one project often end in
// the same folders, so those with the same name and ending are told apart by
// the folders where they differ: "C:\\...\\backup\\..." and "D:\\...\\surveys\\...".
QStringList projectLocations(const QStringList& paths)
{
    QStringList labels;
    QStringList keys;
    for (const auto& path : paths) {
        const QFileInfo info(path);
        labels << shortLocation(info);
        keys << (info.completeBaseName() + QLatin1Char('\n') + labels.last()).toCaseFolded();
    }
    const auto same = [](const QString& a, const QString& b) { return a.compare(b, Qt::CaseInsensitive) == 0; };
    for (qsizetype first = 0; first < paths.size(); ++first) {
        if (keys.indexOf(keys.at(first)) != first || keys.count(keys.at(first)) < 2)
            continue;
        QVector<qsizetype> group;
        QVector<QStringList> folders;
        for (qsizetype at = first; at < paths.size(); ++at)
            if (keys.at(at) == keys.at(first)) {
                group << at;
                folders << QDir::cleanPath(QFileInfo(paths.at(at)).absolutePath()).split(QLatin1Char('/'), Qt::SkipEmptyParts);
            }
        // The ending they all share says nothing.
        const auto shareEnding = [&] {
            return std::all_of(folders.cbegin(), folders.cend(), [&](const QStringList& one) {
                return one.size() > 2 && same(one.last(), folders.first().last());
            });
        };
        while (shareEnding())
            for (auto& one : folders)
                one.removeLast();
        for (qsizetype at = 0; at < group.size(); ++at) {
            const auto& mine = folders.at(at);
            const auto ending = [](const QStringList& of, qsizetype length) {
                return of.mid(std::max<qsizetype>(1, of.size() - length)).join(QLatin1Char('/'));
            };
            // As few folders as set it apart from every other copy.
            qsizetype length = 1;
            const auto alone = [&] {
                for (qsizetype other = 0; other < folders.size(); ++other)
                    if (other != at && same(mine.first(), folders.at(other).first()) &&
                        same(ending(mine, length), ending(folders.at(other), length)))
                        return false;
                return true;
            };
            while (length < mine.size() - 1 && !alone())
                ++length;
            const QString between = mine.size() - 1 > length ? QStringLiteral("/.../") : QStringLiteral("/");
            labels[group.at(at)] = QDir::toNativeSeparators(mine.first() + between + ending(mine, length) + QStringLiteral("/..."));
        }
    }
    return labels;
}

QListWidgetItem* itemForPath(QListWidget* list, const QString& path)
{
    for (int i = 0; i < list->count(); ++i)
        if (samePath(list->item(i)->data(PathRole).toString(), path))
            return list->item(i);
    return nullptr;
}

QString mediaName(const QString& path)
{
    const QString name = aquatrack::media::MediaSource::reviewIdFor(path);
    return name.isEmpty() ? QFileInfo(path).completeBaseName() : name;
}

// A figure in the progress card: value over caption, no box of its own.
// With `note`, a dim line under the caption (e.g. how many are verified).
QLabel* figure(QGridLayout* grid, int column, const QString& caption, QWidget* parent,
               QLabel** note = nullptr)
{
    auto* value = typedLabel(QStringLiteral("\u2014"), "subtitle", parent);
    grid->addWidget(value, 0, column);
    grid->addWidget(typedLabel(caption, "dim", parent), 1, column);
    if (note) {
        *note = typedLabel(QString(), "dim", parent);
        grid->addWidget(*note, 2, column);
    }
    return value;
}

}  // namespace

// ------------------------------------------------------------------ Page

DashboardPage::DashboardPage(QWidget* parent) : QWidget(parent)
{
    m_pool.setMaxThreadCount(2);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    m_modes = new QStackedWidget(this);
    m_modes->setProperty("role", "bare");
    m_modes->addWidget(buildBrowser());
    m_modes->addWidget(buildOverview());
    outer->addWidget(m_modes);

    setProject(QString(), QString(), {}, QString(), false);
    setRecentProjects({});
}

DashboardPage::~DashboardPage()
{
    // Queued thumbnails would only be thrown away; let running ones finish.
    m_pool.clear();
    m_pool.waitForDone();
}

// --------------------------------------------------------------- Browser

QWidget* DashboardPage::buildBrowser()
{
    QVBoxLayout* body = nullptr;
    QWidget* content = nullptr;
    auto* scroll = scrollPage(this, body, content);


    m_backToProject = ghost(QStringLiteral("Back to project"), Glyph::Dashboard, content);
    connect(m_backToProject, &QPushButton::clicked, this, [this] {
        m_browsing = false;
        showMode();
    });
    // (New and Open project are the command bar's and the File menu's.)

    // Quieter ways in that do not need a project.
    auto* tools = new QHBoxLayout;
    tools->setContentsMargins(0, 0, 0, 0);
    tools->setSpacing(4);
    auto* openMedia = ghost(QStringLiteral("Open a video without a project"), Glyph::Video, content);
    openMedia->setToolTip(QStringLiteral("Review a video or sequence folder without a project"));
    connect(openMedia, &QPushButton::clicked, this, &DashboardPage::openSequenceRequested);
    auto* scanDatasets = ghost(QStringLiteral("Browse training data"), Glyph::Datasets, content);
    connect(scanDatasets, &QPushButton::clicked, this, &DashboardPage::scanDatasetsRequested);
    auto* scanModels = ghost(QStringLiteral("Find models"), Glyph::Models, content);
    connect(scanModels, &QPushButton::clicked, this, &DashboardPage::scanModelsRequested);
    tools->addWidget(openMedia);
    tools->addWidget(scanDatasets);
    tools->addWidget(scanModels);
    tools->addStretch();
    m_clearMissing = ghost(QStringLiteral("Clear missing"), Glyph::Alert, content);
    m_clearMissing->setObjectName(QStringLiteral("clearMissingRecent"));
    m_clearMissing->setToolTip(QStringLiteral("Remove projects that can no longer be found"));
    connect(m_clearMissing, &QPushButton::clicked, this,
            &DashboardPage::clearMissingRecentRequested);
    tools->addWidget(m_clearMissing);
    tools->addWidget(m_backToProject);
    body->addLayout(tools);

    m_recent = new CardGrid(260, ProjectCardDelegate::TextHeight, content);
    m_recent->setObjectName(QStringLiteral("recentProjects"));
    m_recent->setAccessibleName(QStringLiteral("Recent projects"));
    m_recent->setItemDelegate(new ProjectCardDelegate(m_recent));
    // One click opens, like any launcher. Opening moves the project to the
    // front and rebuilds the grid, so the mouse's double-click activation is
    // ignored: it would land on whichever card slid under the pointer.
    // Enter still activates from the keyboard.
    connect(m_recent, &QListWidget::itemClicked, this, &DashboardPage::openRecentItem);
    connect(m_recent, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
        if (QGuiApplication::mouseButtons() == Qt::NoButton)
            openRecentItem(item);
    });
    setContextMenu(
        m_recent,
        [this](QMenu& menu, const QModelIndex& index) {
            if (!index.isValid())
                return;
            const QString path = index.data(PathRole).toString();
            const bool exists = QFileInfo::exists(path);
            menu.addAction(exists ? QStringLiteral("Open") : QStringLiteral("Locate…"), this,
                           [this, path] { emit recentProjectActivated(path); });
            menu.addAction(QStringLiteral("Show in folder"), this, [path] { showInFolder(path); })->setEnabled(exists);
            menu.addSeparator();
            menu.addAction(QStringLiteral("Remove from list"), this, [this, path] { emit recentProjectRemoveRequested(path); });
        },
        RightClick::LeavesSelection);
    // The grid's cards carry their own inset; line its edges up with the
    // header above.
    auto* gridRow = new QHBoxLayout;
    gridRow->addSpacing(-8);  // (a layout ignores negative margins)
    gridRow->addWidget(m_recent);
    gridRow->addSpacing(-8);
    body->addLayout(gridRow);

    // First run: nothing to list yet.
    m_recentEmpty = card(content);
    auto* empty = new QVBoxLayout(m_recentEmpty);
    empty->setContentsMargins(32, 56, 32, 56);
    empty->setSpacing(8);
    auto* mark = new QLabel(m_recentEmpty);
    mark->setFixedSize(56, 56);
    mark->setAlignment(Qt::AlignCenter);
    mark->setPixmap(glyphPixmap(Glyph::Drop, 28, palette::OnAccent));
    mark->setStyleSheet(QStringLiteral("background:%1;border-radius:12px").arg(palette::Accent.name()));
    empty->addWidget(mark, 0, Qt::AlignHCenter);
    empty->addSpacing(8);
    auto* emptyTitle = typedLabel(QStringLiteral("Start your first survey"), "title", m_recentEmpty);
    emptyTitle->setAlignment(Qt::AlignCenter);
    empty->addWidget(emptyTitle);
    auto* emptyBody = typedLabel(
        QStringLiteral("A project keeps a survey's footage, annotations and exports together "
                       "in one folder. Create one, or open an existing .aqp file."),
        "small", m_recentEmpty);
    emptyBody->setAlignment(Qt::AlignCenter);
    emptyBody->setWordWrap(true);
    empty->addWidget(emptyBody);
    empty->addSpacing(12);
    auto* emptyButtons = new QHBoxLayout;
    emptyButtons->setSpacing(8);
    auto* create = primary(QStringLiteral("New project"), Glyph::NewFile, m_recentEmpty);
    create->setObjectName(QStringLiteral("firstNewProject"));
    connect(create, &QPushButton::clicked, this, &DashboardPage::newProjectRequested);
    auto* openExisting = textButton(QStringLiteral("Open project"), m_recentEmpty);
    openExisting->setObjectName(QStringLiteral("firstOpenProject"));
    setLabelIcon(openExisting, Glyph::Files, 15, palette::TextSecondary, palette::TextPrimary);
    connect(openExisting, &QPushButton::clicked, this, &DashboardPage::openProjectRequested);
    emptyButtons->addStretch();
    emptyButtons->addWidget(create);
    emptyButtons->addWidget(openExisting);
    emptyButtons->addStretch();
    empty->addLayout(emptyButtons);

    // What happens after that, in the order of the bar along the bottom.
    empty->addSpacing(32);
    auto* steps = new QHBoxLayout;
    steps->setSpacing(32);
    const struct {
        Glyph glyph;
        const char* title;
        const char* text;
    } stages[] = {
        {Glyph::Video, "1. Add your videos", "They play from where they are. Nothing is converted."},
        {Glyph::Detect, "2. Find the fish", "Detect & track boxes every fish and follows it."},
        {Glyph::Review, "3. Check the results", "Accept, reject or fix what the detector found."},
        {Glyph::Export, "4. Export the counts", "As a spreadsheet or in a research format."},
    };
    for (const auto& stage : stages) {
        auto* step = new QVBoxLayout;
        step->setSpacing(4);
        auto* icon = new QLabel(m_recentEmpty);
        icon->setPixmap(glyphPixmap(stage.glyph, 22, palette::AccentHover));
        icon->setAlignment(Qt::AlignCenter);
        auto* stepTitle = typedLabel(QString::fromLatin1(stage.title), "body", m_recentEmpty);
        stepTitle->setStyleSheet(QStringLiteral("font-weight:600"));
        stepTitle->setAlignment(Qt::AlignCenter);
        auto* stepText = typedLabel(QString::fromLatin1(stage.text), "small", m_recentEmpty);
        stepText->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
        stepText->setWordWrap(true);
        step->addWidget(icon);
        step->addWidget(stepTitle);
        step->addWidget(stepText, 1);
        steps->addLayout(step, 1);
    }
    empty->addLayout(steps);
    body->addWidget(m_recentEmpty);
    body->addStretch();
    return scroll;
}

// -------------------------------------------------------------- Overview

QWidget* DashboardPage::buildOverview()
{
    QVBoxLayout* body = nullptr;
    QWidget* content = nullptr;
    auto* scroll = scrollPage(this, body, content);
    body->setSpacing(16);

    // ---- Top bar: back to the browser, project state and file actions.
    auto* top = new QHBoxLayout;
    top->setContentsMargins(0, 0, 0, 0);
    top->setSpacing(8);
    auto* allProjects = ghost(QStringLiteral("All projects"), Glyph::GridView, content);
    allProjects->setObjectName(QStringLiteral("allProjects"));
    connect(allProjects, &QPushButton::clicked, this, [this] {
        m_browsing = true;
        showMode();
    });
    top->addWidget(allProjects);
    top->addStretch();
    m_projectState = new Badge(content);
    top->addWidget(m_projectState, 0, Qt::AlignVCenter);
    auto* openFolder = ghost(QStringLiteral("Open folder"), Glyph::Files, content);
    openFolder->setObjectName(QStringLiteral("openProjectFolder"));
    openFolder->setToolTip(QStringLiteral("Show the project folder in Explorer"));
    connect(openFolder, &QPushButton::clicked, this, &DashboardPage::openProjectFolderRequested);
    top->addWidget(openFolder);  // (Save is the command bar's: Ctrl+Shift+S)
    body->addLayout(top);

    m_hero = new HeroBanner(content);
    body->addWidget(m_hero);

    // ---- Next action | survey progress.
    auto* row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(16);

    auto* continueCard = card(content);
    auto* continueBody = new QVBoxLayout(continueCard);
    continueBody->setContentsMargins(24, 24, 24, 24);
    m_continue = new QStackedWidget(continueCard);
    m_continue->setProperty("role", "bare");

    // Resume or start: a frame, what it is, and one button.
    auto* resume = bare(m_continue);
    auto* resumeRow = new QHBoxLayout(resume);
    resumeRow->setContentsMargins(0, 0, 0, 0);
    resumeRow->setSpacing(24);
    m_continueFrame = new FramePreview(resume);
    m_continueFrame->setFixedSize(416, 234);
    resumeRow->addWidget(m_continueFrame, 0, Qt::AlignTop);
    auto* resumeText = new QVBoxLayout;
    resumeText->setContentsMargins(0, 2, 0, 0);
    resumeText->setSpacing(8);
    m_continueEyebrow = eyebrow(QString(), resume, true);
    m_continueTitle = typedLabel(QString(), "title", resume);
    m_continueTitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_continueDetail = typedLabel(QString(), "small", resume);
    m_continueDetail->setWordWrap(true);
    m_continueDetail->setObjectName(QStringLiteral("continueDetail"));
    m_continueChecked = new RatioBar(resume, 4);
    resumeText->addWidget(m_continueEyebrow);
    resumeText->addWidget(m_continueTitle);
    resumeText->addWidget(m_continueDetail);
    resumeText->addSpacing(4);
    resumeText->addWidget(m_continueChecked);
    resumeText->addSpacing(16);
    auto* resumeButtons = new QHBoxLayout;
    resumeButtons->setContentsMargins(0, 0, 0, 0);
    resumeButtons->setSpacing(8);
    m_continueButton = primary(QStringLiteral("Resume"), Glyph::Play, resume);
    m_continueButton->setObjectName(QStringLiteral("continueReview"));
    connect(m_continueButton, &QPushButton::clicked, this, [this] {
        if (!m_continuePath.isEmpty())
            emit mediaReviewRequested(m_continuePath, m_continueFrameNumber);
    });
    auto* manage = ghost(QStringLiteral("All media"), Glyph::ListView, resume);
    connect(manage, &QPushButton::clicked, this, &DashboardPage::manageMediaRequested);
    resumeButtons->addWidget(m_continueButton);
    resumeButtons->addWidget(manage);
    resumeButtons->addStretch();
    resumeText->addLayout(resumeButtons);
    resumeText->addStretch();
    resumeRow->addLayout(resumeText, 1);
    m_continue->addWidget(resume);

    // An empty project: where footage comes from.
    auto* start = bare(m_continue);
    auto* startBody = new QVBoxLayout(start);
    startBody->setContentsMargins(4, 4, 4, 4);
    startBody->setSpacing(8);
    startBody->addWidget(eyebrow(QStringLiteral("Get started"), start, true));
    startBody->addWidget(typedLabel(QStringLiteral("Add footage to this project"), "title", start));
    auto* startText = typedLabel(
        QStringLiteral("Choose your survey videos to begin. Then open one in Review and press "
                       "Detect & track to find the fish. Already have a labelled dataset? Pick "
                       "sequences from it instead."),
        "small", start);
    startText->setWordWrap(true);
    startBody->addWidget(startText);
    startBody->addSpacing(8);
    auto* startButtons = new QHBoxLayout;
    startButtons->setContentsMargins(0, 0, 0, 0);
    startButtons->setSpacing(8);
    auto* addFootage = primary(QStringLiteral("Add videos"), Glyph::Video, start);
    addFootage->setObjectName(QStringLiteral("startAddVideos"));
    connect(addFootage, &QPushButton::clicked, this, &DashboardPage::addVideosRequested);
    startButtons->addWidget(addFootage);
    auto* browse = textButton(QStringLiteral("Browse datasets"), start);
    setLabelIcon(browse, Glyph::Datasets, 15, palette::TextSecondary, palette::TextPrimary);
    browse->setObjectName(QStringLiteral("browseDatasets"));
    connect(browse, &QPushButton::clicked, this, &DashboardPage::browseDatasetsRequested);
    // (Folders and sequences are added from the command bar.)
    startButtons->addWidget(browse);
    startButtons->addStretch();
    startBody->addLayout(startButtons);
    startBody->addStretch();
    m_continue->addWidget(start);
    continueBody->addStretch();  // centred when the progress card is taller
    continueBody->addWidget(m_continue);
    continueBody->addStretch();
    row->addWidget(continueCard, 3);

    // Survey progress: how much was watched and, apart from that, how many
    // boxes are checked; how far each video is, and what has been found. Footage that
    // is in several media items is counted once (see ProjectSummary).
    auto* progressCard = card(content);
    auto* progress = new QVBoxLayout(progressCard);
    progress->setContentsMargins(24, 16, 24, 24);
    progress->setSpacing(8);
    auto* progressHead = new QHBoxLayout;
    progressHead->setContentsMargins(0, 0, 0, 0);
    progressHead->addWidget(eyebrow(QStringLiteral("Survey progress"), progressCard));
    progressHead->addStretch();
    m_updating = typedLabel(QStringLiteral("Updating\u2026"), "dim", progressCard);
    m_updating->setObjectName(QStringLiteral("progressUpdating"));
    m_updating->hide();
    progressHead->addWidget(m_updating);
    progress->addLayout(progressHead);

    // Two figures side by side, because they are two things: having seen the
    // footage does not say that its boxes are right.
    auto* headline = new QGridLayout;
    headline->setContentsMargins(0, 0, 0, 0);
    headline->setHorizontalSpacing(24);
    headline->setVerticalSpacing(4);
    const auto headlineFigure = [&](int column, const QString& name, const QString& meaning, QLabel*& value,
                                    QLabel*& caption, aquatrack::ui::RatioBar*& bar) {
        value = typedLabel(QStringLiteral("\u2014"), "display", progressCard);
        value->setStyleSheet(QStringLiteral("font-size:24px"));
        value->setObjectName(name);
        value->setToolTip(meaning);
        caption = typedLabel(QString(), "small", progressCard);
        caption->setToolTip(meaning);
        bar = new RatioBar(progressCard, 8);
        headline->addWidget(value, 0, column);
        headline->addWidget(bar, 1, column);
        headline->addWidget(caption, 2, column);
        headline->setColumnStretch(column, 1);
    };
    headlineFigure(0, QStringLiteral("surveyWatched"),
                   QStringLiteral("Frames you have played or stepped through with their boxes showing. "
                                  "The green part of the line under the video in Review."),
                   m_watchedPercent, m_watchedCaption, m_watchedBar);
    headlineFigure(1, QStringLiteral("surveyChecked"),
                   QStringLiteral("Boxes you have confirmed as real fish. Watching a video never confirms its boxes."),
                   m_verifiedPercent, m_verifiedCaption, m_checkedBar);
    progress->addLayout(headline);
    m_leftNote = typedLabel(QString(), "small", progressCard);
    m_leftNote->setObjectName(QStringLiteral("surveyLeft"));
    m_leftNote->setWordWrap(true);
    m_leftNote->hide();
    progress->addWidget(m_leftNote);
    auto* states = new QGridLayout;
    states->setContentsMargins(0, 2, 0, 0);
    states->setHorizontalSpacing(16);
    states->setVerticalSpacing(3);
    for (int state = 0; state < 4; ++state) {
        m_stateLabels[state] = typedLabel(QString(), "small", progressCard);
        m_stateLabels[state]->setTextFormat(Qt::RichText);
        m_stateLabels[state]->setToolTip(QStringLiteral(
            "How much video is at each step. A video is fully checked when every box in it is."));
        states->addWidget(m_stateLabels[state], state / 2, state % 2);
    }
    progress->addLayout(states);
    progress->addSpacing(4);

    auto* figures = new QGridLayout;
    figures->setContentsMargins(0, 0, 0, 0);
    figures->setHorizontalSpacing(16);
    figures->setVerticalSpacing(0);
    m_figureDetections =
        figure(figures, 0, QStringLiteral("Detections"), progressCard, &m_verifiedDetections);
    m_figureTracks = figure(figures, 1, QStringLiteral("Tracks"), progressCard, &m_verifiedTracks);
    m_figureSpecies = figure(figures, 2, QStringLiteral("Species"), progressCard);
    m_figureFrames = figure(figures, 3, QStringLiteral("Frames with detections"), progressCard,
                            &m_verifiedFrames);
    progress->addLayout(figures);
    progress->addSpacing(8);
    progress->addWidget(divider(progressCard));
    progress->addSpacing(4);
    auto* speciesEyebrow = eyebrow(QStringLiteral("Species \u00b7 verified individuals"), progressCard);
    speciesEyebrow->setToolTip(QStringLiteral(
        "An individual is a track you have verified at least one box of. Unverified tracks are "
        "shown faintly: a tracker splits one fish into several tracks whenever it loses it, so "
        "they are not a count of fish."));
    progress->addWidget(speciesEyebrow);
    m_species = new SpeciesChart(progressCard);
    progress->addWidget(m_species);
    m_speciesEmpty = typedLabel(
        QStringLiteral("Nothing detected yet. Run detection in Review, or import annotations."),
        "dim", progressCard);
    m_speciesEmpty->setWordWrap(true);
    progress->addWidget(m_speciesEmpty);
    progress->addStretch();
    m_overlapNote = typedLabel(
        QStringLiteral("Some videos are in this project twice. Only the better-checked copy is counted, so these "
                       "totals can differ from a sequence's own."), "dim",
        progressCard);
    m_overlapNote->setWordWrap(true);
    m_overlapNote->setToolTip(QStringLiteral(
        "A video can be in the project on its own and as a clip of a sequence. Totals use each "
        "video once: from the item with the most verified boxes or, where none is reviewed, from "
        "the project's detector, else the run with fewer boxes (fewer false positives)."));
    m_overlapNote->hide();
    progress->addWidget(m_overlapNote);
    row->addWidget(progressCard, 2);
    body->addLayout(row);

    // ---- All videos and the sequences, then the videos of the one selected.
    m_sequencesHead = new QWidget(content);
    m_sequencesHead->setProperty("role", "bare");
    auto* sequencesHead = new QHBoxLayout(m_sequencesHead);
    sequencesHead->setContentsMargins(0, 8, 0, 0);
    sequencesHead->setSpacing(4);
    sequencesHead->addWidget(eyebrow(QStringLiteral("Videos and sequences"), m_sequencesHead));
    m_sequenceCount = typedLabel(QString(), "dim", m_sequencesHead);
    sequencesHead->addWidget(m_sequenceCount);
    sequencesHead->addStretch();
    body->addWidget(m_sequencesHead);
    m_sequences = new CardGrid(230, MediaCardDelegate::TextHeight, content);
    m_sequences->setObjectName(QStringLiteral("projectSequences"));
    m_sequences->setAccessibleName(QStringLiteral("All videos, and the sequences in this project"));
    m_sequences->setItemDelegate(new MediaCardDelegate(m_sequences));
    connect(m_sequences, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
        if (!item)
            return;
        m_sequence = item->data(PathRole).toString();
        m_choseAll = m_sequence.isEmpty();
        showVideos();
    });
    connect(m_sequences, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (item->data(ExistsRole).toBool() && !item->data(PathRole).toString().isEmpty())
            emit mediaReviewRequested(item->data(PathRole).toString(), 0);
    });
    auto* sequencesRow = new QHBoxLayout;
    sequencesRow->addSpacing(-8);  // (a layout ignores negative margins)
    sequencesRow->addWidget(m_sequences);
    sequencesRow->addSpacing(-8);
    body->addLayout(sequencesRow);

    auto* mediaHead = new QHBoxLayout;
    mediaHead->setContentsMargins(0, 8, 0, 0);
    mediaHead->setSpacing(4);
    m_videosTitle = eyebrow(QStringLiteral("Videos"), content);
    m_videosTitle->setObjectName(QStringLiteral("videosTitle"));
    mediaHead->addWidget(m_videosTitle);
    m_mediaCount = typedLabel(QString(), "dim", content);
    mediaHead->addWidget(m_mediaCount);
    mediaHead->addStretch();
    m_openSequence = ghost(QStringLiteral("Open sequence"), Glyph::Review, content);
    m_openSequence->setObjectName(QStringLiteral("openSequence"));
    m_openSequence->setToolTip(QStringLiteral("Open the whole sequence in Review"));
    connect(m_openSequence, &QPushButton::clicked, this, [this] { emit mediaReviewRequested(m_sequence, 0); });
    mediaHead->addWidget(m_openSequence);
    auto* manageMedia = ghost(QStringLiteral("Manage"), Glyph::ListView, content);
    manageMedia->setToolTip(QStringLiteral("Open the Videos page"));
    connect(manageMedia, &QPushButton::clicked, this, &DashboardPage::manageMediaRequested);
    mediaHead->addWidget(manageMedia);  // (adding media is the command bar's)
    body->addLayout(mediaHead);

    m_media = new CardGrid(230, MediaCardDelegate::TextHeight, content);
    m_media->setObjectName(QStringLiteral("projectMedia"));
    m_media->setAccessibleName(QStringLiteral("Videos in this project"));
    m_media->setItemDelegate(new MediaCardDelegate(m_media));
    connect(m_media, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (!item->data(ExistsRole).toBool())
            return;
        const QString whole = item->data(OpenRole).toString();
        emit mediaReviewRequested(whole.isEmpty() ? item->data(PathRole).toString() : whole,
                                  item->data(FrameRole).toInt());
    });
    for (CardGrid* grid : {m_sequences, m_media})
        setContextMenu(
            grid,
            [this](QMenu& menu, const QModelIndex& index) {
                // The same three parts for every card: open and change it,
                // find its file, take it out. Removing is always last.
                const QString path = index.data(PathRole).toString();
                if (path.isEmpty()) {
                    // The "All videos" card, or the space around the cards.
                    menu.addAction(QStringLiteral("Add videos…"), this, &DashboardPage::addVideosRequested);
                    menu.addAction(QStringLiteral("New sequence…"), this, &DashboardPage::createSequenceRequested);
                    menu.addAction(QStringLiteral("Manage videos"), this, &DashboardPage::manageMediaRequested);
                } else {
                    const QString whole = index.data(OpenRole).toString();
                    const int frame = index.data(FrameRole).toInt();
                    const bool exists = index.data(ExistsRole).toBool();
                    menu.addAction(whole.isEmpty() ? QStringLiteral("Open in Review") : QStringLiteral("Open in Review here"), this,
                                   [this, open = whole.isEmpty() ? path : whole, frame] { emit mediaReviewRequested(open, frame); })
                        ->setEnabled(exists);
                    if (whole.isEmpty())
                        menu.addAction(QStringLiteral("Detect && track fish"), this, [this, path] { emit analyzeRequested(path); })
                            ->setEnabled(exists);
                    const QString sequence = whole.isEmpty() ? path : whole;
                    if (QFileInfo::exists(sequence) && isSequence(sequence))
                        menu.addAction(QStringLiteral("Edit sequence…"), this,
                                       [this, sequence] { emit editSequenceRequested(sequence); });
                    menu.addSeparator();
                    menu.addAction(QStringLiteral("Show in folder"), this, [path] { showInFolder(path); })->setEnabled(exists);
                    menu.addAction(QStringLiteral("Copy file path"), this, [path] { copyText(QDir::toNativeSeparators(path)); });
                }
                if (const Removal removal = removalFor(index); removal.act) {
                    menu.addSeparator();
                    menu.addAction(removal.text + QStringLiteral("\tDel"), this, removal.act);
                }
            },
            RightClick::LeavesSelection);
    for (CardGrid* grid : {m_sequences, m_media}) {
        auto* remove = new QShortcut(QKeySequence::Delete, grid);
        remove->setContext(Qt::WidgetShortcut);
        connect(remove, &QShortcut::activated, this, [this, grid] {
            if (const Removal removal = removalFor(grid->currentIndex()); removal.act)
                removal.act();
        });
    }
    auto* mediaRow = new QHBoxLayout;
    mediaRow->addSpacing(-8);  // (a layout ignores negative margins)
    mediaRow->addWidget(m_media);
    mediaRow->addSpacing(-8);
    body->addLayout(mediaRow);
    body->addStretch();
    return scroll;
}

// ----------------------------------------------------------------- State

void DashboardPage::setProject(const QString& name, const QString& path,
                               const QStringList& mediaPaths, const QString& observationStore,
                               bool unsaved, const QString& detectorId)
{
    const bool open = !name.isEmpty();
    const bool otherProject = path != m_projectPath;
    m_projectName = name;
    m_projectPath = path;
    m_mediaPaths = mediaPaths;
    m_store = observationStore;
    m_detectorId = detectorId;
    if (otherProject) {
        m_browsing = false;
        m_haveSummary = false;
        m_sequence.clear();
        m_choseAll = false;
        // Not the last project's figures while this one is counted.
        applySummary({});
        m_haveSummary = false;
        m_resumeKey.clear();
        m_resumePixmap = {};
    }

    m_projectState->setText(unsaved ? QStringLiteral("Unsaved changes") : QStringLiteral("Saved"));
    m_projectState->setAccent(unsaved ? palette::Warning : palette::Success);
    m_backToProject->setVisible(open);
    if (open) {
        m_backToProject->setText(QStringLiteral("Back to %1").arg(name));
        const QString signature =
            path + QLatin1Char('|') + mediaPaths.join(QLatin1Char('|')) + QLatin1Char('|') + m_store +
            QLatin1Char('|') + m_detectorId;
        if (signature != m_overviewSignature) {
            m_overviewSignature = signature;
            rebuildMedia();
            refreshOverview();
        } else {
            updateHero();
        }
    } else {
        m_overviewSignature.clear();
    }
    if (otherProject)
        rebuildRecent();
    showMode();
}

void DashboardPage::showMode()
{
    m_modes->setCurrentIndex(!m_projectName.isEmpty() && !m_browsing ? 1 : 0);
}

void DashboardPage::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    // Coming back from Review: counts and where review stopped have moved.
    if (!m_projectName.isEmpty())
        refreshOverview();
    rebuildRecent();
}

// -------------------------------------------------------------- Projects

void DashboardPage::setRecentProjects(const QStringList& paths)
{
    // One card per project, however its path was typed.
    m_recentPaths.clear();
    for (const auto& path : paths)
        if (std::none_of(m_recentPaths.cbegin(), m_recentPaths.cend(),
                         [&path](const QString& known) { return samePath(known, path); }))
            m_recentPaths << path;
    rebuildRecent();
}

void DashboardPage::rebuildRecent()
{
    m_recent->clear();
    int missing = 0;
    const QStringList locations = projectLocations(m_recentPaths);
    qsizetype at = 0;
    for (const auto& path : m_recentPaths) {
        const QFileInfo info(path);
        const bool exists = info.exists();
        auto* item = new QListWidgetItem(info.completeBaseName(), m_recent);
        item->setData(PathRole, path);
        item->setData(ExistsRole, exists);
        item->setData(CurrentRole, samePath(path, m_projectPath));
        item->setData(DetailRole, locations.at(at++));
        item->setData(PosterRole, m_posters.value(path));
        if (exists) {
            const QString edited = QStringLiteral("Edited %1").arg(ago(info.lastModified()));
            const auto media = m_projectMedia.constFind(path);
            item->setData(MetaRole, media == m_projectMedia.constEnd()
                                        ? edited
                                        : count(*media, QStringLiteral("media"),
                                                QStringLiteral("media")) +
                                              QStringLiteral("  \u00b7  ") + edited);
            item->setToolTip(QDir::toNativeSeparators(info.absoluteFilePath()));
            requestPoster(path);
        } else {
            ++missing;
            item->setData(MetaRole, QStringLiteral("Click to locate it, or right-click to remove"));
            item->setToolTip(QStringLiteral("Missing: %1")
                                 .arg(QDir::toNativeSeparators(info.absoluteFilePath())));
        }
    }
    m_recent->relayout();
    const bool any = !m_recentPaths.isEmpty();
    m_recent->setVisible(any);
    m_recentEmpty->setVisible(!any);
    m_clearMissing->setVisible(missing > 0);
    m_clearMissing->setText(missing > 1 ? QStringLiteral("Clear %1 missing").arg(missing)
                                        : QStringLiteral("Clear missing"));
}

void DashboardPage::openRecentItem(QListWidgetItem* item)
{
    if (item)
        emit recentProjectActivated(item->data(PathRole).toString());
}

void DashboardPage::requestPoster(const QString& projectFile)
{
    if (m_posters.contains(projectFile) || m_postersPending.contains(projectFile))
        return;
    m_postersPending.insert(projectFile);
    QPointer<DashboardPage> guard(this);
    m_pool.start([guard, projectFile] {
        aquatrack::domain::ProjectManifest manifest;
        int mediaCount = -1;
        QImage poster;
        if (aquatrack::data::ProjectFileStore().load(projectFile, manifest)) {
            mediaCount = int(manifest.mediaPaths.size());
            for (const auto& media : manifest.mediaPaths) {
                poster = aquatrack::media::cachedMediaThumbnail(QString::fromStdString(media),
                                                                kPosterWidth);
                if (!poster.isNull())
                    break;
            }
        }
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard.data(),
            [guard, projectFile, mediaCount, poster] {
                if (guard)
                    guard->posterReady(projectFile, mediaCount, poster);
            },
            Qt::QueuedConnection);
    });
}

void DashboardPage::posterReady(const QString& projectFile, int mediaCount, const QImage& image)
{
    m_postersPending.remove(projectFile);
    m_posters.insert(projectFile, image.isNull() ? QPixmap() : QPixmap::fromImage(image));
    if (mediaCount >= 0)
        m_projectMedia.insert(projectFile, mediaCount);
    if (auto* item = itemForPath(m_recent, projectFile)) {
        item->setData(PosterRole, m_posters.value(projectFile));
        if (mediaCount >= 0)
            item->setData(MetaRole,
                          count(mediaCount, QStringLiteral("media"), QStringLiteral("media")) +
                              QStringLiteral("  \u00b7  Edited ") +
                              ago(QFileInfo(projectFile).lastModified()));
    }
}

// ----------------------------------------------------------------- Media

void DashboardPage::invalidateMedia(const QString& path)
{
    for (auto it = m_thumbnails.begin(); it != m_thumbnails.end();)
        it = samePath(it.key(), path) ? m_thumbnails.erase(it) : std::next(it);
    // The project poster may be this media's frame.
    if (!m_projectPath.isEmpty())
        m_posters.remove(m_projectPath);
    m_resumeKey.clear();
    m_resumePixmap = {};
    m_overviewSignature.clear();
}

const MediaProgress* DashboardPage::progressOf(const QString& path) const
{
    if (m_haveSummary)
        for (const auto& entry : m_summary.media)
            if (samePath(entry.path, path))
                return &entry;
    return nullptr;
}

namespace {

// How far a card is: the line under it says what was watched and what is
// checked, and its bar follows the checked boxes.
void showProgress(QListWidgetItem* item, int frames, int watched, int observations, int verified)
{
    item->setData(ProgressRole, observations > 0 ? double(verified) / observations : 0.0);
    const QString seen = watchedPercent(watched, frames);
    item->setData(DetailRole,
                  observations == 0 ? (watched > 0 ? seen + QStringLiteral("  \u00b7  no boxes")
                                                   : QStringLiteral("Not reviewed yet"))
                  : verified == observations
                      ? QStringLiteral("All %1 checked")
                            .arg(count(observations, QStringLiteral("detection"), QStringLiteral("detections")))
                      : QStringLiteral("%1  \u00b7  %2").arg(seen, checkedPercent(verified, observations)));
}

bool isSequence(const QString& path)
{
    const auto kind = aquatrack::media::classifyMedia(path);
    return kind == aquatrack::media::MediaKind::VideoSequence ||
           kind == aquatrack::media::MediaKind::ImageSequence;
}

}  // namespace

DashboardPage::Removal DashboardPage::removalFor(const QModelIndex& index)
{
    if (!index.isValid())
        return {};
    const QString path = index.data(PathRole).toString();
    if (path.isEmpty()) {
        // "All videos": those added on their own. The others are only there
        // through a sequence, and go with it.
        QStringList own;
        bool staying = true;
        for (const auto& video : allVideos())
            if (video.own) {
                own << video.path;
                staying = staying && !video.sequence.isEmpty();
            }
        if (own.isEmpty())
            return {};
        const QString many = QLocale::system().toString(own.size());
        return {staying ? (own.size() == 1 ? QStringLiteral("Remove 1 separate copy (the video stays in its sequence)")
                                           : QStringLiteral("Remove %1 separate copies (the videos stay in their sequences)").arg(many))
                        : (own.size() == 1 ? QStringLiteral("Remove 1 video added on its own")
                                           : QStringLiteral("Remove %1 videos added on their own").arg(many)),
                [this, own] { emit removeMediaRequested(own); }};
    }
    const QString sequence = index.data(OpenRole).toString();
    if (sequence.isEmpty() || index.data(OwnRole).toBool()) {
        bool stays = false;
        for (const auto& video : allVideos())
            stays = stays || (video.own && !video.sequence.isEmpty() && samePath(video.path, path));
        return {stays ? QStringLiteral("Remove separate copy (the video stays in its sequence)")
                      : QStringLiteral("Remove from project"),
                [this, path] { emit removeMediaRequested({path}); }};
    }
    return {QStringLiteral("Remove from sequence…"),
            [this, sequence, path] { emit removeFromSequenceRequested(sequence, path); }};
}

// Every video once, by name, wherever the project has it from.
QVector<DashboardPage::ListedVideo> DashboardPage::allVideos() const
{
    QVector<ListedVideo> all;
    QHash<QString, qsizetype> places;
    const auto place = [&](const QString& path) -> ListedVideo& {
        const QString key = QDir::cleanPath(QFileInfo(path).absoluteFilePath()).toLower();
        const auto found = places.constFind(key);
        if (found != places.cend())
            return all[*found];
        places.insert(key, all.size());
        all.push_back({});
        all.back().path = path;
        return all.back();
    };
    // Of several copies, the one with the most work in it speaks for the
    // video, as in the survey's totals (see ProjectSummary).
    const auto better = [](const ClipProgress& one, const ClipProgress& other) {
        return std::make_tuple(one.verified, one.observations > 0, one.watched) >
               std::make_tuple(other.verified, other.observations > 0, other.watched);
    };
    for (const QString& path : m_mediaPaths) {
        if (isSequence(path))
            continue;
        ListedVideo& video = place(path);
        video.own = true;
        if (const auto* progress = progressOf(path))
            video.best = {path, progress->name, 1, progress->frames, progress->durationMs, progress->observations,
                          progress->verified, progress->tracks, progress->verifiedTracks, progress->watched};
    }
    for (const QString& path : m_mediaPaths) {
        const auto* progress = isSequence(path) ? progressOf(path) : nullptr;
        if (!progress)
            continue;
        for (const auto& clip : progress->videos) {
            ListedVideo& video = place(clip.path);
            const bool first = !video.own && video.sequence.isEmpty();
            // Watching any copy is watching the video.
            const int watched = std::max(clip.watched, video.best.watched);
            if (first || better(clip, video.best)) {
                video.best = clip;
                video.shown = path;
            }
            video.best.watched = std::min(watched, video.best.frames);
            if (video.sequence.isEmpty())
                video.sequence = path;
        }
    }
    QCollator names;
    names.setNumericMode(true);
    names.setCaseSensitivity(Qt::CaseInsensitive);
    std::stable_sort(all.begin(), all.end(), [&names](const auto& left, const auto& right) {
        return names.compare(QFileInfo(left.path).completeBaseName(), QFileInfo(right.path).completeBaseName()) < 0;
    });
    return all;
}

void DashboardPage::dressClip(QListWidgetItem* item, const ClipProgress& video, const QString& sequence)
{
    const bool exists = QFileInfo::exists(video.path);
    item->setText(video.name);
    item->setData(PathRole, video.path);
    item->setData(OpenRole, sequence);
    item->setData(FrameRole, video.firstFrame);
    item->setData(ExistsRole, exists);
    item->setData(PosterRole, m_thumbnails.value(video.path));
    item->setToolTip(QStringLiteral("Open the sequence at this video"));
    item->setData(MetaRole, exists ? count(video.frames, QStringLiteral("frame"), QStringLiteral("frames"))
                                   : QStringLiteral("Not found at its saved location"));
    if (video.durationMs > 0)
        item->setData(BadgeRole, duration(video.durationMs));
    showProgress(item, video.frames, video.watched, video.observations, video.verified);
    if (exists)
        requestThumbnail(video.path);
}

// Four of the videos on the "All videos" card, so that it reads as a
// collection beside the sequences.
void DashboardPage::paintAllVideosCard()
{
    auto* card = m_sequences->item(0);
    if (!card || !card->data(PathRole).toString().isEmpty())
        return;
    QVector<QPixmap> pictures;
    for (const auto& video : allVideos()) {
        if (const QPixmap picture = m_thumbnails.value(video.path); !picture.isNull())
            pictures << picture;
        if (pictures.size() == 4)
            break;
    }
    if (pictures.size() < 4) {
        card->setData(PosterRole, pictures.isEmpty() ? QPixmap() : pictures.first());
        return;
    }
    QPixmap together(640, 360);
    together.fill(palette::Surface);
    QPainter painter(&together);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    for (int at = 0; at < 4; ++at)
        aquatrack::ui::dashboard::drawCover(painter, pictures.at(at), QRectF(at % 2 * 322, at / 2 * 182, 318, 178));
    painter.end();
    card->setData(PosterRole, together);
}

void DashboardPage::dressCard(QListWidgetItem* item, const QString& path)
{
    const MediaProgress* progress = progressOf(path);
    const bool exists = QFileInfo::exists(path);
    item->setText(progress ? progress->name : mediaName(path));
    item->setData(PathRole, path);
    item->setData(ExistsRole, exists);
    item->setData(PosterRole, m_thumbnails.value(path));
    item->setToolTip(QDir::toNativeSeparators(path));
    item->setData(ProgressRole, 0.0);
    if (!exists) {
        item->setData(MetaRole, QStringLiteral("Not found at its saved location"));
        item->setData(DetailRole, QDir::toNativeSeparators(QFileInfo(path).absolutePath()));
        return;
    }
    requestThumbnail(path);
    if (!progress || !progress->available) {
        item->setData(MetaRole, progress ? QStringLiteral("Could not read this media")
                                         : QStringLiteral("Reading..."));
        return;
    }
    QString meta = count(progress->frames, QStringLiteral("frame"), QStringLiteral("frames"));
    if (progress->clips > 1)
        meta = count(progress->clips, QStringLiteral("video"), QStringLiteral("videos")) +
               QStringLiteral("  \u00b7  ") + meta;
    if (!progress->detector.isEmpty()) {
        meta += QStringLiteral("  \u00b7  ") + progress->detector;
        QString when;
        if (progress->detectedAtMs > 0)
            when = QStringLiteral(" on %1").arg(QLocale::system().toString(
                QDateTime::fromMSecsSinceEpoch(progress->detectedAtMs).date(), QLocale::ShortFormat));
        item->setToolTip(QStringLiteral("%1\nDetected with %2%3")
                             .arg(QDir::toNativeSeparators(path), progress->detector, when));
    }
    item->setData(MetaRole, meta);
    if (progress->durationMs > 0)
        item->setData(BadgeRole, duration(progress->durationMs));
    showProgress(item, progress->frames, progress->watched, progress->observations, progress->verified);
}

void DashboardPage::rebuildMedia()
{
    updateContinue();
    QStringList sequences;
    for (const QString& path : m_mediaPaths)
        if (isSequence(path))
            sequences << path;
    {
        const QSignalBlocker blocker(m_sequences);
        m_sequences->clear();
        // First and apart: every video of the project, whichever sequences
        // it is in.
        const auto videos = allVideos();
        if (!sequences.isEmpty() && !videos.isEmpty()) {
            auto* item = new QListWidgetItem(QStringLiteral("All videos"), m_sequences);
            item->setData(PathRole, QString());
            item->setData(ExistsRole, true);
            item->setData(SelectsRole, true);
            item->setData(ApartRole, true);
            item->setData(MetaRole, count(int(videos.size()), QStringLiteral("video"), QStringLiteral("videos")) +
                                        QStringLiteral("  \u00b7  each counted once"));
            item->setToolTip(QStringLiteral("Every video in this project, on its own or in a sequence"));
            ClipProgress all;
            for (const auto& video : videos) {
                all.frames += video.best.frames;
                all.durationMs += video.best.durationMs;
                all.watched += video.best.watched;
                all.observations += video.best.observations;
                all.verified += video.best.verified;
            }
            if (all.durationMs > 0)
                item->setData(BadgeRole, duration(all.durationMs));
            showProgress(item, all.frames, all.watched, all.observations, all.verified);
            paintAllVideosCard();
        }
        for (const QString& path : sequences) {
            auto* item = new QListWidgetItem(m_sequences);
            dressCard(item, path);
            item->setData(SelectsRole, true);
        }
        m_sequenceCount->setText(
            QStringLiteral("\u00b7  %1, %2")
                .arg(count(int(videos.size()), QStringLiteral("video"), QStringLiteral("videos")),
                     count(int(sequences.size()), QStringLiteral("sequence"), QStringLiteral("sequences"))));
        // The one shown before; else the one being reviewed; else the first.
        QListWidgetItem* chosen = m_choseAll             ? m_sequences->item(0)
                                  : m_sequence.isEmpty() ? nullptr
                                                         : itemForPath(m_sequences, m_sequence);
        if (!chosen && !m_continuePath.isEmpty())
            chosen = itemForPath(m_sequences, m_continuePath);
        if (!chosen)
            chosen = m_sequences->item(0);
        m_sequences->setCurrentItem(chosen);
        m_sequence = chosen ? chosen->data(PathRole).toString() : QString();
    }
    m_sequences->relayout();
    m_sequences->setVisible(!sequences.isEmpty());
    m_sequencesHead->setVisible(!sequences.isEmpty());
    showVideos();
    m_continue->setCurrentIndex(m_mediaPaths.isEmpty() ? 1 : 0);
    updateHero();
}

void DashboardPage::showVideos()
{
    m_media->clear();
    if (m_sequence.isEmpty()) {
        for (const auto& video : allVideos()) {
            auto* item = new QListWidgetItem(m_media);
            if (video.shown.isEmpty()) {
                dressCard(item, video.path);
            } else {
                dressClip(item, video.best, video.shown);
                const auto* sequence = progressOf(video.shown);
                item->setData(MetaRole, item->data(MetaRole).toString() + QStringLiteral("  \u00b7  in ") +
                                            (sequence ? sequence->name : mediaName(video.shown)));
            }
            item->setData(OwnRole, video.own);
        }
    } else if (const auto* progress = progressOf(m_sequence); progress && !progress->videos.isEmpty()) {
        for (const auto& video : progress->videos)
            dressClip(new QListWidgetItem(m_media), video, m_sequence);
    } else {
        // Pictures rather than videos, or not read yet: the sequence itself.
        dressCard(new QListWidgetItem(m_media), m_sequence);
    }
    m_media->relayout();
    m_media->setVisible(m_media->count() > 0);
    const bool sequence = !m_sequence.isEmpty();
    const auto* chosen = m_sequences->currentItem();
    m_videosTitle->setText(sequence && chosen ? QStringLiteral("Videos in %1").arg(chosen->text())
                           : m_sequences->count() ? QStringLiteral("All videos")
                                                  : QStringLiteral("Videos"));
    m_mediaCount->setText(m_media->count() ? QStringLiteral("\u00b7  %1").arg(m_media->count()) : QString());
    m_openSequence->setVisible(sequence);
}

void DashboardPage::requestThumbnail(const QString& mediaPath)
{
    if (m_thumbnails.contains(mediaPath) || m_thumbnailsPending.contains(mediaPath))
        return;
    m_thumbnailsPending.insert(mediaPath);
    QPointer<DashboardPage> guard(this);
    m_pool.start([guard, mediaPath] {
        const QImage image = aquatrack::media::cachedMediaThumbnail(mediaPath, kPosterWidth);
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard.data(),
            [guard, mediaPath, image] {
                if (guard)
                    guard->thumbnailReady(mediaPath, image);
            },
            Qt::QueuedConnection);
    });
}

void DashboardPage::thumbnailReady(const QString& mediaPath, const QImage& image)
{
    m_thumbnailsPending.remove(mediaPath);
    const QPixmap pixmap = image.isNull() ? QPixmap() : QPixmap::fromImage(image);
    m_thumbnails.insert(mediaPath, pixmap);
    for (CardGrid* grid : {m_sequences, m_media})
        if (auto* item = itemForPath(grid, mediaPath))
            item->setData(PosterRole, pixmap);
    paintAllVideosCard();
    updateHero();
    if (samePath(m_continuePath, mediaPath) && m_resumePixmap.isNull())
        m_continueFrame->setPixmap(pixmap);
}

// --------------------------------------------------------------- Summary

void DashboardPage::refreshProgress()
{
    if (isVisible())
        refreshOverview();
}

void DashboardPage::refreshOverview()
{
    if (m_projectName.isEmpty())
        return;
    const quint64 generation = ++m_generation;
    m_updating->show();
    const QStringList media = m_mediaPaths;
    const QString store = m_store;
    const QString detector = m_detectorId;
    QPointer<DashboardPage> guard(this);
    m_pool.start([guard, generation, media, store, detector] {
        const ProjectSummary summary =
            aquatrack::application::summarizeProject(media, store, detector);
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard.data(),
            [guard, generation, summary] {
                if (guard && guard->m_generation == generation)
                    guard->applySummary(summary);
            },
            Qt::QueuedConnection);
    });
    updateContinue();
}

void DashboardPage::applySummary(const ProjectSummary& summary)
{
    m_summary = summary;
    m_haveSummary = true;
    m_updating->hide();
    rebuildMedia();

    using aquatrack::application::FootageState;
    const QLocale locale = QLocale::system();
    const bool any = summary.observations > 0;

    // The two figures Review shows. (Video time only moves once a whole
    // video is done; that is in the lines below.)
    m_watchedPercent->setText(summary.frames > 0 ? watchedPercent(summary.watchedFrames, summary.frames)
                                                 : QStringLiteral("\u2014"));
    m_watchedCaption->setText(summary.frames > 0
                                  ? QStringLiteral("%1 of %2").arg(
                                        locale.toString(summary.watchedFrames),
                                        count(summary.frames, QStringLiteral("frame"), QStringLiteral("frames")))
                                  : QStringLiteral("Nothing to watch yet"));
    m_watchedBar->setRatio(summary.frames > 0 ? double(summary.watchedFrames) / summary.frames : 0.0, palette::Success);
    m_verifiedPercent->setText(any ? checkedPercent(summary.verified, summary.observations)
                                   : QStringLiteral("\u2014"));
    m_verifiedCaption->setText(
        any ? QStringLiteral("%1 of %2").arg(locale.toString(summary.verified),
                                             count(summary.observations, QStringLiteral("box"), QStringLiteral("boxes")))
            : QStringLiteral("Nothing to check yet"));
    m_checkedBar->setRatio(summary.verifiedRatio(), palette::Success);
    // Everything seen and boxes still open looks like a mistake unless said.
    const int left = summary.observations - summary.verified;
    m_leftNote->setText(QStringLiteral("You have watched it all, but %1 not been confirmed as fish. "
                                       "In Review, press N to go through them.")
                            .arg(count(left, QStringLiteral("box has"), QStringLiteral("boxes have"))));
    m_leftNote->setVisible(left > 0 && summary.frames > 0 && summary.watchedFrames == summary.frames);

    struct StateLine {
        FootageState state;
        const char* label;
    };
    const StateLine lines[] = {
        {FootageState::Verified, "Video fully checked"},
        {FootageState::InReview, "Video partly checked"},
        {FootageState::Detected, "Video not checked yet"},
        {FootageState::NotAnalysed, "Video not analysed"},
    };
    for (int i = 0; i < 4; ++i)
        m_stateLabels[i]->setText(QStringLiteral("<span style='color:%1'>%2</span>&nbsp;&nbsp;%3")
                                      .arg(palette::TextDim.name(), QString::fromLatin1(lines[i].label),
                                           duration(summary.msIn(lines[i].state))));
    m_overlapNote->setVisible(summary.overlapping);

    m_figureDetections->setText(locale.toString(summary.observations));
    m_figureTracks->setText(locale.toString(summary.tracks));
    m_figureSpecies->setText(locale.toString(int(summary.species.size())));
    m_figureFrames->setText(summary.frames > 0
                                ? QStringLiteral("%1 of %2").arg(locale.toString(summary.annotatedFrames),
                                                                 locale.toString(summary.frames))
                                : locale.toString(summary.annotatedFrames));
    // How much of each figure a reviewer has confirmed.
    const auto verifiedNote = [&locale, any](QLabel* label, int verified) {
        label->setText(verified > 0 ? QStringLiteral("%1 checked").arg(locale.toString(verified))
                                    : QStringLiteral("none checked yet"));
        label->setVisible(any);
    };
    verifiedNote(m_verifiedDetections, summary.verified);
    verifiedNote(m_verifiedTracks, summary.verifiedTracks);
    verifiedNote(m_verifiedFrames, summary.verifiedFrames);
    m_species->setSpecies(summary.species, 5);
    m_species->setVisible(!summary.species.isEmpty());
    m_speciesEmpty->setVisible(summary.species.isEmpty());
}

void DashboardPage::updateHero()
{
    QStringList facts;
    facts << count(int(m_mediaPaths.size()), QStringLiteral("media item"), QStringLiteral("media items"));
    if (m_haveSummary) {
        // Footage counted once, even when a video is also a sequence's clip.
        if (m_summary.frames > 0)
            facts << count(m_summary.frames, QStringLiteral("frame"), QStringLiteral("frames"));
        if (m_summary.durationMs > 0)
            facts << duration(m_summary.durationMs);
        if (m_summary.observations > 0)
            facts << count(m_summary.observations, QStringLiteral("detection"),
                           QStringLiteral("detections"));
        if (!m_summary.species.isEmpty())
            facts << count(int(m_summary.species.size()), QStringLiteral("species"),
                           QStringLiteral("species"));
    }
    m_hero->setText(QStringLiteral("Project"), m_projectName,
                    facts.join(QStringLiteral("   \u00b7   ")));
    m_hero->setToolTip(QDir::toNativeSeparators(m_projectPath));

    QVector<QPixmap> frames;
    for (const QString& path : m_mediaPaths) {
        const QPixmap pixmap = m_thumbnails.value(path);
        if (!pixmap.isNull())
            frames << pixmap;
        if (frames.size() == kHeroFrames)
            break;
    }
    m_hero->setImages(frames);
}

// ------------------------------------------------------------- Continue

void DashboardPage::updateContinue()
{
    if (m_mediaPaths.isEmpty() || m_projectPath.isEmpty())
        return;
    const QLocale locale = QLocale::system();
    const MediaProgress* progress = nullptr;
    const auto progressFor = [this](const QString& path) -> const MediaProgress* {
        if (m_haveSummary)
            for (const auto& entry : m_summary.media)
                if (samePath(entry.path, path))
                    return &entry;
        return nullptr;
    };

    // Where review last stopped, if that media is still part of the project.
    const auto session = aquatrack::application::loadReviewSession(m_projectPath);
    const bool resumable =
        session && QFileInfo::exists(session->mediaPath) &&
        std::any_of(m_mediaPaths.cbegin(), m_mediaPaths.cend(),
                    [&](const QString& path) { return samePath(path, session->mediaPath); });

    if (resumable) {
        m_continuePath = session->mediaPath;
        m_continueFrameNumber = session->frame;
        progress = progressFor(m_continuePath);
        m_continueEyebrow->setText(QStringLiteral("CONTINUE REVIEWING"));
        m_continueTitle->setText(progress ? progress->name : mediaName(m_continuePath));
        QString detail = progress && progress->frames > 0
                             ? QStringLiteral("Frame %1 of %2").arg(locale.toString(session->frame),
                                                                    locale.toString(progress->frames))
                             : QStringLiteral("Frame %1").arg(locale.toString(session->frame));
        if (session->savedAtMs > 0)
            detail += QStringLiteral("  \u00b7  last opened %1")
                          .arg(ago(QDateTime::fromMSecsSinceEpoch(session->savedAtMs)));
        if (progress && progress->observations > 0)
            detail += progress->verified == progress->observations
                          ? QStringLiteral("\nEvery box checked")
                          : QStringLiteral("\n%1  \u00b7  %2  \u00b7  %3 left")
                                .arg(watchedPercent(progress->watched, progress->frames),
                                     checkedPercent(progress->verified, progress->observations),
                                     count(progress->observations - progress->verified, QStringLiteral("box"),
                                           QStringLiteral("boxes")));
        m_continueDetail->setText(detail);
        // The bar is the line above it: how much is checked, not the place in
        // the video.
        m_continueChecked->setVisible(progress && progress->observations > 0);
        if (progress && progress->observations > 0)
            m_continueChecked->setRatio(double(progress->verified) / progress->observations, palette::Success);
        m_continueButton->setText(QStringLiteral("Resume"));
        requestResumeFrame(m_continuePath, session->frame);
        // The exact frame once decoded; the media's poster until then.
        m_continueFrame->setPixmap(m_resumePixmap.isNull() ? m_thumbnails.value(m_continuePath)
                                                           : m_resumePixmap);
        return;
    }

    // Otherwise: the first media nobody has reviewed yet, or the first one.
    QString next;
    for (const QString& path : m_mediaPaths) {
        if (!QFileInfo::exists(path))
            continue;
        const MediaProgress* candidate = progressFor(path);
        if (next.isEmpty())
            next = path;
        if (candidate && candidate->observations == 0) {
            next = path;
            break;
        }
    }
    if (next.isEmpty())
        next = m_mediaPaths.first();
    progress = progressFor(next);
    m_continuePath = next;
    m_continueFrameNumber = 0;
    m_resumeKey.clear();
    m_resumePixmap = {};
    const bool reviewed = progress && progress->observations > 0;
    m_continueEyebrow->setText(reviewed ? QStringLiteral("REVIEW") : QStringLiteral("NEXT UP"));
    m_continueTitle->setText(progress ? progress->name : mediaName(next));
    if (!progress)
        m_continueDetail->setText(QString());
    else if (!reviewed)
        m_continueDetail->setText(
            QStringLiteral("Not reviewed yet  \u00b7  %1")
                .arg(count(progress->frames, QStringLiteral("frame"), QStringLiteral("frames"))));
    else
        m_continueDetail->setText(
            QStringLiteral("%1  \u00b7  %2")
                .arg(count(progress->observations, QStringLiteral("detection"),
                           QStringLiteral("detections")),
                     checkedPercent(progress->verified, progress->observations)));
    m_continueChecked->setVisible(false);
    m_continueButton->setText(reviewed ? QStringLiteral("Open in Review")
                                       : QStringLiteral("Start review"));
    m_continueFrame->setPixmap(m_thumbnails.value(next));
}

void DashboardPage::requestResumeFrame(const QString& mediaPath, int frame)
{
    const QString key = mediaPath + QLatin1Char('#') + QString::number(frame);
    if (m_resumeKey == key)
        return;
    m_resumeKey = key;
    m_resumePixmap = {};
    QPointer<DashboardPage> guard(this);
    m_pool.start([guard, mediaPath, frame, key] {
        const QImage image = aquatrack::media::cachedFrameThumbnail(mediaPath, frame, kResumeWidth);
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard.data(),
            [guard, key, image] {
                if (!guard || guard->m_resumeKey != key || image.isNull())
                    return;
                guard->m_resumePixmap = QPixmap::fromImage(image);
                guard->m_continueFrame->setPixmap(guard->m_resumePixmap);
            },
            Qt::QueuedConnection);
    });
}
