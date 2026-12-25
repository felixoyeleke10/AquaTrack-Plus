#include "ui/navigation/AppHeader.h"

#include "ui/AppTheme.h"
#include "ui/common/Glyphs.h"
#include "ui/common/HoverHint.h"
#include "ui/common/Widgets.h"

#include <QApplication>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPushButton>
#include <QStyle>
#include <QWindow>

using aquatrack::ui::Badge;
using aquatrack::ui::Glyph;
using aquatrack::ui::glyphIcon;
namespace palette = aquatrack::ui::palette;

namespace {

constexpr int kBarHeight = 54;
constexpr int kTitleMaxText = 260;  // px of project name before it is elided
constexpr int kTitlePadding = 14;   // the style sheet's 12, and room for its border

}  // namespace

AppHeader::AppHeader(QWidget* parent) : QFrame(parent)
{
    setProperty("role", "chrome");
    setFixedHeight(kBarHeight);

    auto* row = new QHBoxLayout(this);
    // No right margin: the caption buttons run flush to the window edge.
    row->setContentsMargins(8, 0, 0, 0);
    row->setSpacing(0);

    // The app menu (File, Edit, ...) opens the bar; see setMenuBar.
    m_menuSlot = new QHBoxLayout;
    m_menuSlot->setContentsMargins(0, 0, 0, 0);
    row->addLayout(m_menuSlot);
    row->addStretch(1);

    // ---- Tools -------------------------------------------------------
    const auto tool = [this, row](Glyph glyph, const QString& label) {
        auto* button = new QPushButton(this);
        button->setProperty("role", "tool");
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedSize(38, 34);
        button->setIcon(glyphIcon(glyph, 17, palette::TextSecondary, palette::TextPrimary));
        button->setIconSize(QSize(17, 17));
        aquatrack::ui::attachHoverHint(button, label, aquatrack::ui::HintPlacement::Below);
        row->addWidget(button, 0, Qt::AlignVCenter);
        return button;
    };
    auto* search = tool(Glyph::Search, QStringLiteral("Search everything  (Ctrl+K)"));
    search->setObjectName(QStringLiteral("searchButton"));
    connect(search, &QPushButton::clicked, this, &AppHeader::searchRequested);
    row->addSpacing(4);
    m_settings = tool(Glyph::Settings, QStringLiteral("Settings"));
    m_settings->setObjectName(QStringLiteral("settingsButton"));
    connect(m_settings, &QPushButton::clicked, this, &AppHeader::settingsRequested);
    row->addSpacing(4);
    auto* help = tool(Glyph::Help, QStringLiteral("Help"));
    help->setObjectName(QStringLiteral("helpButton"));
    connect(help, &QPushButton::clicked, this, &AppHeader::helpRequested);
    row->addSpacing(4);
    auto* bell = tool(Glyph::Bell, QStringLiteral("Activity and warnings"));
    bell->setObjectName(QStringLiteral("warningsButton"));
    connect(bell, &QPushButton::clicked, this, &AppHeader::warningsRequested);
    // The count rides on the bell's corner instead of widening the row.
    m_notifications = new Badge(bell);
    m_notifications->setAccent(palette::Warning);
    m_notifications->hide();
    row->addSpacing(8);

    // ---- Window caption buttons --------------------------------------
    const auto caption = [this, row](Glyph glyph, const QString& tip, const char* role,
                                     const QColor& hoverColour) {
        auto* button = new QPushButton(this);
        button->setProperty("role", role);
        button->setToolTip(tip);
        button->setFocusPolicy(Qt::NoFocus);
        button->setFixedSize(46, kBarHeight);
        button->setIcon(glyphIcon(glyph, 14, palette::TextSecondary, hoverColour));
        button->setIconSize(QSize(14, 14));
        row->addWidget(button);
        return button;
    };
    auto* minimize = caption(Glyph::Minimize, QStringLiteral("Minimize"), "caption",
                             palette::TextPrimary);
    minimize->setObjectName(QStringLiteral("captionMinimize"));
    connect(minimize, &QPushButton::clicked, this, [this] { window()->showMinimized(); });
    m_maximize = caption(Glyph::Maximize, QStringLiteral("Maximize"), "caption",
                         palette::TextPrimary);
    m_maximize->setObjectName(QStringLiteral("captionMaximize"));
    connect(m_maximize, &QPushButton::clicked, this, &AppHeader::toggleMaximized);
    auto* close = caption(Glyph::Close, QStringLiteral("Close"), "captionClose", palette::OnAccent);
    close->setObjectName(QStringLiteral("captionClose"));
    connect(close, &QPushButton::clicked, this, [this] { window()->close(); });

    // ---- Project title -----------------------------------------------
    // Positioned by hand (centreProjectTitle) rather than by the layout, so
    // it sits on the window's centre line like a title.
    m_projectChip = new QPushButton(this);
    m_projectChip->setObjectName(QStringLiteral("projectChip"));
    m_projectChip->setProperty("role", "projectChip");
    m_projectChip->setCursor(Qt::PointingHandCursor);
    m_projectChip->setFixedHeight(32);
    aquatrack::ui::attachHoverHint(m_projectChip, QStringLiteral("Project home"),
                                   aquatrack::ui::HintPlacement::Below);
    connect(m_projectChip, &QPushButton::clicked, this, &AppHeader::projectRequested);
    setProjectName(QString());
}

