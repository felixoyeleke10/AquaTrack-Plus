#include "ui/export/ReportDialog.h"

#include "application/ProjectLayout.h"
#include "ui/AppTheme.h"
#include "ui/common/ContextMenu.h"
#include "ui/common/Glyphs.h"
#include "ui/common/Notices.h"
#include "ui/common/SectionHeader.h"
#include "ui/common/TableKit.h"
#include "ui/common/Widgets.h"
#include "ui/export/ReportPreview.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPrintDialog>
#include <QPrinter>
#include <QPrinterInfo>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyle>
#include <QTableWidget>
#include <QThread>
#include <QThreadPool>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace aquatrack::ui {
namespace {

struct Part {
    ReportPart part;
    const char* id;
    const char* text;
    const char* tip;
};
constexpr Part kParts[] = {
    {ReportPart::ToDo, "todo", "Still to do", "What is left to check, analyse or find"},
    {ReportPart::Fish, "fish", "Fish found", "Counts per species, with charts"},
    {ReportPart::Videos, "videos", "Videos", "Length, fish, boxes checked and share watched of every video"},
    {ReportPart::Comments, "comments", "Comments and tags", "What was written about each video in Review"},
    {ReportPart::Checking, "checking", "Who checked what", "Boxes checked and actions recorded for each person"},
    {ReportPart::Method, "method", "How fish were counted", "The detector, tracker and settings behind the counts"},
    {ReportPart::Activity, "activity", "Activity by day", "What was done each day, the same action together"},
    {ReportPart::Pictures, "pictures", "Snapshots", "The newest pictures saved from Review"},
    {ReportPart::Reading, "reading", "How to read the numbers", "What a track is, and what the counts do not say"},
    {ReportPart::FullLog, "log", "Full activity log", "Every recorded action on a line of its own"},
};
constexpr int kPartRole = Qt::UserRole;

struct Template {
    const char* text;
    QVector<ReportPart> parts;
};
const QVector<Template>& templates()
{
    static const QVector<Template> all{
        {"Full report", allReportParts()},
        {"Short summary", {ReportPart::ToDo, ReportPart::Fish, ReportPart::Method, ReportPart::Reading}},
        {"Results to share",
         {ReportPart::Fish, ReportPart::Videos, ReportPart::Method, ReportPart::Pictures, ReportPart::Reading}},
        {"Comments and activity",
         {ReportPart::Comments, ReportPart::Checking, ReportPart::Activity, ReportPart::FullLog}},
    };
    return all;
}

struct Format {
    const char* id;
    const char* text;
    const char* tip;
    bool ReportFormats::*held;
};
constexpr Format kFormats[] = {
    {"pdf", "PDF", "To share or print. Looks exactly like the preview.", &ReportFormats::pdf},
    {"word", "Word", "A .docx to edit. Word may start a new page in a slightly different place.", &ReportFormats::word},
    {"csv", "CSV", "A folder of tables for Excel, R or pandas", &ReportFormats::csv},
};

constexpr int kSeveral = -2;  // the last choice of the scope: tick items
constexpr int kDates = -2;    // of the period: pick two days
constexpr int kRowsShown = 200;
constexpr int kRail = 372;

QString preference(const char* id) { return QStringLiteral("report/%1").arg(QLatin1String(id)); }
QString number(qint64 value) { return QLocale::system().toString(value); }

QString idOf(ReportPart part)
{
    for (const auto& known : kParts)
        if (known.part == part)
            return QLatin1String(known.id);
    return {};
}

void restyle(QPushButton* button, const char* role)
{
    button->setProperty("role", role);
    button->style()->unpolish(button);
    button->style()->polish(button);
}

QWidget* bare(QWidget* parent)
{
    auto* widget = new QWidget(parent);
    widget->setProperty("role", "bare");
    return widget;
}

// A caption over a field.
void field(QVBoxLayout* column, const QString& name, QWidget* input)
{
    auto* pair = new QVBoxLayout;
    pair->setSpacing(4);
    auto* caption = typedLabel(name, "small", column->parentWidget());
    caption->setBuddy(input);
    pair->addWidget(caption);
    pair->addWidget(input);
    column->addLayout(pair);
}

void emptyRow(QHBoxLayout* row)
{
    while (auto* item = row->takeAt(0)) {
        delete item->widget();
        delete item;
    }
}

}  // namespace

ReportDialog::ReportDialog(Setup setup, QWidget* parent) : QDialog(parent), m_setup(std::move(setup))
{
    setObjectName(QStringLiteral("reportDialog"));
    setWindowTitle(QStringLiteral("Generate report"));
    setWindowFlags(windowFlags() | Qt::WindowMaximizeButtonHint);
    setMinimumSize(900, 560);
    QSize size(1240, 860);
    if (const auto* place = parent ? parent->screen() : screen())
        size = size.boundedTo(place->availableSize() * 0.94);
    resize(size.expandedTo(minimumSize()));
    m_folder = m_setup.folder;

    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    auto* sides = new QHBoxLayout;
    sides->setSpacing(0);
    sides->addWidget(buildChoices());
    sides->addWidget(buildPreview(), 1);
    column->addLayout(sides, 1);
    column->addWidget(buildFooter());

    m_soon.setSingleShot(true);
    m_soon.setInterval(250);
    connect(&m_soon, &QTimer::timeout, this, &ReportDialog::makePreview);

    // Enter in a field must not write a report, and turning the wheel over the
    // left side must scroll it rather than change what is under the pointer.
    for (auto* button : findChildren<QPushButton*>())
        button->setAutoDefault(false);
    for (auto* input : m_choices->findChildren<QWidget*>())
        if (qobject_cast<QComboBox*>(input) || qobject_cast<QDateEdit*>(input)) {
            input->setFocusPolicy(Qt::StrongFocus);
            input->installEventFilter(this);
        }
    nameControls(this);
    showFolder();
    refresh();
}

