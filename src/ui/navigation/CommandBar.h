#pragma once

#include <QList>
#include <QWidget>

class QAction;
class QHBoxLayout;

// The current page's tools, as a row of icon buttons under the title bar
// (Review: select, draw box, accept, reject...; Videos: add videos, new
// sequence...). Each button shows a QAction, so the same command in the menu
// bar, this bar and a right-click menu shares one name, icon, shortcut and
// enabled state.
class CommandBar final : public QWidget {
    Q_OBJECT

public:
    explicit CommandBar(QWidget* parent = nullptr);

    // A null entry draws a separator between groups. Buttons show the icon
    // (name and key in the tooltip); an action whose "labelled" property is
    // true shows its name beside the icon too.
    void setActions(const QList<QAction*>& actions);

private:
    QHBoxLayout* m_row = nullptr;
};