void AppHeader::setMenuBar(QMenuBar* menuBar)
{
    menuBar->setParent(this);
    m_menuSlot->addWidget(menuBar, 0, Qt::AlignVCenter);
}

void AppHeader::setProjectName(const QString& name)
{
    m_projectName = name;
    const bool open = !name.isEmpty();
    // Just the name, like a window title: quieter when nothing is open.
    m_projectChip->setProperty("empty", !open);
    m_projectChip->style()->unpolish(m_projectChip);
    m_projectChip->style()->polish(m_projectChip);
    const QString title = open ? name : QStringLiteral("No project open");
    // Long names are elided so the title never runs into the tools.
    const QFontMetrics metrics(m_projectChip->font());
    QString shown = metrics.elidedText(title, Qt::ElideRight, kTitleMaxText);
    m_projectChip->setFixedWidth(metrics.horizontalAdvance(shown) + 2 * kTitlePadding);
    m_projectChip->setText(shown.replace(QLatin1Char('&'), QStringLiteral("&&")));
    m_projectChip->setAccessibleName(open ? QStringLiteral("Project %1").arg(name) : title);
    centreProjectTitle();
}

void AppHeader::centreProjectTitle()
{
    m_projectChip->move((width() - m_projectChip->width()) / 2,
                        (height() - m_projectChip->height()) / 2);
    m_projectChip->raise();
}

void AppHeader::resizeEvent(QResizeEvent* event)
{
    QFrame::resizeEvent(event);
    centreProjectTitle();
}

void AppHeader::showEvent(QShowEvent* event)
{
    QFrame::showEvent(event);
    // The style sheet's font is only in effect now; measure the title again.
    setProjectName(m_projectName);
}

void AppHeader::setWindowMaximized(bool maximized)
{
    m_maximize->setIcon(glyphIcon(maximized ? Glyph::Restore : Glyph::Maximize, 14,
                                  palette::TextSecondary, palette::TextPrimary));
    m_maximize->setToolTip(maximized ? QStringLiteral("Restore down") : QStringLiteral("Maximize"));
}

void AppHeader::setSettingsActive(bool active)
{
    m_settings->setProperty("role", active ? "toolActive" : "tool");
    m_settings->setIcon(glyphIcon(Glyph::Settings, 17,
                                  active ? palette::AccentHover : palette::TextSecondary,
                                  active ? palette::AccentHover : palette::TextPrimary));
    m_settings->style()->unpolish(m_settings);
    m_settings->style()->polish(m_settings);
}

void AppHeader::toggleMaximized()
{
    QWidget* top = window();
    if (top->isMaximized())
        top->showNormal();
    else
        top->showMaximized();
}

void AppHeader::mousePressEvent(QMouseEvent* event)
{
    // Buttons consume their own presses, so anything arriving here is a
    // press on empty chrome or on a label: the window's drag handle.
    if (event->button() == Qt::LeftButton) {
        m_dragArmed = true;
        m_pressPosition = event->position().toPoint();
        event->accept();
        return;
    }
    QFrame::mousePressEvent(event);
}

void AppHeader::mouseMoveEvent(QMouseEvent* event)
{
    if (m_dragArmed && (event->buttons() & Qt::LeftButton)
        && (event->position().toPoint() - m_pressPosition).manhattanLength()
               >= QApplication::startDragDistance()) {
        m_dragArmed = false;
        // The system move loop gives Aero Snap, drag-to-restore from
        // maximized, and multi-monitor moves for free.
        if (QWindow* handle = window()->windowHandle())
            handle->startSystemMove();
        event->accept();
        return;
    }
    QFrame::mouseMoveEvent(event);
}

void AppHeader::mouseReleaseEvent(QMouseEvent* event)
{
    m_dragArmed = false;
    QFrame::mouseReleaseEvent(event);
}

void AppHeader::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        m_dragArmed = false;
        toggleMaximized();
        event->accept();
        return;
    }
    QFrame::mouseDoubleClickEvent(event);
}

void AppHeader::setNotificationCount(int count)
{
    if (count <= 0) {
        m_notifications->hide();
        return;
    }
    m_notifications->setText(count > 99 ? QStringLiteral("99+") : QString::number(count));
    m_notifications->adjustSize();
    auto* bell = m_notifications->parentWidget();
    m_notifications->move(bell->width() - m_notifications->width(), 0);
    m_notifications->show();
    m_notifications->raise();
}
