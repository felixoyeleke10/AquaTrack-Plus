#include "TestSupport.h"

#include "ui/AppTheme.h"
#include "ui/common/InspectorSections.h"
#include "ui/common/SectionHeader.h"
#include "ui/review/left/SurveyPanel.h"
#include "ui/review/right/DetectorBar.h"
#include "ui/review/right/InsightPanel.h"

#include <QApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>

using aquatrack::ui::InspectorSections;
using aquatrack::ui::SectionHeader;

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    app.setStyleSheet(aquatrack::ui::applicationStyleSheet());
    InspectorSections sections;
    int changes = 0;
    QObject::connect(&sections, &InspectorSections::currentPageChanged, [&changes] { ++changes; });

    auto* frame = new QLabel(QStringLiteral("frame"));
    auto* switches = new QLabel(QStringLiteral("switches"));
    auto* confidence = new QLabel(QStringLiteral("confidence"));
    const int framePage = sections.addPage(QStringLiteral("frame"), QStringLiteral("In frame"), frame);
    const int switchPage = sections.addPage(QStringLiteral("switches"), QStringLiteral("ID switches"), switches);
    const int confidencePage = sections.addPage(QStringLiteral("confidence"), QStringLiteral("Confidence"), confidence);
    sections.resize(300, 600);
    sections.show();
    const auto shown = [&] {  // the only page on screen
        QLabel* found = nullptr;
        for (auto* page : {frame, switches, confidence})
            if (page->isVisible())
                found = found ? nullptr : page;
        return found;
    };
    const auto header = [&](int index) {
        return sections.findChild<SectionHeader*>(QStringLiteral("inspectorSection%1").arg(index));
    };
    const auto mouse = [](QWidget* on, QEvent::Type type, const QPointF& global) {
        const bool move = type == QEvent::MouseMove;
        QMouseEvent event(type, on->mapFromGlobal(global), global, move ? Qt::NoButton : Qt::LeftButton,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(on, &event);
    };
    const auto click = [&](int index) {
        const QPointF at = header(index)->mapToGlobal(QPointF(20, 10));
        mouse(header(index), QEvent::MouseButtonPress, at);
        mouse(header(index), QEvent::MouseButtonRelease, at);
    };

    requireTest(framePage == 0 && switchPage == 1 && confidencePage == 2 && sections.pageCount() == 3,
                "pages are numbered in the order added");
    requireTest(sections.currentPage() == framePage && shown() == frame,
                "the first page added is shown");

    sections.setCurrentPage(confidencePage);
    requireTest(sections.currentPage() == confidencePage && shown() == confidence,
                "choosing a section shows its page");

    sections.setPageEnabled(confidencePage, false);
    requireTest(sections.currentPage() == framePage && shown() == frame,
                "disabling the open page falls back to the first enabled one");

    sections.setPageEnabled(framePage, false);
    requireTest(sections.currentPage() == switchPage, "the fallback skips disabled pages");

    sections.setPageEnabled(framePage, true);
    sections.setPageCount(switchPage, 10);
    sections.setCurrentPage(-1);
    sections.setCurrentPage(7);
    requireTest(sections.currentPage() == switchPage, "out-of-range pages are ignored");
    // First page shown, Confidence chosen, two fallbacks: four real changes.
    requireTest(changes == 4, "each real change is announced once");

    // By mouse: one open at a time, and the open one folds.
    click(framePage);
    requireTest(shown() == frame && sections.currentPage() == framePage, "a click opens a section");
    click(switchPage);
    requireTest(shown() == switches, "and closes the one that was open");
    const int open = switches->height();
    requireTest(open > 400, "the open section has the height");
    click(confidencePage);
    requireTest(sections.currentPage() == switchPage, "a section with nothing in it does not open");
    click(switchPage);
    requireTest(!shown() && sections.currentPage() == -1, "a click on the open one folds it");
    sections.setPageEnabled(framePage, false);
    requireTest(sections.currentPage() == -1, "and it stays folded");
    sections.setPageEnabled(framePage, true);

    // Dragged by the title: the others make way as it passes them.
    const QStringList usual{QStringLiteral("frame"), QStringLiteral("switches"), QStringLiteral("confidence")};
    requireTest(sections.order() == usual, "sections start in the order added");
    click(framePage);
    const auto dragTo = [&](int index, int over, int offset) {
        const QPointF from = header(index)->mapToGlobal(QPointF(20, 10));
        const QPointF to = header(over)->mapToGlobal(QPointF(20, header(over)->height() / 2.0 + offset));
        mouse(header(index), QEvent::MouseButtonPress, from);
        mouse(header(index), QEvent::MouseMove, to);
        mouse(header(index), QEvent::MouseMove, to + QPointF(0, 1));
        mouse(header(index), QEvent::MouseButtonRelease, to);
    };
    dragTo(framePage, switchPage, 4);
    const QStringList moved{QStringLiteral("switches"), QStringLiteral("frame"), QStringLiteral("confidence")};
    requireTest(sections.order() == moved, "dragging a title past another swaps them");
    requireTest(header(switchPage)->y() < header(framePage)->y() && frame->y() > header(framePage)->y() &&
                    frame->y() < header(confidencePage)->y(),
                "the body goes with its title");
    requireTest(shown() == frame && sections.currentPage() == framePage && frame->height() > 400,
                "the end of a drag does not fold it, and it keeps its height");
    const QPointF still = header(framePage)->mapToGlobal(QPointF(20, 10));
    mouse(header(framePage), QEvent::MouseButtonPress, still);
    mouse(header(framePage), QEvent::MouseMove, still + QPointF(1, 2));
    mouse(header(framePage), QEvent::MouseButtonRelease, still + QPointF(1, 2));
    requireTest(!shown() && sections.order() == moved, "a shaky click is still a click");

    // By keyboard, stopping at the ends.
    const auto altKey = [&](int index, int key) {
        QKeyEvent event(QEvent::KeyPress, key, Qt::AltModifier);
        QApplication::sendEvent(header(index), &event);
    };
    altKey(framePage, Qt::Key_Up);
    altKey(framePage, Qt::Key_Up);
    requireTest(sections.order() == usual, "Alt+Up moves a section up, and stops at the top");
    altKey(framePage, Qt::Key_Down);
    requireTest(sections.order() == moved, "Alt+Down moves it down");

    // A saved order from another version: unknown names ignored, new ones last.
    sections.setOrder({QStringLiteral("confidence"), QStringLiteral("gone")});
    requireTest(sections.order() == QStringList({QStringLiteral("confidence"), QStringLiteral("frame"),
                                                 QStringLiteral("switches")}),
                "a saved order that does not match still shows every section");
    sections.setOrder({});
    requireTest(sections.order() == usual, "no saved order is the usual one");

    // Work waiting stands out, in words too.
    sections.setPageCount(switchPage, 6503);
    sections.setPageAlert(switchPage, true, QStringLiteral("142,576 boxes in all"));
    requireTest(header(switchPage)->isAlert() && header(switchPage)->toolTip().contains(QStringLiteral("142,576")),
                "a section can ask for attention");
    sections.setPageAlert(switchPage, false);
    requireTest(!header(switchPage)->isAlert() && !header(switchPage)->toolTip().contains(QStringLiteral("142,576")),
                "until the work is done");

    // The left panel and the buttons at the foot of the right one.
    SurveyPanel left;
    InsightPanel right;
    const QStringList leftUsual = left.sectionOrder();
    requireTest(leftUsual.size() == 3 && right.sectionOrder().size() == 4, "both side panels can be arranged");
    const QStringList both{QStringLiteral("display"), QStringLiteral("duplicates"), QStringLiteral("summary")};
    left.setSectionOrder(both);
    right.setSectionOrder(both);
    requireTest(left.sectionOrder().first() == QStringLiteral("display") &&
                    left.sectionOrder().last() == QStringLiteral("sequence") &&
                    right.sectionOrder().first() == QStringLiteral("duplicates"),
                "one saved list arranges both sides");

    DetectorBar* bar = right.detectorBar();
    right.resize(344, 760);
    right.show();
    QApplication::processEvents();
    auto* detect = bar->findChild<QPushButton*>(QStringLiteral("analyzeMedia"));
    auto* picker = bar->findChild<QPushButton*>(QStringLiteral("detectorPicker"));
    auto* cancel = bar->findChild<QPushButton*>(QStringLiteral("cancelAnalysis"));
    auto* retrain = bar->findChild<QPushButton*>(QStringLiteral("retrainModel"));
    bar->setDetectorChoices({{QStringLiteral("a"), QStringLiteral("Detector A")}}, QStringLiteral("a"), true);
    requireTest(!detect->isEnabled() && retrain->isEnabled(), "nothing to detect in without footage");
    bar->setMediaOpen(true);
    requireTest(detect->isEnabled() && picker->isEnabled() &&
                    detect->toolTip().contains(QStringLiteral("Detector A")) &&
                    picker->toolTip().contains(QStringLiteral("Detector A")),
                "the button names the detector it runs");
    bar->setRetraining(100);
    QApplication::processEvents();
    requireTest(retrain->width() >= retrain->sizeHint().width() && detect->width() >= detect->sizeHint().width(),
                "both buttons fit with their whole labels");
    requireTest(retrain->height() >= retrain->sizeHint().height() && detect->height() >= detect->sizeHint().height(),
                "and are not cut off below");
    const int height = bar->height();
    int cancelled = 0;
    QObject::connect(bar, &DetectorBar::analysisCancelRequested, [&cancelled] { ++cancelled; });
    bar->setAnalysisRunning(true);
    requireTest(!detect->isVisible() && cancel->isVisible() && bar->height() == height,
                "while it runs, progress takes the buttons' place");
    cancel->click();
    bar->setAnalysisRunning(false);
    requireTest(cancelled == 1 && detect->isVisible() && detect->isEnabled() && !cancel->isVisible(),
                "and the buttons come back");
    return 0;
}
