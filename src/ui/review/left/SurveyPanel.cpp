#include "ui/review/left/SurveyPanel.h"

#include "ui/AppTheme.h"
#include "ui/common/Glyphs.h"
#include "ui/common/SectionHeader.h"
#include "ui/common/SectionSorter.h"
#include "ui/common/Widgets.h"
#include "ui/common/ContextMenu.h"

#include <QDir>
#include <QMenu>
#include <QComboBox>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QPainter>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>
#include <limits>

using namespace aquatrack::ui;

namespace {

constexpr int kEntryHeight = 30;
constexpr int kFewestEntries = 4;  // shown even in a short window
constexpr int kMostEntries = 10;   // longer lists scroll, however tall the window
constexpr int kMargin = 16;        // one left edge for titles and what is under them
constexpr int kTrailingRole = Qt::UserRole + 1;
constexpr int kPathRole = Qt::UserRole + 20;
constexpr int kNotedHeight = 48;  // a row with its comment or tags under the name
constexpr int kTakesNotesRole = Qt::UserRole + 21;
constexpr int kCommentRole = Qt::UserRole + 22;
constexpr int kTagsRole = Qt::UserRole + 23;

bool isNoted(const QModelIndex& index)
{
    return !index.data(kCommentRole).toString().isEmpty() || !index.data(kTagsRole).toStringList().isEmpty();
}

// A layout-only container; plain QWidgets otherwise take the canvas colour.
QWidget* bare(QWidget* parent)
{
    auto* widget = new QWidget(parent);
    widget->setProperty("role", "bare");
    return widget;
}

// A name on the left, its figure on the right.
QWidget* figureRow(const QString& name, QLabel*& value, QWidget* parent)
{
    auto* row = bare(parent);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 4, 0, 4);
    layout->setSpacing(8);
    layout->addWidget(typedLabel(name, "small", row));
    layout->addStretch();
    value = typedLabel(QStringLiteral("—"), "small", row);
    value->setStyleSheet(QStringLiteral("font-weight:600;color:%1").arg(palette::TextPrimary.name()));
    layout->addWidget(value);
    return row;
}

// A clip row: the label, elided in the middle so the clip number and the
// extension survive, and the duration right-aligned in a fixed column. Tags
// and the comment go on a second line.
class EntryDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const override
    {
        return {0, isNoted(index) ? kNotedHeight : kEntryHeight};
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRectF row = QRectF(option.rect).adjusted(2, 1, -2, -1);
        const bool selected = option.state & QStyle::State_Selected;
        const bool hovered = option.state & QStyle::State_MouseOver;
        if (selected || hovered) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(selected ? palette::AccentTint : palette::Surface);
            painter->drawRoundedRect(row, 8, 8);
        }

        QFont font = option.font;
        font.setPixelSize(12);
        const QFontMetrics metrics(font);
        const QString trailing = index.data(kTrailingRole).toString();
        const int trailingWidth = trailing.isEmpty() ? 0 : metrics.horizontalAdvance(trailing);
        const bool noted = isNoted(index);
        const QRectF text = row.adjusted(10, noted ? 5 : 0, -10, noted ? -23 : 0);
        painter->setFont(font);
        if (!trailing.isEmpty()) {
            painter->setPen(selected ? palette::TextSecondary : palette::TextDim);
            painter->drawText(text, Qt::AlignRight | Qt::AlignVCenter, trailing);
        }
        const int labelWidth = int(text.width()) - (trailingWidth > 0 ? trailingWidth + 12 : 0);
        painter->setPen(selected ? palette::TextPrimary : palette::TextSecondary);
        painter->drawText(QRectF(text.left(), text.top(), labelWidth, text.height()),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          metrics.elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideMiddle,
                                             labelWidth));
        if (noted)
            paintNote(painter, QRectF(text.left(), text.bottom() + 1, text.width(), 17), index);
        painter->restore();
    }

