#include "TestSupport.h"

#include "ui/common/InspectorSections.h"
#include "ui/common/SectionHeader.h"

#include <QApplication>
#include <QLabel>
#include <QMouseEvent>

using aquatrack::ui::InspectorSections;
using aquatrack::ui::SectionHeader;

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    InspectorSections sections;
    int changes = 0;
    QObject::connect(&sections, &InspectorSections::currentPageChanged, [&changes] { ++changes; });

    auto* frame = new QLabel(QStringLiteral("frame"));
    auto* switches = new QLabel(QStringLiteral("switches"));
    auto* confidence = new QLabel(QStringLiteral("confidence"));
    const int framePage = sections.addPage(QStringLiteral("In frame"), frame);
    const int switchPage = sections.addPage(QStringLiteral("ID switches"), switches);
    const int confidencePage = sections.addPage(QStringLiteral("Confidence"), confidence);
    sections.resize(300, 600);
    sections.show();
    const auto shown = [&] {  // the only page on screen
        QLabel* found = nullptr;
        for (auto* page : {frame, switches, confidence})
            if (page->isVisible())
                found = found ? nullptr : page;
        return found;
    };
    const auto click = [&](int index) {
        auto* header = sections.findChild<SectionHeader*>(QStringLiteral("inspectorSection%1").arg(index));
        const QPointF at(20, 10);
        QMouseEvent press(QEvent::MouseButtonPress, at, header->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        QApplication::sendEvent(header, &press);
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
    return 0;
}
