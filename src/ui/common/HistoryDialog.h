#pragma once

#include "application/ProjectHistory.h"

#include <QDialog>

class QTableWidget;

namespace aquatrack::ui {

// The project's history as a searchable table, newest first.
class HistoryDialog final : public QDialog {
    Q_OBJECT

public:
    HistoryDialog(const QVector<application::HistoryEntry>& entries, const QString& project,
                  QWidget* parent);
};

}  // namespace aquatrack::ui