private:
    // Tags first, then as much of the comment as fits.
    static void paintNote(QPainter* painter, const QRectF& line, const QModelIndex& index)
    {
        QFont font = painter->font();
        font.setPixelSize(11);
        painter->setFont(font);
        const QFontMetrics metrics(font);
        double left = line.left();
        const auto part = [&](Glyph glyph, const QString& text, const QColor& colour) {
            const double room = line.right() - left - 16;
            if (text.isEmpty() || room < 12)
                return;
            paintGlyph(*painter, glyph, QRectF(left, line.center().y() - 6, 12, 12), colour);
            const QString shown = metrics.elidedText(text, Qt::ElideRight, int(room));
            painter->setPen(colour);
            painter->drawText(QRectF(left + 16, line.top(), room, line.height()), Qt::AlignLeft | Qt::AlignVCenter,
                              shown);
            left += 16 + metrics.horizontalAdvance(shown) + 10;
        };
        part(Glyph::Relabel, index.data(kTagsRole).toStringList().join(QStringLiteral(", ")), palette::Accent);
        part(Glyph::Comment, index.data(kCommentRole).toString().simplified(), palette::TextDim);
    }
};

}  // namespace

SurveyPanel::SurveyPanel(QWidget* parent) : QFrame(parent)
{
    setFixedWidth(248);
    // Scoped to this panel: an unscoped rule cascades onto every child and
    // strips buttons (the primary gradient included) of their background.
    setStyleSheet(QStringLiteral("SurveyPanel { background: transparent; }"));

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFrameShape(QFrame::NoFrame);

    // One panel, like VS Code's side bar: the sections inside it are not
    // boxed; their headers (with a hairline above) divide them.
    scroll->viewport()->setProperty("role", "bare");
    auto* content = bare(scroll);
    auto* column = new QVBoxLayout(content);
    column->setContentsMargins(0, 4, 0, 8);
    column->setSpacing(0);

    // ---- What is open --------------------------------------------------
    auto* sequenceCard = bare(content);
    auto* sequenceBody = new QVBoxLayout(sequenceCard);
    sequenceBody->setContentsMargins(kMargin, 0, 4, 12);
    // Spare height goes to the clips first, up to their limit, and what is
    // left over to the bottom of the panel.
    sequenceBody->setSizeConstraint(QLayout::SetMinAndMaxSize);
    sequenceBody->setSpacing(4);
    m_sequenceName = typedLabel(QStringLiteral("No sequence loaded"), "body", sequenceCard);
    m_sequenceName->setStyleSheet(QStringLiteral("font-weight:600"));
    m_sequenceName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    sequenceBody->addWidget(m_sequenceName);
    m_sequenceDetail = typedLabel(QString(), "dim", sequenceCard);
    m_sequenceDetail->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    sequenceBody->addWidget(m_sequenceDetail);
    sequenceBody->addSpacing(8);
    m_sequenceFiles = new QListWidget(sequenceCard);
    m_sequenceFiles->setAccessibleName(QStringLiteral("Clips in this sequence"));
    m_sequenceFiles->setObjectName(QStringLiteral("sequenceFiles"));
    m_sequenceFiles->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    m_sequenceFiles->setSelectionMode(QAbstractItemView::SingleSelection);
    m_sequenceFiles->setFrameShape(QFrame::NoFrame);
    m_sequenceFiles->setUniformItemSizes(true);
    m_sequenceFiles->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_sequenceFiles->setMouseTracking(true);
    m_sequenceFiles->setItemDelegate(new EntryDelegate(m_sequenceFiles));
    m_sequenceFiles->setStyleSheet(QStringLiteral(
        "QListWidget#sequenceFiles { background: transparent; border: none; }"));
    connect(m_sequenceFiles, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        const int frame = item->data(Qt::UserRole).toInt();
        if (frame > 0)
            emit sequenceFileRequested(frame);
    });
    // The row in blue is the clip on screen, so a right click leaves it be.
    aquatrack::ui::setContextMenu(
        m_sequenceFiles,
        [this](QMenu& menu, const QModelIndex& index) {
            if (!index.isValid())
                return;
            const int frame = index.data(Qt::UserRole).toInt();
            const QString path = index.data(kPathRole).toString();
            if (frame > 0)
                menu.addAction(QStringLiteral("Go to this clip"), this, [this, frame] { emit sequenceFileRequested(frame); });
            if (path.isEmpty())
                return;
            if (index.data(kTakesNotesRole).toBool()) {
                menu.addSeparator();
                menu.addAction(index.data(kCommentRole).toString().isEmpty() ? QStringLiteral("Add comment…")
                                                                             : QStringLiteral("Edit comment…"),
                               this, [this, path] { emit commentRequested(path); });
                auto* tags = menu.addMenu(QStringLiteral("Tags"));
                roundMenu(tags);
                const QStringList chosen = index.data(kTagsRole).toStringList();
                for (const auto& tag : m_tagChoices) {
                    auto* action = tags->addAction(QString(tag).replace(QLatin1Char('&'), QLatin1String("&&")));
                    action->setCheckable(true);
                    action->setChecked(chosen.contains(tag, Qt::CaseInsensitive));
                    connect(action, &QAction::triggered, this,
                            [this, path, tag](bool on) { emit tagToggled(path, tag, on); });
                }
                tags->addSeparator();
                tags->addAction(QStringLiteral("New tag…"), this, [this, path] { emit newTagRequested(path); });
                menu.addSeparator();
            }
            menu.addAction(QStringLiteral("Show in folder"), this, [path] { aquatrack::ui::showInFolder(path); });
            menu.addSeparator();
            menu.addAction(QStringLiteral("Copy file path"), this,
                           [path] { aquatrack::ui::copyText(QDir::toNativeSeparators(path)); });
        },
        aquatrack::ui::RightClick::LeavesSelection);
    sequenceBody->addWidget(m_sequenceFiles);
    addSection(QStringLiteral("sequence"), QStringLiteral("Sequence"), sequenceCard, column, content);

    // ---- What it adds up to --------------------------------------------
    auto* summaryCard = bare(content);
    auto* summaryBody = new QVBoxLayout(summaryCard);
    summaryBody->setContentsMargins(kMargin, 0, kMargin, 12);
    summaryBody->setSpacing(0);
    // How far the checking has got comes first: it is what the page is for.
    auto* progress = new QHBoxLayout;
    m_checked = typedLabel(QString(), "body", summaryCard);
    m_checked->setStyleSheet(QStringLiteral("font-weight:600"));
    progress->addWidget(m_checked);
    progress->addStretch();
    m_left = typedLabel(QString(), "dim", summaryCard);
    progress->addWidget(m_left);
    summaryBody->addLayout(progress);
    summaryBody->addSpacing(8);
    m_progress = new RatioBar(summaryCard, 4);
    summaryBody->addWidget(m_progress);
    summaryBody->addSpacing(8);
    summaryBody->addWidget(figureRow(QStringLiteral("Boxes"), m_annotationCount, summaryCard));
    summaryBody->addWidget(figureRow(QStringLiteral("Tracks"), m_trackCount, summaryCard));
    summaryBody->addWidget(figureRow(QStringLiteral("Most in one frame"), m_peakCount, summaryCard));
    summaryBody->addWidget(figureRow(QStringLiteral("Species"), m_speciesCount, summaryCard));
    summaryBody->addWidget(figureRow(QStringLiteral("Events"), m_eventCount, summaryCard));
    summaryBody->addWidget(figureRow(QStringLiteral("Ready for training"), m_trainingReady, summaryCard));
    m_trainingReady->setObjectName(QStringLiteral("trainingReady"));
    addSection(QStringLiteral("summary"), QStringLiteral("Summary"), summaryCard, column, content);

    // ---- What is drawn ---------------------------------------------------
    auto* filterCard = bare(content);
    auto* filterBody = new QVBoxLayout(filterCard);
    filterBody->setContentsMargins(kMargin, 0, kMargin, 12);
    filterBody->setSpacing(8);

    // Only worth asking when there is more than one (see setSpecies).
    m_speciesFilter = bare(filterCard);
    auto* speciesBody = new QVBoxLayout(m_speciesFilter);
    speciesBody->setContentsMargins(0, 0, 0, 4);
    speciesBody->setSpacing(8);
    speciesBody->addWidget(typedLabel(QStringLiteral("Species"), "small", m_speciesFilter));
    m_species = new QComboBox(m_speciesFilter);
    m_species->setAccessibleName(QStringLiteral("Species shown"));
    m_species->addItem(QStringLiteral("All species"), -1);
    connect(m_species, &QComboBox::currentIndexChanged, this, &SurveyPanel::filtersChanged);
    speciesBody->addWidget(m_species);
    m_speciesFilter->hide();
    filterBody->addWidget(m_speciesFilter);

    auto* confidenceHead = new QHBoxLayout;
    confidenceHead->setContentsMargins(0, 0, 0, 0);
    confidenceHead->addWidget(typedLabel(QStringLiteral("Minimum confidence"), "small", filterCard));
    confidenceHead->addStretch();
    m_confidenceValue = typedLabel(QStringLiteral("0.00"), "small", filterCard);
    m_confidenceValue->setStyleSheet(QStringLiteral("font-weight:600;color:%1").arg(palette::TextPrimary.name()));
    confidenceHead->addWidget(m_confidenceValue);
    filterBody->addLayout(confidenceHead);

    m_confidence = new QSlider(Qt::Horizontal, filterCard);
    m_confidence->setObjectName(QStringLiteral("confidenceThreshold"));
    m_confidence->setAccessibleName(QStringLiteral("Lowest confidence shown"));
    m_confidence->setRange(0, 100);
    m_confidence->setValue(0);
    connect(m_confidence, &QSlider::valueChanged, this, [this](int value) {
        m_confidenceValue->setText(QString::number(value / 100.0, 'f', 2));
        emit filtersChanged();
    });
    filterBody->addWidget(m_confidence);

    filterBody->addSpacing(4);

    auto* detections = new ToggleRow(QStringLiteral("Boxes"), true, filterCard);
    auto* tracks = new ToggleRow(QStringLiteral("Track trails"), true, filterCard);
    auto* ids = new ToggleRow(QStringLiteral("Track IDs"), true, filterCard);
    detections->setToolTip(QStringLiteral("Draw a box around each detection"));
    tracks->setToolTip(QStringLiteral("Draw the recent path of each track"));
    ids->setToolTip(QStringLiteral("Label each box with its track ID"));
    m_showDetections = detections->toggle();
    m_showTracks = tracks->toggle();
    m_showIds = ids->toggle();
    for (auto* row : {detections, tracks, ids}) {
        row->setProperty("role", "bare");
        connect(row, &ToggleRow::toggled, this, &SurveyPanel::filtersChanged);
        filterBody->addWidget(row);
    }
    addSection(QStringLiteral("display"), QStringLiteral("Display"), filterCard, column, content);

    column->setStretchFactor(sequenceCard, 100);
    column->addStretch(1);
    scroll->setWidget(content);

    auto* rail = card(this);
    rail->setObjectName(QStringLiteral("surveyRail"));
    auto* railLayout = new QVBoxLayout(rail);
    railLayout->setContentsMargins(1, 1, 1, 1);
    railLayout->addWidget(scroll);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(rail);
    clearSequence();
    setTotals({});
    setTrainingReady(0, 0, 0);
}

