#include "ui/navigation/CommandBar.h"

#include "ui/common/HoverHint.h"

#include <QAction>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLayoutItem>
#include <QToolButton>

CommandBar::CommandBar(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("commandBar"));
    setAttribute(Qt::WA_StyledBackground);
    setFixedHeight(46);
    m_row = new QHBoxLayout(this);
    // The left edge lines up with the pages' content.
    m_row->setContentsMargins(20, 0, 20, 0);
    m_row->setSpacing(4);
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
                line->setFixedHeight(24);
                m_row->addWidget(line, 0, Qt::AlignVCenter);
            }
            previousWasSeparator = true;
            continue;
        }
        // Icons only; the name and key appear the moment the pointer is over
        // one (the hover hint, not the slow system tooltip).
        auto* button = new QToolButton(this);
        button->setProperty("role", "command");
        button->setDefaultAction(action);
        button->setToolButtonStyle(Qt::ToolButtonIconOnly);
        button->setIconSize(QSize(22, 22));
        button->setFixedSize(38, 34);
        button->setAutoRaise(true);
        button->setCursor(Qt::PointingHandCursor);
        button->installEventFilter(this);  // no system tooltip on top of the hint
        aquatrack::ui::attachHoverHint(button, action->toolTip(), aquatrack::ui::HintPlacement::Below);
        m_row->addWidget(button, 0, Qt::AlignVCenter);
        previousWasSeparator = false;
    }
    m_row->addStretch(1);
    setVisible(!actions.isEmpty());
}

bool CommandBar::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::ToolTip)
        return true;  // the hover hint already names the button
    return QWidget::eventFilter(watched, event);
}
