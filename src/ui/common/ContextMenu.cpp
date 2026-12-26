#include "ui/common/ContextMenu.h"
#include "ui/common/Notices.h"

#include <QAbstractItemView>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QItemSelectionModel>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPixmap>
#include <QStandardPaths>
#include <QTableWidget>
#include <QUrl>

namespace aquatrack::ui {
namespace {

// Qt selects a row on any mouse button; this keeps the right one from it.
class IgnoreRightPress final : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject*, QEvent* event) override
    {
        return (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease) &&
               static_cast<QMouseEvent*>(event)->button() == Qt::RightButton;
    }
};

QString rowText(const QTableWidget* table, int row)
{
    QStringList cells;
    for (int column = 0; column < table->columnCount(); ++column)
        if (const auto* item = table->item(row, column); !table->isColumnHidden(column))
            cells << (item ? item->text() : QString());
    return cells.join(QLatin1Char('\t'));
}

QString headingText(const QTableWidget* table)
{
    QStringList cells;
    for (int column = 0; column < table->columnCount(); ++column)
        if (!table->isColumnHidden(column))
            cells << (table->horizontalHeaderItem(column) ? table->horizontalHeaderItem(column)->text() : QString());
    return cells.join(QLatin1Char('\t'));
}

}  // namespace

void roundMenu(QMenu* menu)
{
    menu->setWindowFlags(menu->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    menu->setAttribute(Qt::WA_TranslucentBackground);
}

QMenu* contextMenu(QWidget* owner)
{
    auto* menu = new QMenu(owner);
    roundMenu(menu);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    return menu;
}

void popUp(QMenu* menu, const QPoint& globalPosition)
{
    if (menu->isEmpty())
        delete menu;
    else
        menu->popup(globalPosition);
}

void setContextMenu(QAbstractItemView* view, std::function<void(QMenu&, const QModelIndex&)> fill, RightClick click)
{
    view->setContextMenuPolicy(Qt::CustomContextMenu);
    if (click == RightClick::LeavesSelection)
        view->viewport()->installEventFilter(new IgnoreRightPress(view));
    QObject::connect(view, &QWidget::customContextMenuRequested, view,
                     [view, click, fill = std::move(fill)](const QPoint& at) {
                         const QPersistentModelIndex index = view->indexAt(at);
                         if (click == RightClick::SelectsRow && index.isValid() &&
                             !view->selectionModel()->isSelected(index))
                             view->setCurrentIndex(index);
                         QMenu* menu = contextMenu(view);
                         // (Selecting may have filled the list again.)
                         fill(*menu, index);
                         popUp(menu, view->viewport()->mapToGlobal(at));
                     });
}

void offerCopy(QTableWidget* table)
{
    setContextMenu(table, [table](QMenu& menu, const QModelIndex& index) {
        QStringList chosen;
        QStringList all{headingText(table)};
        for (int row = 0; row < table->rowCount(); ++row) {
            if (table->isRowHidden(row))
                continue;
            all << rowText(table, row);
            if (table->selectionModel()->isRowSelected(row, {}))
                chosen << all.last();
        }
        if (index.isValid() && !chosen.isEmpty())
            menu.addAction(chosen.size() == 1 ? QStringLiteral("Copy row") : QStringLiteral("Copy %1 rows").arg(chosen.size()),
                           table, [chosen] { copyText(chosen.join(QLatin1Char('\n'))); });
        if (all.size() > 1)
            menu.addAction(QStringLiteral("Copy whole table"), table, [all] { copyText(all.join(QLatin1Char('\n'))); });
    });
}

void offerCopy(QListWidget* list)
{
    setContextMenu(list, [list](QMenu& menu, const QModelIndex& index) {
        QStringList all;
        for (int row = 0; row < list->count(); ++row)
            all << list->item(row)->text();
        if (index.isValid())
            menu.addAction(QStringLiteral("Copy"), list, [text = index.data().toString()] { copyText(text); });
        if (all.size() > 1)
            menu.addAction(QStringLiteral("Copy all"), list, [all] { copyText(all.join(QLatin1Char('\n'))); });
    });
}

void offerPicture(QWidget* widget, const QString& name)
{
    widget->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(widget, &QWidget::customContextMenuRequested, widget, [widget, name](const QPoint& at) {
        // Taken now, as the user sees it; not after the menu.
        const QPixmap picture = widget->grab();
        QMenu* menu = contextMenu(widget);
        menu->addAction(QStringLiteral("Copy picture"), widget, [picture] { QGuiApplication::clipboard()->setPixmap(picture); });
        menu->addAction(QStringLiteral("Save picture…"), widget, [widget, name, picture] {
            const QDir folder(QStandardPaths::writableLocation(QStandardPaths::PicturesLocation));
            const QString path = QFileDialog::getSaveFileName(widget->window(), QStringLiteral("Save picture"),
                                                              folder.filePath(name + QStringLiteral(".png")),
                                                              QStringLiteral("PNG picture (*.png)"));
            if (!path.isEmpty() && !picture.save(path, "PNG"))
                notify::warning(widget, QStringLiteral("Could not save the picture"),
                                QStringLiteral("%1 could not be written. Choose another folder.")
                                    .arg(QDir::toNativeSeparators(path)));
        });
        popUp(menu, widget->mapToGlobal(at));
    });
}

void copyText(const QString& text) { QGuiApplication::clipboard()->setText(text); }

void showInFolder(const QString& path)
{
    const QFileInfo info(path);
    QDesktopServices::openUrl(QUrl::fromLocalFile(info.isDir() ? info.absoluteFilePath() : info.absolutePath()));
}

}  // namespace aquatrack::ui