void SurveyPanel::setTrainingReady(int frames, int videos, int here)
{
    const QLocale locale = QLocale::system();
    m_trainingReady->setText(frames == 0 ? QStringLiteral("No frames yet")
                                         : QStringLiteral("%1 %2, %3 %4")
                                               .arg(locale.toString(frames),
                                                    frames == 1 ? QStringLiteral("frame") : QStringLiteral("frames"),
                                                    locale.toString(videos),
                                                    videos == 1 ? QStringLiteral("video") : QStringLiteral("videos")));
    QString tip = QStringLiteral("Frames in this project marked complete with F: every fish boxed and "
                                 "checked. %1 of them are in what is open now.")
                      .arg(locale.toString(here));
    if (videos < 2)
        tip += QStringLiteral("\n\nMark frames in at least two videos: one is held back to measure "
                              "whether the retrained detector is better.");
    m_trainingReady->parentWidget()->setToolTip(tip);
}

void SurveyPanel::showEveryBox()
{
    m_species->setCurrentIndex(0);
    m_confidence->setValue(0);
    m_showDetections->setChecked(true);
}

void SurveyPanel::setSequence(const QString& name, const QString& location, const QString& detail,
                              const QVector<Entry>& entries)
{
    m_sequenceName->setText(name.isEmpty() ? QStringLiteral("Unnamed sequence") : name);
    m_sequenceName->setToolTip(location);
    m_sequenceDetail->setText(detail);
    m_sequenceDetail->setVisible(!detail.isEmpty());
    m_sequenceFiles->setUpdatesEnabled(false);
    m_sequenceFiles->clear();
    m_rowsByFrame.clear();
    m_highlightedRow = -1;
    bool notes = false;
    for (int index = 0; index < entries.size(); ++index) {
        const Entry& entry = entries.at(index);
        auto* item = new QListWidgetItem(entry.label, m_sequenceFiles);
        item->setData(Qt::UserRole, entry.frame);
        item->setData(kTrailingRole, entry.trailing);
        item->setData(kPathRole, entry.path);
        item->setData(kTakesNotesRole, entry.takesNotes);
        notes = notes || entry.takesNotes;
        showNote(item, entry.comment, entry.tags);
        if (entry.frame > 0)
            m_rowsByFrame.push_back({entry.frame, index});
    }
    std::sort(m_rowsByFrame.begin(), m_rowsByFrame.end());
    m_sequenceFiles->setUpdatesEnabled(true);
    // An image sequence has thousands of rows, all the same height.
    m_sequenceFiles->setUniformItemSizes(!notes);
    fitSequenceFiles();
}