// ---- The left side -----------------------------------------------------------

QWidget* ReportDialog::buildChoices()
{
    auto* area = new QScrollArea(this);
    area->setObjectName(QStringLiteral("reportRail"));
    area->setWidgetResizable(true);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->setFixedWidth(kRail);
    m_choices = new QWidget(area);
    m_choices->setObjectName(QStringLiteral("reportChoices"));
    auto* column = new QVBoxLayout(m_choices);
    column->setContentsMargins(0, 4, 0, 16);
    column->setSpacing(0);
    const auto section = [&](const QString& name, void (ReportDialog::*build)(QVBoxLayout*), bool first = false) {
        auto* header = new SectionHeader(name, m_choices);
        header->setChevronAtEnd();
        header->setContentsInset(20);
        header->setDivider(!first);
        column->addWidget(header);
        auto* body = bare(m_choices);
        auto* inside = new QVBoxLayout(body);
        inside->setContentsMargins(20, 4, 20, 16);
        inside->setSpacing(12);
        (this->*build)(inside);
        column->addWidget(body);
        connect(header, &SectionHeader::toggled, body, &QWidget::setVisible);
    };
    section(QStringLiteral("What it covers"), &ReportDialog::buildScope, true);
    section(QStringLiteral("What goes in it"), &ReportDialog::buildContents);
    section(QStringLiteral("Title and details"), &ReportDialog::buildWords);
    section(QStringLiteral("Format"), &ReportDialog::buildFormat);
    column->addStretch(1);
    area->setWidget(m_choices);
    return area;
}

void ReportDialog::buildScope(QVBoxLayout* column)
{
    auto* parent = column->parentWidget();
    m_scope = new QComboBox(parent);
    m_scope->setObjectName(QStringLiteral("reportScope"));
    m_scope->addItem(QStringLiteral("The whole project"), QString());
    for (const auto& [name, path] : std::as_const(m_setup.media))
        m_scope->addItem(name, path);
    if (m_setup.media.size() > 1) {
        m_scope->insertSeparator(m_scope->count());
        m_scope->addItem(QStringLiteral("Choose several…"), kSeveral);
    }
    m_scope->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_scope->setMaxVisibleItems(18);
    field(column, QStringLiteral("Videos and sequences"), m_scope);

    m_several = new QListWidget(parent);
    m_several->setObjectName(QStringLiteral("reportSeveral"));
    m_several->setProperty("role", "ticks");
    m_several->setAccessibleName(QStringLiteral("Items to report on"));
    for (const auto& [name, path] : std::as_const(m_setup.media)) {
        auto* item = new QListWidgetItem(name, m_several);
        item->setData(Qt::UserRole, path);
        item->setToolTip(name);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
        item->setCheckState(Qt::Unchecked);
    }
    m_several->setFixedHeight(int(std::clamp<qsizetype>(m_setup.media.size(), 2, 6)) * 30 + 8);
    m_several->hide();
    column->addWidget(m_several);
    connect(m_several, &QListWidget::itemChanged, this, &ReportDialog::scopeChanged);
    connect(m_scope, &QComboBox::currentIndexChanged, this, [this] {
        m_several->setVisible(m_scope->currentData() == QVariant(kSeveral));
        scopeChanged();
    });

    m_period = new QComboBox(parent);
    m_period->setObjectName(QStringLiteral("reportPeriod"));
    m_period->addItem(QStringLiteral("All time"), -1);
    m_period->addItem(QStringLiteral("Today"), 0);
    m_period->addItem(QStringLiteral("The last 7 days"), 6);
    m_period->addItem(QStringLiteral("The last 30 days"), 29);
    m_period->addItem(QStringLiteral("Choose dates…"), kDates);
    m_period->setToolTip(QStringLiteral("Limits the activity and snapshots. Counts and comments are always as they are now."));
    field(column, QStringLiteral("Activity from"), m_period);

    m_dates = bare(parent);
    auto* dates = new QHBoxLayout(m_dates);
    dates->setContentsMargins(0, 0, 0, 0);
    dates->setSpacing(8);
    const auto date = [&](const char* id, const QString& name, const QDate& at) {
        auto* edit = new QDateEdit(at, m_dates);
        edit->setObjectName(QLatin1String(id));
        edit->setAccessibleName(name);
        edit->setCalendarPopup(true);
        edit->setMaximumDate(QDate::currentDate());
        dates->addWidget(edit, 1);
        connect(edit, &QDateEdit::dateChanged, this, &ReportDialog::refreshPreview);
        return edit;
    };
    m_from = date("reportFrom", QStringLiteral("First day"), QDate::currentDate().addDays(-6));
    dates->addWidget(typedLabel(QStringLiteral("to"), "dim", m_dates));
    m_to = date("reportTo", QStringLiteral("Last day"), QDate::currentDate());
    // The last day is never before the first: the other one gives way.
    connect(m_from, &QDateEdit::dateChanged, this, [this](const QDate& day) {
        if (m_to->date() < day)
            m_to->setDate(day);
    });
    connect(m_to, &QDateEdit::dateChanged, this, [this](const QDate& day) {
        if (m_from->date() > day)
            m_from->setDate(day);
    });
    m_dates->hide();
    column->addWidget(m_dates);
    connect(m_period, &QComboBox::currentIndexChanged, this, [this] {
        m_dates->setVisible(m_period->currentData().toInt() == kDates);
        refreshPreview();
    });
}

