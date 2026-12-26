#include "ui/common/TableKit.h"

#include "ui/common/Glyphs.h"
#include "ui/common/Widgets.h"
#include "ui/common/ContextMenu.h"

#include <QHeaderView>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QStandardPaths>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QVector>

namespace aquatrack::ui {
namespace {

constexpr int kComfortable = 36;
constexpr int kCompact = 28;

class NumberDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

protected:
    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        option->displayAlignment = Qt::AlignRight | Qt::AlignVCenter;
    }
};

QVector<QPointer<QTableWidget>>& tables()
{
    static QVector<QPointer<QTableWidget>> all;
    return all;
}

bool compactRows()
{
    return viewPreferences()->value(QStringLiteral("rows/compact"), false).toBool();
}

void applyRowHeight(QTableWidget* table, bool compact)
{
    auto* rows = table->verticalHeader();
    rows->setMinimumSectionSize(kCompact);
    rows->setSectionResizeMode(QHeaderView::Fixed);
    rows->setDefaultSectionSize(compact ? kCompact : kComfortable);
}

QString hiddenKey(const QTableWidget* table)
{
    return QStringLiteral("hidden/") + table->property("viewId").toString();
}

void saveHidden(const QTableWidget* table)
{
    QStringList hidden;
    for (int column = 1; column < table->columnCount(); ++column)
        if (table->isColumnHidden(column))
            hidden << table->horizontalHeaderItem(column)->text();
    viewPreferences()->setValue(hiddenKey(table), hidden);
}

void fillMenu(QMenu* menu, QTableWidget* table)
{
    menu->addSection(QStringLiteral("Columns"));
    for (int column = 1; column < table->columnCount(); ++column) {
        auto* action = menu->addAction(table->horizontalHeaderItem(column)->text());
        action->setCheckable(true);
        action->setChecked(!table->isColumnHidden(column));
        QObject::connect(action, &QAction::toggled, table, [table, column](bool on) {
            table->setColumnHidden(column, !on);
            saveHidden(table);
        });
    }
    menu->addSeparator();
    const bool compact = compactRows();
    for (const bool choice : {false, true}) {
        auto* action = menu->addAction(choice ? QStringLiteral("Compact rows")
                                              : QStringLiteral("Comfortable rows"));
        action->setCheckable(true);
        action->setChecked(choice == compact);
        QObject::connect(action, &QAction::triggered, table, [choice] {
            viewPreferences()->setValue(QStringLiteral("rows/compact"), choice);
            for (const auto& each : std::as_const(tables()))
                if (each)
                    applyRowHeight(each, choice);
        });
    }
}

}  // namespace

std::unique_ptr<QSettings> viewPreferences()
{
    return std::make_unique<QSettings>(
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) +
            QStringLiteral("/table-views.ini"),
        QSettings::IniFormat);
}

void setUpTable(QTableWidget* table, const QString& id, const QList<int>& numberColumns)
{
    table->setProperty("viewId", id);
    auto* numbers = new NumberDelegate(table);
    for (const int column : numberColumns) {
        table->setItemDelegateForColumn(column, numbers);
        if (auto* heading = table->horizontalHeaderItem(column))
            heading->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    }
    table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->setTabKeyNavigation(false);  // Tab moves on; the arrow keys move inside
    applyRowHeight(table, compactRows());
    const QStringList hidden = viewPreferences()->value(hiddenKey(table)).toStringList();
    for (int column = 1; column < table->columnCount(); ++column)
        table->setColumnHidden(column, hidden.contains(table->horizontalHeaderItem(column)->text()));
    tables().removeAll(QPointer<QTableWidget>());
    tables().push_back(table);

    auto* header = table->horizontalHeader();
    header->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(header, &QWidget::customContextMenuRequested, table, [table, header](const QPoint& at) {
        QMenu menu(table);
        roundMenu(&menu);
        fillMenu(&menu, table);
        menu.exec(header->mapToGlobal(at));
    });
}

QPushButton* tableOptionsButton(QTableWidget* table, QWidget* parent)
{
    auto* button = iconButton(Glyph::Columns, QStringLiteral("Columns and row height"), parent);
    button->setObjectName(QStringLiteral("tableOptions"));
    button->setAccessibleName(QStringLiteral("Columns and row height"));
    button->setFixedSize(36, 32);
    QObject::connect(button, &QPushButton::clicked, table, [table, button] {
        QMenu menu(button);
        roundMenu(&menu);
        fillMenu(&menu, table);
        menu.exec(button->mapToGlobal(QPoint(0, button->height() + 4)));
    });
    return button;
}

}  // namespace aquatrack::ui