void SurveyPanel::fitSequenceFiles()
{
    const int rows = m_sequenceFiles->count();
    int height = rows * kEntryHeight;
    if (!m_sequenceFiles->uniformItemSizes())
        for (int row = 0; row < rows; ++row)
            if (isNoted(m_sequenceFiles->model()->index(row, 0)))
                height += kNotedHeight - kEntryHeight;
    m_sequenceFiles->setMinimumHeight(std::min(height, kFewestEntries * kEntryHeight) + 2);
    m_sequenceFiles->setMaximumHeight(std::min(height, kMostEntries * kEntryHeight) + 2);
    m_sequenceFiles->setVisible(rows > 0);
}

void SurveyPanel::showNote(QListWidgetItem* item, const QString& comment, const QStringList& tags)
{
    item->setData(kCommentRole, comment);
    item->setData(kTagsRole, tags);
    QStringList said{item->text()};
    if (!tags.isEmpty())
        said << QStringLiteral("Tags: %1").arg(tags.join(QStringLiteral(", ")));
    if (!comment.isEmpty())
        said << QStringLiteral("Comment: %1").arg(comment);
    item->setData(Qt::AccessibleTextRole, said.join(QLatin1Char('\n')));
    const int frame = item->data(Qt::UserRole).toInt();
    if (frame > 0)
        said << QStringLiteral("Click to jump to frame %1").arg(QLocale::system().toString(frame));
    // What a person typed is shown as typed, never read as HTML.
    item->setToolTip(tags.isEmpty() && comment.isEmpty() ? said.join(QLatin1Char('\n'))
                                                         : Qt::convertFromPlainText(said.join(QLatin1Char('\n')),
                                                                                    Qt::WhiteSpaceNormal));
}