void ReportDialog::buildContents(QVBoxLayout* column)
{
    auto* parent = column->parentWidget();
    m_template = new QComboBox(parent);
    m_template->setObjectName(QStringLiteral("reportTemplate"));
    for (const auto& known : templates())
        m_template->addItem(QLatin1String(known.text));
    m_template->addItem(QStringLiteral("My own choice"));
    field(column, QStringLiteral("Start from"), m_template);

    m_parts = new QListWidget(parent);
    m_parts->setObjectName(QStringLiteral("reportParts"));
    m_parts->setProperty("role", "ticks");
    m_parts->setAccessibleName(QStringLiteral("Parts of the report, in order"));
    m_parts->setDragDropMode(QAbstractItemView::InternalMove);
    m_parts->setDefaultDropAction(Qt::MoveAction);
    m_parts->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_parts->setFixedHeight(int(std::size(kParts)) * 30 + 8);
    m_parts->installEventFilter(this);
    column->addWidget(m_parts);
    auto* hint = typedLabel(QStringLiteral("Drag a part to move it. Click one to see it in the preview."), "dim", parent);
    hint->setWordWrap(true);
    column->addWidget(hint);

    const auto saved = viewPreferences();
    m_charts = new QCheckBox(QStringLiteral("Show charts"), parent);
    m_charts->setObjectName(QStringLiteral("reportCharts"));
    m_charts->setChecked(saved->value(preference("charts"), true).toBool());
    column->addWidget(m_charts);
    connect(m_charts, &QCheckBox::toggled, this, &ReportDialog::refreshPreview);

    // As it was left; a part that is new in this version is put in.
    QVector<ReportPart> order;
    QVector<ReportPart> chosen = allReportParts();
    for (const auto& id : saved->value(preference("order")).toStringList())
        for (const auto& known : kParts)
            if (id == QLatin1String(known.id) && !order.contains(known.part))
                order << known.part;
    for (const auto& id : saved->value(preference("left_out")).toStringList())
        chosen.removeIf([&](ReportPart part) { return idOf(part) == id; });
    for (const auto part : allReportParts())
        if (!order.contains(part))
            order << part;
    setParts(order, chosen);
    showTemplate();

    connect(m_template, &QComboBox::activated, this, &ReportDialog::applyTemplate);
    connect(m_parts, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
        if (m_filling)
            return;
        if (item->checkState() == Qt::Checked)
            m_goTo = item->data(kPartRole).toInt();
        showTemplate();
        refreshPreview();
    });
    connect(m_parts->model(), &QAbstractItemModel::rowsMoved, this, [this] {
        showTemplate();
        refreshPreview();
    });
    connect(m_parts, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (item->checkState() != Qt::Checked)
            return;
        showTables(false);
        m_pages->goToPart(item->data(kPartRole).toInt());
    });
    setContextMenu(m_parts, [this](QMenu& menu, const QModelIndex& index) {
        const auto add = [&](const QString& text, bool possible, std::function<void()> work) {
            auto* action = menu.addAction(text);
            action->setEnabled(possible);
            connect(action, &QAction::triggered, this, std::move(work));
        };
        if (index.isValid()) {
            add(QStringLiteral("Move up"), index.row() > 0, [this] { movePart(-1); });
            add(QStringLiteral("Move down"), index.row() + 1 < m_parts->count(), [this] { movePart(1); });
            menu.addSeparator();
        }
        const auto all = [this](Qt::CheckState state) {
            QVector<ReportPart> order;
            for (int row = 0; row < m_parts->count(); ++row)
                order << ReportPart(m_parts->item(row)->data(kPartRole).toInt());
            setParts(order, state == Qt::Checked ? order : QVector<ReportPart>{});
            showTemplate();
            refreshPreview();
        };
        add(QStringLiteral("Tick all"), true, [all] { all(Qt::Checked); });
        add(QStringLiteral("Untick all"), true, [all] { all(Qt::Unchecked); });
        add(QStringLiteral("Usual order"), true, [this] {
            const auto chosen = contents().parts;
            setParts(allReportParts(), chosen);
            showTemplate();
            refreshPreview();
        });
    });
}

void ReportDialog::buildWords(QVBoxLayout* column)
{
    auto* parent = column->parentWidget();
    const auto line = [&](const char* id, const QString& name, const QString& text, const QString& hint) {
        auto* edit = new QLineEdit(text, parent);
        edit->setObjectName(QLatin1String(id));
        edit->setPlaceholderText(hint);
        edit->setMaxLength(120);
        field(column, name, edit);
        connect(edit, &QLineEdit::textChanged, this, &ReportDialog::refreshPreview);
        return edit;
    };
    m_title = line("reportTitle", QStringLiteral("Title"), {}, m_setup.project);
    m_introduction = new QPlainTextEdit(parent);
    m_introduction->setObjectName(QStringLiteral("reportIntroduction"));
    m_introduction->setPlaceholderText(QStringLiteral("Where and why this survey was made, or a message to the reader"));
    m_introduction->setTabChangesFocus(true);
    m_introduction->setFixedHeight(84);
    field(column, QStringLiteral("Introduction"), m_introduction);
    connect(m_introduction, &QPlainTextEdit::textChanged, this, &ReportDialog::refreshPreview);
    m_preparedBy = line("reportPreparedBy", QStringLiteral("Prepared by"), m_setup.preparedBy, QStringLiteral("Not shown"));
    m_organisation = line("reportOrganisation", QStringLiteral("Organisation"), m_setup.organisation, QStringLiteral("Not shown"));

    column->addWidget(typedLabel(QStringLiteral("Logo"), "small", parent));
    auto* row = new QHBoxLayout;
    row->setSpacing(8);
    m_logoText = typedLabel(QString(), "dim", parent);
    m_logoText->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    row->addWidget(m_logoText, 1);
    m_logoClear = textButton(QStringLiteral("Remove"), parent);
    connect(m_logoClear, &QPushButton::clicked, this, [this] {
        setLogo({});
        refreshPreview();
    });
    row->addWidget(m_logoClear);
    auto* choose = textButton(QStringLiteral("Choose…"), parent);
    choose->setAccessibleName(QStringLiteral("Choose a logo"));
    connect(choose, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Logo for reports"), QFileInfo(m_logoPath).path(),
                                                          QStringLiteral("Pictures (*.png *.jpg *.jpeg *.bmp *.svg)"));
        if (path.isEmpty())
            return;
        setLogo(path);
        if (m_logo.isNull())
            notify::warning(this, QStringLiteral("Could not use this logo"),
                            QStringLiteral("%1 could not be read as a picture.").arg(QFileInfo(path).fileName()));
        refreshPreview();
    });
    row->addWidget(choose);
    column->addLayout(row);
    setLogo(viewPreferences()->value(preference("logo")).toString());
}

