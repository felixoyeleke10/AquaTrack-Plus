#pragma once

#include <QModelIndex>
#include <QString>

#include <functional>

class QAbstractItemView;
class QListWidget;
class QMenu;
class QPoint;
class QTableWidget;
class QWidget;

// Right-click menus, the same on every page.
//
// A menu opens without blocking and the page carries on behind it: the video
// may play on, a list may be filled again. So an action holds copies of what
// it acts on (a track, a path), never a row or a pointer into the page.
namespace aquatrack::ui {

// Rounded like the menu bar's menus; the window would show square corners.
void roundMenu(QMenu* menu);

// A menu that deletes itself once closed. Fill it, then pop it up.
[[nodiscard]] QMenu* contextMenu(QWidget* owner);
// Shows the menu, or nothing at all when it was left empty.
void popUp(QMenu* menu, const QPoint& globalPosition);

enum class RightClick {
    SelectsRow,       // unless the row is already part of the selection
    LeavesSelection,  // where selecting does something, such as moving the video
};

// Fills the menu for the row under the pointer; the index is invalid when it
// was opened over empty space. Also opens with the keyboard's Menu key.
void setContextMenu(QAbstractItemView* view, std::function<void(QMenu& menu, const QModelIndex& index)> fill,
                    RightClick click = RightClick::SelectsRow);

// For lists that are only read: copy the selected rows, or all of them.
void offerCopy(QTableWidget* table);
void offerCopy(QListWidget* list);
// For charts: copy the picture, or save it as a file named after `name`.
void offerPicture(QWidget* widget, const QString& name);

void copyText(const QString& text);
// Opens the folder a file is in (or the folder itself).
void showInFolder(const QString& path);

}  // namespace aquatrack::ui