void SurveyPanel::setNote(const QString& path, const QString& comment, const QStringList& tags)
{
    for (int row = 0; row < m_sequenceFiles->count(); ++row)
        if (auto* item = m_sequenceFiles->item(row); item->data(kPathRole).toString() == path)
            showNote(item, comment, tags);
    m_sequenceFiles->doItemsLayout();  // the row's height may have changed
    fitSequenceFiles();
}

void SurveyPanel::setCurrentFrame(int frame)
{
    // The row whose first frame is the last one at or before the playhead.
    const auto found = std::upper_bound(m_rowsByFrame.cbegin(), m_rowsByFrame.cend(),
                                        QPair<int, int>{frame, std::numeric_limits<int>::max()});
    const int row = found == m_rowsByFrame.cbegin() ? -1 : std::prev(found)->second;
    if (row == m_highlightedRow)
        return;
    m_highlightedRow = row;
    const QSignalBlocker blocker(m_sequenceFiles);
    if (row < 0) {
        m_sequenceFiles->clearSelection();
        return;
    }
    m_sequenceFiles->setCurrentRow(row);
    m_sequenceFiles->scrollToItem(m_sequenceFiles->item(row), QAbstractItemView::EnsureVisible);
}

void SurveyPanel::clearSequence()
{
    setSequence(QStringLiteral("No sequence loaded"), QString(),
                QStringLiteral("Open a video or sequence to review it"), {});
}