void ReportDialog::buildFormat(QVBoxLayout* column)
{
    auto* parent = column->parentWidget();
    const auto saved = viewPreferences();
    auto* formats = new QHBoxLayout;
    formats->setSpacing(24);
    for (const auto& format : kFormats) {
        auto* box = new QCheckBox(QLatin1String(format.text), parent);
        box->setObjectName(QStringLiteral("reportFormat_%1").arg(QLatin1String(format.id)));
        box->setToolTip(QLatin1String(format.tip));
        box->setChecked(saved->value(preference(format.id), true).toBool());
        connect(box, &QCheckBox::toggled, this, [this] {
            const auto chosen = this->formats();
            if (chosen.any())
                showTables(!chosen.pdf && !chosen.word);
            fillTable();
            refresh();
        });
        formats->addWidget(box);
        m_formats.push_back({box, format.held});
    }
    formats->addStretch();
    column->addLayout(formats);

    auto* paper = new QHBoxLayout;
    paper->setSpacing(8);
    m_paper = new QComboBox(parent);
    m_paper->setObjectName(QStringLiteral("reportPaper"));
    m_paper->setAccessibleName(QStringLiteral("Paper"));
    m_paper->addItem(QStringLiteral("A4"), int(QPageSize::A4));
    m_paper->addItem(QStringLiteral("A3"), int(QPageSize::A3));
    m_paper->addItem(QStringLiteral("Letter"), int(QPageSize::Letter));
    m_paper->addItem(QStringLiteral("Legal"), int(QPageSize::Legal));
    const int usual = QLocale::system().measurementSystem() == QLocale::ImperialUSSystem ? int(QPageSize::Letter)
                                                                                          : int(QPageSize::A4);
    m_paper->setCurrentIndex(std::max(0, m_paper->findData(saved->value(preference("paper"), usual).toInt())));
    paper->addWidget(m_paper, 1);
    m_turn = new QComboBox(parent);
    m_turn->setObjectName(QStringLiteral("reportOrientation"));
    m_turn->setAccessibleName(QStringLiteral("Orientation"));
    m_turn->addItem(QStringLiteral("Portrait"));
    m_turn->addItem(QStringLiteral("Landscape"));
    m_turn->setCurrentIndex(saved->value(preference("landscape"), false).toBool() ? 1 : 0);
    paper->addWidget(m_turn, 1);
    column->addLayout(paper);
    connect(m_paper, &QComboBox::currentIndexChanged, this, &ReportDialog::refreshPreview);
    connect(m_turn, &QComboBox::currentIndexChanged, this, &ReportDialog::refreshPreview);

    m_name = new QLineEdit(parent);
    m_name->setObjectName(QStringLiteral("reportName"));
    m_name->setMaxLength(120);
    field(column, QStringLiteral("File name"), m_name);
    auto* where = new QHBoxLayout;
    where->setSpacing(8);
    m_folderText = typedLabel(QString(), "dim", parent);
    m_folderText->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    where->addWidget(m_folderText, 1);
    auto* change = textButton(QStringLiteral("Change folder…"), parent);
    connect(change, &QPushButton::clicked, this, [this] {
        const QString folder = QFileDialog::getExistingDirectory(this, QStringLiteral("Folder for reports"), m_folder);
        if (!folder.isEmpty()) {
            m_folder = folder;
            showFolder();
        }
    });
    where->addWidget(change);
    column->addLayout(where);
}

// ---- The right side ------------------------------------------------------------

