#include "TestSupport.h"

#include "ui/AppTheme.h"
#include "ui/review/center/ActivityPanel.h"
#include "ui/review/center/ReviewPanel.h"
#include "ui/review/left/SurveyPanel.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QMouseEvent>
#include <QSplitter>
#include <QStackedWidget>

#include <iostream>

// A panel folded under the picture is its header and nothing more, however
// it came to be folded; the picture has the rest.
int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    app.setStyleSheet(aquatrack::ui::applicationStyleSheet());
    const auto pump = [&app] {
        QElapsedTimer wait;
        wait.start();
        while (wait.elapsed() < 80)
            app.processEvents(QEventLoop::AllEvents, 10);
    };
    const auto click = [](QWidget* on) {
        const QPointF at(20, 10);
        for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent event(type, at, on->mapToGlobal(at), Qt::LeftButton,
                              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(on, &event);
        }
    };
    bool right = true;
    const auto check = [&](ReviewPanel& panel, const char* when) {
        pump();
        auto* pane = panel.findChild<QWidget*>(QStringLiteral("activityCard"));
        auto* header = panel.findChild<QWidget*>(QStringLiteral("fold_activity"));
        const int spare = pane->height() - header->height();
        const auto sizes = panel.findChild<QSplitter*>(QStringLiteral("reviewSplit"))->sizes();
        std::cerr << when << ": pane " << pane->height() << ", header " << header->height() << ", panes "
                  << sizes[0] << '/' << sizes[1] << '/' << sizes[2] << '\n';
        right = right && panel.activity()->isFolded() && spare >= 0 && spare <= 30;
    };
    const QVector<int> perSecond(816, 26);
    for (const QSize size : {QSize(870, 1000), QSize(870, 700), QSize(1300, 1000), QSize(1300, 640)}) {
        std::cerr << size.width() << "x" << size.height() << '\n';
        {
            ReviewPanel panel;
            panel.resize(size);
            panel.show();
            panel.setPanelHeights({162, 200});
            pump();
            panel.activity()->setActivity(perSecond, perSecond, 11556);
            pump();
            click(panel.findChild<QWidget*>(QStringLiteral("fold_activity")));
            check(panel, " folded by hand");
            panel.activity()->setActivity(perSecond, perSecond, 11000);
            check(panel, " new figures");
            panel.resize(size + QSize(-200, -150));
            check(panel, " smaller window");
            panel.resize(size + QSize(300, 200));
            check(panel, " larger window");
            click(panel.findChild<QWidget*>(QStringLiteral("fold_activity")));
            pump();
            const int open = panel.findChild<QWidget*>(QStringLiteral("activityCard"))->height();
            std::cerr << " opened again: " << open << '\n';
            right = right && !panel.activity()->isFolded() && open >= 150;
        }
        {
            // At start: settings first, then the page is shown.
            ReviewPanel panel;
            panel.setPanelHeights({162, 200});
            panel.setFoldedPanels({QStringLiteral("activity"), QStringLiteral("log")});
            panel.resize(size);
            panel.show();
            panel.activity()->setActivity(perSecond, perSecond, 11556);
            check(panel, " restored before show");
        }
        {
            QStackedWidget pages;
            auto* other = new QWidget;
            auto* panel = new ReviewPanel;
            pages.addWidget(other);
            pages.addWidget(panel);
            pages.resize(size);
            pages.show();
            panel->setPanelHeights({162, 200});
            panel->setFoldedPanels({QStringLiteral("activity")});
            pump();
            panel->activity()->setActivity(perSecond, perSecond, 11556);
            pages.setCurrentIndex(1);
            check(*panel, " restored on a hidden page");
            pages.setCurrentIndex(0);
            pump();
            pages.setCurrentIndex(1);
            check(*panel, " back to the page");
        }
    }
    // A long sequence scrolls inside its list instead of filling the side.
    SurveyPanel side;
    QVector<SurveyPanel::Entry> clips;
    for (int clip = 0; clip < 54; ++clip)
        clips.push_back({QStringLiteral("%1. clip.mp4").arg(clip + 1), QStringLiteral("00:15"), clip * 450 + 1});
    side.setSequence(QStringLiteral("Survey"), {}, QStringLiteral("54 clips"), clips);
    side.resize(248, 1400);
    side.show();
    pump();
    const int list = side.findChild<QWidget*>(QStringLiteral("sequenceFiles"))->height();
    std::cerr << "clip list " << list << '\n';
    requireTest(list >= 240 && list <= 320, "a long clip list stops at a readable height");
    requireTest(right, "a folded panel is only its header");
    return 0;
}