void SurveyPanel::setTotals(const Totals& totals)
{
    const QLocale locale = QLocale::system();
    const auto figure = [&](QLabel* label, int value) {
        label->setText(value > 0 ? locale.toString(value) : QStringLiteral("—"));
    };
    figure(m_annotationCount, totals.annotations);
    // Rounded down: 100% only when nothing is left to check.
    const int left = totals.annotations - totals.verified;
    m_checked->setText(totals.annotations > 0
                           ? QStringLiteral("%1% checked").arg(qint64(totals.verified) * 100 / totals.annotations)
                           : QStringLiteral("Nothing to check yet"));
    m_left->setText(totals.annotations == 0 ? QString()
                    : left > 0 ? QStringLiteral("%1 left").arg(locale.toString(left))
                               : QStringLiteral("All done"));
    m_left->setToolTip(totals.annotations > 0
                           ? QStringLiteral("%1 of %2 boxes checked by a person")
                                 .arg(locale.toString(totals.verified), locale.toString(totals.annotations))
                           : QString());
    m_progress->setRatio(totals.annotations > 0 ? double(totals.verified) / totals.annotations : 0.0,
                         left > 0 ? palette::Accent : palette::Success);
    figure(m_trackCount, totals.tracks);
    figure(m_peakCount, totals.peakInFrame);
    figure(m_eventCount, totals.events);
    // One species is named outright; several are counted, the most common
    // named in the tooltip.
    if (totals.species == 1 && !totals.dominantSpecies.isEmpty())
        m_speciesCount->setText(totals.dominantSpecies);
    else
        figure(m_speciesCount, totals.species);
    m_speciesCount->setToolTip(totals.dominantSpecies.isEmpty()
                                   ? QString()
                                   : QStringLiteral("Most observed: %1").arg(totals.dominantSpecies));
}

void SurveyPanel::setSpecies(const QVector<QPair<int, QString>>& species)
{
    const int previous = m_species->currentData().isValid() ? m_species->currentData().toInt() : -1;
    int index = 0;
    {
        QSignalBlocker blocker(m_species);
        m_species->clear();
        m_species->addItem(QStringLiteral("All species"), -1);
        for (const auto& [classId, name] : species)
            m_species->addItem(name, classId);
        index = m_species->findData(previous);
        m_species->setCurrentIndex(index >= 0 ? index : 0);
    }
    m_speciesFilter->setVisible(species.size() > 1);
    // The selected species disappeared (for example after a relabel), so the
    // filter fell back to every species; the canvas must hear about it.
    if (index < 0)
        emit filtersChanged();
}

void SurveyPanel::addSection(const QString& id, const QString& title, QWidget* body,
                             QVBoxLayout* column, QWidget* parent)
{
    auto* header = new SectionHeader(title, parent);
    header->setObjectName(QStringLiteral("fold_%1").arg(id));
    // A roomier row than the inline headers, and a hairline between
    // sections (not above the first).
    header->layout()->setContentsMargins(kMargin, 12, 32, 8);
    header->setChevronAtEnd();
    column->addWidget(header);
    column->addWidget(body);
    connect(header, &SectionHeader::toggled, this, [this, body](bool expanded) {
        body->setVisible(expanded);
        emit foldingChanged();
    });
    m_sections.push_back({id, header, body});
    if (!m_sorter)
        m_sorter = new SectionSorter(column);
    m_sorter->add(id, header, body);
}

QStringList SurveyPanel::sectionOrder() const { return m_sorter->order(); }
void SurveyPanel::setSectionOrder(const QStringList& ids) { m_sorter->setOrder(ids); }

QStringList SurveyPanel::foldedSections() const
{
    QStringList folded;
    for (const auto& section : m_sections)
        if (!section.header->isExpanded())
            folded << section.id;
    return folded;
}

void SurveyPanel::setFoldedSections(const QStringList& ids)
{
    for (const auto& section : m_sections) {
        const bool expanded = !ids.contains(section.id);
        section.header->setExpanded(expanded);
        section.body->setVisible(expanded);
    }
}

SurveyPanel::Filters SurveyPanel::filters() const
{
    Filters filters;
    filters.showDetections = m_showDetections->isChecked();
    filters.showTracks = m_showTracks->isChecked();
    filters.showIds = m_showIds->isChecked();
    filters.speciesClassId =
        m_species->currentData().isValid() ? m_species->currentData().toInt() : -1;
    filters.minConfidence = m_confidence->value() / 100.0;
    return filters;
}