QWidget* ReportDialog::buildPreview()
{
    auto* side = new QWidget(this);
    side->setObjectName(QStringLiteral("reportRight"));
    auto* column = new QVBoxLayout(side);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    auto* bar = new QWidget(side);
    bar->setObjectName(QStringLiteral("reportBar"));
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(16, 8, 16, 8);
    row->setSpacing(8);
    auto* tabs = new QFrame(bar);
    tabs->setProperty("role", "segmented");
    auto* both = new QHBoxLayout(tabs);
    both->setContentsMargins(3, 3, 3, 3);
    both->setSpacing(4);
    m_pagesTab = new QPushButton(QStringLiteral("Pages"), tabs);
    m_pagesTab->setObjectName(QStringLiteral("reportPagesTab"));
    m_pagesTab->setToolTip(QStringLiteral("The PDF and Word document"));
    m_tablesTab = new QPushButton(QStringLiteral("Tables"), tabs);
    m_tablesTab->setObjectName(QStringLiteral("reportTablesTab"));
    m_tablesTab->setToolTip(QStringLiteral("The CSV files"));
    both->addWidget(m_pagesTab);
    both->addWidget(m_tablesTab);
    connect(m_pagesTab, &QPushButton::clicked, this, [this] { showTables(false); });
    connect(m_tablesTab, &QPushButton::clicked, this, [this] { showTables(true); });
    row->addWidget(tabs);
    m_place = typedLabel(QString(), "small", bar);
    m_place->setObjectName(QStringLiteral("reportPlace"));
    row->addSpacing(8);
    row->addWidget(m_place);
    row->addStretch(1);

    m_zoomTools = bare(bar);
    auto* zoom = new QHBoxLayout(m_zoomTools);
    zoom->setContentsMargins(0, 0, 0, 0);
    zoom->setSpacing(4);
    const auto step = [&](const QString& sign, const QString& tip, int by) {
        auto* button = textButton(sign, m_zoomTools);
        button->setToolTip(tip);
        button->setAccessibleName(tip);
        button->setFixedWidth(34);
        connect(button, &QPushButton::clicked, this, [this, by] { m_pages->zoomBy(by); });
        zoom->addWidget(button);
    };
    step(QStringLiteral("−"), QStringLiteral("Smaller (Ctrl+wheel)"), -1);
    m_zoomText = typedLabel(QString(), "small", m_zoomTools);
    m_zoomText->setAlignment(Qt::AlignCenter);
    m_zoomText->setFixedWidth(44);
    zoom->addWidget(m_zoomText);
    step(QStringLiteral("+"), QStringLiteral("Larger (Ctrl+wheel)"), 1);
    m_fit = textButton(QStringLiteral("Fit width"), m_zoomTools);
    connect(m_fit, &QPushButton::clicked, this, [this] { m_pages->setZoom(0); });
    zoom->addSpacing(4);
    zoom->addWidget(m_fit);
    row->addWidget(m_zoomTools);
    column->addWidget(bar);

    m_views = new QStackedWidget(side);
    m_pages = new ReportPreview(m_views);
    connect(m_pages, &ReportPreview::viewChanged, this, [this] {
        const auto& pages = m_pages->pages();
        if (m_views->currentIndex() == 0)
            m_place->setText(pages ? QStringLiteral("Page %1 of %2").arg(m_pages->currentPage() + 1).arg(pages->count())
                                   : QString());
        m_zoomText->setText(QStringLiteral("%1%").arg(qRound(m_pages->zoom() * 100)));
        m_fit->setEnabled(!m_pages->fitsWidth());
    });
    m_views->addWidget(m_pages);

    auto* tables = new QWidget(m_views);
    auto* list = new QVBoxLayout(tables);
    list->setContentsMargins(16, 12, 16, 12);
    list->setSpacing(8);
    m_table = new QComboBox(tables);
    m_table->setObjectName(QStringLiteral("reportTable"));
    m_table->setAccessibleName(QStringLiteral("CSV table"));
    m_table->setMinimumWidth(260);
    connect(m_table, &QComboBox::activated, this, &ReportDialog::fillTable);
    auto* top = new QHBoxLayout;
    top->setSpacing(12);
    top->addWidget(m_table);
    m_tableNote = typedLabel(QString(), "dim", tables);
    top->addWidget(m_tableNote, 1);
    list->addLayout(top);
    m_cells = new QTableWidget(tables);
    m_cells->setObjectName(QStringLiteral("reportCells"));
    m_cells->setAccessibleName(QStringLiteral("Rows of the table"));
    m_cells->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_cells->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_cells->setShowGrid(false);
    m_cells->setWordWrap(false);
    m_cells->verticalHeader()->hide();
    m_cells->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    offerCopy(m_cells);
    list->addWidget(m_cells, 1);
    m_views->addWidget(tables);
    column->addWidget(m_views, 1);
    showTables(false);
    return side;
}

QWidget* ReportDialog::buildFooter()
{
    auto* bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("reportFooter"));
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(20, 12, 20, 12);
    row->setSpacing(8);
    auto* said = new QVBoxLayout;
    said->setSpacing(6);
    m_statusText = typedLabel(QString(), "small", bar);
    m_statusText->setObjectName(QStringLiteral("reportStatus"));
    m_statusText->setWordWrap(true);
    said->addWidget(m_statusText);
    m_progress = new QProgressBar(bar);
    m_progress->setRange(0, 0);
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(4);
    m_progress->hide();
    said->addWidget(m_progress);
    row->addLayout(said, 1);
    m_links = bare(bar);
    auto* links = new QHBoxLayout(m_links);
    links->setContentsMargins(0, 0, 0, 0);
    links->setSpacing(8);
    m_links->hide();
    row->addWidget(m_links);
    row->addSpacing(8);
    auto* close = textButton(QStringLiteral("Close"), bar);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    row->addWidget(close);
    m_print = textButton(QStringLiteral("Print…"), bar);
    m_print->setObjectName(QStringLiteral("reportPrint"));
    connect(m_print, &QPushButton::clicked, this, &ReportDialog::print);
    row->addWidget(m_print);
    m_generate = textButton(QStringLiteral("Generate report"), bar, "primary");
    m_generate->setObjectName(QStringLiteral("reportGenerate"));
    connect(m_generate, &QPushButton::clicked, this, &ReportDialog::generate);
    row->addWidget(m_generate);
    return bar;
}

// ---- Choices -------------------------------------------------------------------

void ReportDialog::cover(const QString& mediaPath)
{
    if (const int at = m_scope->findData(mediaPath); at >= 0)
        m_scope->setCurrentIndex(at);
}

void ReportDialog::setParts(const QVector<ReportPart>& order, const QVector<ReportPart>& chosen)
{
    m_filling = true;
    m_parts->clear();
    for (const auto part : order)
        for (const auto& known : kParts)
            if (known.part == part) {
                auto* item = new QListWidgetItem(QLatin1String(known.text), m_parts);
                item->setData(kPartRole, int(part));
                item->setToolTip(QLatin1String(known.tip));
                // Not a place to drop on, only between.
                item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable | Qt::ItemIsDragEnabled);
                item->setCheckState(chosen.contains(part) ? Qt::Checked : Qt::Unchecked);
            }
    m_filling = false;
}

