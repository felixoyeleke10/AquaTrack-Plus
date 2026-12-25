#pragma once

#include <QList>
#include <QSettings>
#include <QString>

#include <memory>

class QPushButton;
class QTableWidget;

namespace aquatrack::ui {

// How tables look and behave on every page: numbers right-aligned under
// right-aligned headings, a heading that stays put while the rows scroll,
// columns the user can hide, and one row height for the whole app.
// `id` names the table in the saved view preferences. The first column is
// what the row is, so it cannot be hidden.
void setUpTable(QTableWidget* table, const QString& id, const QList<int>& numberColumns);

// A button that opens the column chooser and the row height choice. (A right
// click on the table's heading opens the same menu.)
[[nodiscard]] QPushButton* tableOptionsButton(QTableWidget* table, QWidget* parent);

// Where table and filter choices are kept: table-views.ini beside the
// settings file. They are conveniences, so losing the file costs nothing.
[[nodiscard]] std::unique_ptr<QSettings> viewPreferences();

}  // namespace aquatrack::ui
