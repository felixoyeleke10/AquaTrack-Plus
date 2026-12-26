#include "ui/common/HistoryDialog.h"

#include "ui/common/TableKit.h"
#include "ui/common/Widgets.h"
#include "ui/common/ContextMenu.h"

#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QTableWidget>
#include <QVBoxLayout>

namespace aquatrack::ui {

HistoryDialog::HistoryDialog(const QVector<application::HistoryEntry>& entries,
                             const QString& project, QWidget* parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("historyDialog"));
    setWindowTitle(QStringLiteral("Project history"));
    resize(920, 560);
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(24, 24, 24, 24);
    column->setSpacing(12);
    QLabel* summary = nullptr;
    column->addWidget(pageHeader(QStringLiteral("Project history"), summary, this));
    summary->setText(entries.isEmpty()
                         ? QStringLiteral("Nothing recorded yet. From now on, checking, detection runs, "
                                          "imports and exports are listed here.")
                         : QStringLiteral("%1  ·  %2 entries, newest first")
                               .arg(project, QLocale::system().toString(entries.size())));
    auto* search = new QLineEdit(this);
    search->setPlaceholderText(QStringLiteral("Search people, videos and actions"));
    search->setClearButtonEnabled(true);
    search->setMaximumWidth(360);
    column->addWidget(search);
    auto* table = new QTableWidget(int(entries.size()), 5, this);
    table->setObjectName(QStringLiteral("historyTable"));
    table->setHorizontalHeaderLabels({QStringLiteral("When"), QStringLiteral("Who"),
                                      QStringLiteral("What"), QStringLiteral("Video"),
                                      QStringLiteral("Details")});
    table->verticalHeader()->setVisible(false);
    table->setShowGrid(false);
    table->setAlternatingRowColors(true);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->horizontalHeader()->setHighlightSections(false);
    table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    for (int row = 0; row < entries.size(); ++row) {
        const auto& entry = entries.at(row);
        const QString cells[] = {QLocale::system().toString(entry.at, QLocale::ShortFormat), entry.who,
                                 entry.action, entry.media, entry.detail};
        for (int at = 0; at < 5; ++at) {
            auto* item = new QTableWidgetItem(cells[at]);
            item->setToolTip(cells[at]);
            table->setItem(row, at, item);
        }
    }
    for (int at = 0; at < 4; ++at)
        table->setColumnWidth(at, at == 0 ? 150 : at == 1 ? 140 : 200);
    table->horizontalHeader()->setStretchLastSection(true);
    setUpTable(table, QStringLiteral("history"), {});
    offerCopy(table);
    column->addWidget(table, 1);
    connect(search, &QLineEdit::textChanged, table, [table](const QString& text) {
        for (int row = 0; row < table->rowCount(); ++row) {
            bool found = false;
            for (int at = 0; at < table->columnCount() && !found; ++at)
                found = table->item(row, at)->text().contains(text, Qt::CaseInsensitive);
            table->setRowHidden(row, !found);
        }
    });
}

}  // namespace aquatrack::ui