void ReportDialog::movePart(int step)
{
    const int from = m_parts->currentRow();
    const int to = from + step;
    if (from < 0 || to < 0 || to >= m_parts->count())
        return;
    m_filling = true;
    auto* item = m_parts->takeItem(from);
    m_parts->insertItem(to, item);
    m_parts->setCurrentItem(item);
    m_filling = false;
    m_goTo = item->data(kPartRole).toInt();
    showTemplate();
    refreshPreview();
}

void ReportDialog::applyTemplate(int index)
{
    if (index < 0 || index >= templates().size())
        return;
    setParts(allReportParts(), templates().at(index).parts);
    refreshPreview();
}

void ReportDialog::showTemplate()
{
    const auto parts = contents().parts;
    const auto found = std::find_if(templates().cbegin(), templates().cend(),
                                    [&](const Template& known) { return known.parts == parts; });
    m_template->setCurrentIndex(int(found - templates().cbegin()));  // past the end: my own choice
}

void ReportDialog::setLogo(const QString& path)
{
    m_logoPath.clear();
    m_logo = {};
    if (!path.isEmpty()) {
        QImageReader reader(path);
        reader.setAutoTransform(true);
        // Sharp in print and no larger: it is a few centimetres wide.
        if (const QSize size = reader.size(); size.isValid() && (size.width() > 900 || size.height() > 400))
            reader.setScaledSize(size.scaled(900, 400, Qt::KeepAspectRatio));
        m_logo = reader.read();
        if (!m_logo.isNull())
            m_logoPath = path;
    }
    m_logoText->setText(m_logoPath.isEmpty() ? QStringLiteral("None") : QFileInfo(m_logoPath).fileName());
    m_logoText->setToolTip(QDir::toNativeSeparators(m_logoPath));
    m_logoClear->setVisible(!m_logoPath.isEmpty());
}

ReportContents ReportDialog::contents() const
{
    ReportContents contents;
    contents.parts.clear();
    for (int row = 0; row < m_parts->count(); ++row)
        if (m_parts->item(row)->checkState() == Qt::Checked)
            contents.parts << ReportPart(m_parts->item(row)->data(kPartRole).toInt());
    contents.charts = m_charts->isChecked();
    if (!m_title)
        return contents;  // still being built
    contents.title = m_title->text();
    contents.introduction = m_introduction->toPlainText();
    contents.logo = m_logo;
    contents.paper = QPageSize::PageSizeId(m_paper->currentData().toInt());
    contents.landscape = m_turn->currentIndex() == 1;
    return contents;
}

ReportFormats ReportDialog::formats() const
{
    ReportFormats formats;
    for (const auto& [box, held] : m_formats)
        formats.*held = box->isChecked();
    return formats;
}

ReportDialog::Period ReportDialog::period() const
{
    const int days = m_period->currentData().toInt();
    if (days == kDates)
        return {m_from->date(), m_to->date()};
    return days >= 0 ? Period{QDate::currentDate().addDays(-days), {}} : Period{};
}

QStringList ReportDialog::chosenMedia() const
{
    const QVariant scope = m_scope->currentData();
    if (scope != QVariant(kSeveral))
        return scope.toString().isEmpty() ? QStringList() : QStringList{scope.toString()};
    QStringList chosen;
    for (int row = 0; row < m_several->count(); ++row)
        if (m_several->item(row)->checkState() == Qt::Checked)
            chosen << m_several->item(row)->data(Qt::UserRole).toString();
    return chosen;
}

bool ReportDialog::anythingChosen() const
{
    return m_scope->currentData() != QVariant(kSeveral) || !chosenMedia().isEmpty();
}

QString ReportDialog::coverText() const
{
    const auto chosen = chosenMedia();
    if (m_scope->currentData() != QVariant(kSeveral))
        return m_scope->currentText();
    if (chosen.size() == 1)
        for (const auto& [name, path] : m_setup.media)
            if (path == chosen.first())
                return name;
    return QStringLiteral("%1 items").arg(chosen.size());
}

QString ReportDialog::fileName() const
{
    const QString given = m_name->text().trimmed();
    if (!given.isEmpty())
        return application::ProjectLayout::folderNameFor(given);
    const QString about = chosenMedia().size() == 1 ? coverText() : m_setup.project;
    return QStringLiteral("%1 report %2").arg(application::ProjectLayout::folderNameFor(about),
                                              QDate::currentDate().toString(Qt::ISODate));
}

void ReportDialog::applyWords(application::ReportRequest& request) const
{
    request.preparedBy = m_preparedBy->text().trimmed();
    request.organisation = m_organisation->text().trimmed();
    request.itemsInProject = int(m_setup.media.size());
}

void ReportDialog::saveChoices() const
{
    const auto preferences = viewPreferences();
    QStringList order;
    QStringList leftOut;
    for (int row = 0; row < m_parts->count(); ++row) {
        const QString id = idOf(ReportPart(m_parts->item(row)->data(kPartRole).toInt()));
        order << id;
        if (m_parts->item(row)->checkState() != Qt::Checked)
            leftOut << id;
    }
    preferences->setValue(preference("order"), order);
    preferences->setValue(preference("left_out"), leftOut);
    preferences->setValue(preference("charts"), m_charts->isChecked());
    preferences->setValue(preference("logo"), m_logoPath);
    preferences->setValue(preference("paper"), m_paper->currentData());
    preferences->setValue(preference("landscape"), m_turn->currentIndex() == 1);
    if (formats().any())
        for (std::size_t at = 0; at < std::size(kFormats); ++at)
            preferences->setValue(preference(kFormats[at].id), m_formats.at(qsizetype(at)).first->isChecked());
}

void ReportDialog::showFolder()
{
    const QString folder = QDir::toNativeSeparators(m_folder);
    m_folderText->setText(m_folderText->fontMetrics().elidedText(QStringLiteral("In %1").arg(folder), Qt::ElideMiddle, 176));
    m_folderText->setToolTip(folder);
}

