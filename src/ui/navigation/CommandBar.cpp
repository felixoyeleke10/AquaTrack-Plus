#include "ui/navigation/CommandBar.h"

#include <QAction>
#include <QFrame>
#include <QHBoxLayout>
#include <QLayoutItem>
#include <QToolButton>

CommandBar::CommandBar(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("commandBar"));
    setAttribute(Qt::WA_StyledBackground);
    setFixedHeight(40);
    m_row = new QHBoxLayout(this);
    m_row->setContentsMargins(14, 0, 14, 0);
    m_row->setSpacing(2);
    m_row->addStretch(1);
}

void CommandBar::setActions(const QList<QAction*>& actions)
{
    // Clear the old page's buttons (the actions themselves live on).
    while (QLayoutItem* item = m_row->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    bool previousWasSeparator = true;  // no separator first
    for (QAction* action : actions) {
        if (!action) {
            if (!previousWasSeparator) {
                auto* line = new QFrame(this);
                line->setProperty("role", "commandSeparator");
                line->setFixedHeight(22);
                m_row->addWidget(line, 0, Qt::AlignVCenter);
            }
            previousWasSeparator = true;
            continue;
        }
        auto* button = new QToolButton(this);
        button->setProperty("role", "command");
        button->setDefaultAction(action);
        button->setIconSize(QSize(18, 18));
        button->setAutoRaise(true);
        button->setToolButtonStyle(action->property("labelled").toBool()
                                       ? Qt::ToolButtonTextBesideIcon
                                       : Qt::ToolButtonIconOnly);
        button->setCursor(Qt::PointingHandCursor);
        m_row->addWidget(button, 0, Qt::AlignVCenter);
        previousWasSeparator = false;
    }
    m_row->addStretch(1);
    setVisible(!actions.isEmpty());
}