void ReportDialog::refresh()
{
    const bool any = formats().any();
    const bool covers = anythingChosen();
    m_choices->setEnabled(!m_writing);
    m_generate->setEnabled(any && covers && !m_writing);
    m_generate->setToolTip(!covers ? QStringLiteral("Tick what the report covers first")
                           : any   ? QString()
                                   : QStringLiteral("Choose PDF, Word or CSV first"));
    m_print->setEnabled(m_preview.pages && covers && !m_soon.isActive() && !m_composing && !m_writing);
    m_name->setPlaceholderText(fileName());
    if (m_title)
        m_title->setPlaceholderText(chosenMedia().size() == 1 ? coverText() : m_setup.project);
}

// ---- The preview ---------------------------------------------------------------

void ReportDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    if (m_shown)
        return;
    m_shown = true;
    const auto chosen = formats();
    showTables(chosen.csv && !chosen.pdf && !chosen.word);
    // Once the window is on screen: saving may need to ask something.
    QTimer::singleShot(0, this, &ReportDialog::readProject);
}

void ReportDialog::done(int result)
{
    saveChoices();
    QDialog::done(result);
}

bool ReportDialog::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Wheel && watched != m_parts) {
        event->ignore();  // on to the scroll area
        return true;
    }
    if (watched == m_parts && event->type() == QEvent::KeyPress) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->modifiers() == Qt::AltModifier && (key->key() == Qt::Key_Up || key->key() == Qt::Key_Down)) {
            movePart(key->key() == Qt::Key_Up ? -1 : 1);
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void ReportDialog::scopeChanged()
{
    refresh();
    if (m_shown)
        readProject();
}

void ReportDialog::readProject()
{
    ++m_reading;  // what is being read now is for an earlier choice
    m_report.reset();
    m_soon.stop();
    if (!anythingChosen()) {
        m_preview = {};
        m_pages->setPages({}, QStringLiteral("Tick the videos and sequences to report on"));
        fillTable();
        refresh();
        return;
    }
    if (!m_preview.pages)
        m_pages->setPages({}, QStringLiteral("Reading the project…"));
    auto request = m_setup.prepare(chosenMedia());
    if (!request) {
        m_preview = {};
        m_pages->setPages({}, QStringLiteral("Nothing to show: your last edits could not be saved"));
        refresh();
        return;
    }
    applyWords(*request);
    m_place->setText(QStringLiteral("Reading the project…"));
    refresh();
    QThreadPool::globalInstance()->start([guard = QPointer<ReportDialog>(this), request = *request, reading = m_reading] {
        const auto report = std::make_shared<const application::ProjectReport>(application::buildProjectReport(request));
        QMetaObject::invokeMethod(qApp, [guard, report, reading] {
            if (!guard || guard->m_reading != reading)
                return;
            guard->m_report = report;
            guard->makePreview();
        }, Qt::QueuedConnection);
    });
}

void ReportDialog::refreshPreview()
{
    if (!m_shown)
        return;
    if (m_report)
        m_soon.start();
    refresh();
}

void ReportDialog::makePreview()
{
    if (!m_report)
        return;
    if (m_composing) {
        m_composeAgain = true;
        return;
    }
    m_composing = true;
    m_composeAgain = false;
    refresh();
    QThreadPool::globalInstance()->start([guard = QPointer<ReportDialog>(this), read = m_report, contents = contents(),
                                         period = period(), words = [this] {
                                             application::ReportRequest request;
                                             applyWords(request);
                                             return request;
                                         }(), reading = m_reading] {
        auto report = *read;
        application::limitActivity(report, period.from, period.to);
        report.request.preparedBy = words.preparedBy;
        report.request.organisation = words.organisation;
        Preview made;
        made.pages = std::make_shared<ReportPages>(composeReport(report, contents));
        made.pages->moveTo(qApp->thread());
        made.tables = reportTables(report, contents);
        QMetaObject::invokeMethod(qApp, [guard, made, reading] {
            if (!guard)
                return;
            guard->m_composing = false;
            if (guard->m_reading == reading) {
                guard->m_preview = made;
                guard->m_pages->setPages(made.pages);
                if (guard->m_goTo >= 0 && !guard->m_composeAgain)
                    guard->m_pages->goToPart(std::exchange(guard->m_goTo, -1));
                guard->fillTable();
            }
            guard->refresh();
            if (guard->m_composeAgain)
                guard->makePreview();
        }, Qt::QueuedConnection);
    });
}

void ReportDialog::showTables(bool tables)
{
    m_views->setCurrentIndex(tables ? 1 : 0);
    restyle(m_pagesTab, tables ? "segment" : "segmentActive");
    restyle(m_tablesTab, tables ? "segmentActive" : "segment");
    m_zoomTools->setVisible(!tables);
    if (tables)
        m_place->setText(QString());
    else
        emit m_pages->viewChanged();
}

void ReportDialog::fillTable()
{
    const QString shown = m_table->currentData().toString();
    {
        const QSignalBlocker quiet(m_table);
        m_table->clear();
        for (const auto& table : std::as_const(m_preview.tables))
            m_table->addItem(QStringLiteral("%1  (%2)").arg(table.file, number(table.rows.size())), table.file);
        m_table->setCurrentIndex(m_preview.tables.isEmpty() ? -1 : std::max(0, m_table->findData(shown)));
    }
    m_cells->clear();
    m_cells->setRowCount(0);
    m_cells->setColumnCount(0);
    const int at = m_table->currentIndex();
    if (at < 0) {
        m_tableNote->clear();
        return;
    }
    const auto& table = m_preview.tables.at(at);
    const int rows = int(std::min<qsizetype>(kRowsShown, table.rows.size()));
    QStringList notes;
    if (!formats().csv)
        notes << QStringLiteral("Tick CSV on the left to save these tables.");
    if (rows < table.rows.size())
        notes << QStringLiteral("The first %1 of %2 rows are shown here.").arg(number(rows), number(table.rows.size()));
    m_tableNote->setText(notes.join(QLatin1Char(' ')));
    m_cells->setColumnCount(int(table.header.size()));
    m_cells->setHorizontalHeaderLabels(table.header);
    m_cells->setRowCount(rows);
    for (int row = 0; row < rows; ++row)
        for (int column = 0; column < table.header.size(); ++column) {
            const QString text = table.rows.at(row).value(column);
            auto* cell = new QTableWidgetItem(QString(text).replace(QLatin1Char('\n'), QLatin1Char(' ')));
            cell->setToolTip(Qt::convertFromPlainText(text, Qt::WhiteSpaceNormal));
            m_cells->setItem(row, column, cell);
        }
    m_cells->resizeColumnsToContents();
    for (int column = 0; column < m_cells->columnCount(); ++column)
        m_cells->setColumnWidth(column, std::clamp(m_cells->columnWidth(column) + 12, 72, 340));
}

// ---- Writing and printing --------------------------------------------------------

void ReportDialog::generate()
{
    if (m_writing)
        return;
    saveChoices();
    // Read again rather than reused: detection may have finished meanwhile.
    auto request = m_setup.prepare(chosenMedia());
    if (!request)
        return;
    applyWords(*request);
    const auto days = period();
    request->from = days.from;
    request->to = days.to;

    m_writing = true;
    m_progress->show();
    m_links->hide();
    m_statusText->setText(QStringLiteral("Starting…"));
    refresh();
    // The window can be closed meanwhile: the report is still written.
    const QPointer<ReportDialog> guard(this);
    QThreadPool::globalInstance()->start([guard, request = *request, contents = contents(), formats = formats(),
                                         folder = m_folder, name = fileName(), covers = coverText(), done = m_setup.done] {
        const auto onScreen = [guard](auto work) {
            QMetaObject::invokeMethod(qApp, [guard, work] {
                if (guard)
                    work(guard.data());
            }, Qt::QueuedConnection);
        };
        const auto outcome = generateReport(request, contents, formats, folder, name, [&onScreen](const QString& what) {
            onScreen([what](ReportDialog* dialog) { dialog->m_statusText->setText(what); });
        });
        QMetaObject::invokeMethod(qApp, [guard, outcome, covers, done] {
            if (guard)
                guard->finish(outcome);
            if (done)
                done(outcome, covers, !guard.isNull());
        }, Qt::QueuedConnection);
    });
}

void ReportDialog::finish(const ReportOutcome& outcome)
{
    m_writing = false;
    m_progress->hide();
    refresh();
    QStringList said;
    if (!outcome.written.isEmpty()) {
        // The folder of tables shares the name of the other two.
        QString name = QFileInfo(outcome.written.first()).isDir() ? QFileInfo(outcome.written.first()).fileName()
                                                                  : QFileInfo(outcome.written.first()).completeBaseName();
        said << QStringLiteral("Ready: %1").arg(name);
    }
    said << outcome.errors;
    m_statusText->setText(said.join(QLatin1Char('\n')));
    // The buttons for what was just written.
    auto* links = static_cast<QHBoxLayout*>(m_links->layout());
    emptyRow(links);
    const auto link = [&](const QString& text, Glyph glyph, std::function<void()> work) {
        auto* button = textButton(text, m_links);
        button->setAutoDefault(false);
        setLabelIcon(button, glyph, 15, palette::TextSecondary, palette::TextPrimary);
        connect(button, &QPushButton::clicked, this, std::move(work));
        links->addWidget(button);
    };
    for (const auto& path : outcome.written) {
        const QFileInfo file(path);
        const QString kind = file.isDir()                              ? QStringLiteral("Open tables")
                             : file.suffix() == QLatin1String("pdf") ? QStringLiteral("Open PDF")
                                                                     : QStringLiteral("Open in Word");
        link(kind, file.isDir() ? Glyph::Columns : Glyph::Report, [this, path] { openFile(path); });
    }
    if (!outcome.written.isEmpty())
        link(QStringLiteral("Show in folder"), Glyph::Files, [path = outcome.written.first()] { showInFolder(path); });
    m_links->setVisible(!outcome.written.isEmpty());
}

void ReportDialog::print()
{
    if (!m_preview.pages)
        return;
    saveChoices();
    if (QPrinterInfo::availablePrinterNames().isEmpty()) {
        notify::warning(this, QStringLiteral("No printer found"),
                        QStringLiteral("Add a printer in Windows settings, or generate a PDF and print that elsewhere."));
        return;
    }
    const auto pages = m_preview.pages;
    QPrinter printer(QPrinter::HighResolution);
    printer.setPageLayout(pages->layout());
    printer.setDocName(fileName());
    printer.setFromTo(1, pages->count());
    QPrintDialog dialog(&printer, this);
    dialog.setOption(QAbstractPrintDialog::PrintPageRange);
    dialog.setMinMax(1, pages->count());
    if (dialog.exec() != QDialog::Accepted)
        return;
    m_links->hide();
    m_statusText->setText(QStringLiteral("Printing…"));
    m_statusText->repaint();
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool printed = printPages(*pages, printer);
    QApplication::restoreOverrideCursor();
    if (!printed) {
        m_statusText->setText(QStringLiteral("The report was not printed. Check the printer and try again."));
        return;
    }
    m_statusText->setText(QStringLiteral("Sent to %1").arg(printer.printerName()));
    if (m_setup.printed)
        m_setup.printed(coverText());
}

void ReportDialog::openFile(const QString& path)
{
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
        notify::warning(this, QStringLiteral("Could not open the report"),
                        QStringLiteral("Nothing on this computer opens %1.").arg(QDir::toNativeSeparators(path)));
}

}  // namespace aquatrack::ui
