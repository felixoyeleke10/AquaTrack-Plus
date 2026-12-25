#pragma once

#include <QString>
#include <QVector>
#include <QWidget>

class QVBoxLayout;

namespace aquatrack::ui {

class SectionHeader;

// A panel of named sections, one under the other, like the folding sections
// on the left of the Review page. One is open at a time and gets all the
// height the headers leave, because each holds a long list; how many items
// the others have stays in view on their headers. Sections with nothing to
// show are greyed out.
//
// Adding a page is one call:
//     sections->addPage(QStringLiteral("Events"), widget);
class InspectorSections final : public QWidget {
    Q_OBJECT

public:
    explicit InspectorSections(QWidget* parent = nullptr);

    // Returns the page's index. Pages are shown in the order added.
    int addPage(const QString& label, QWidget* page, const QString& tooltip = {});

    // A count on the header (0 hides it).
    void setPageCount(int index, int count);
    // A disabled section cannot be opened. If it was the open one, the first
    // enabled one opens instead.
    void setPageEnabled(int index, bool enabled);
    void setCurrentPage(int index);
    // The open section, or -1 while the reviewer has folded them all.
    [[nodiscard]] int currentPage() const { return m_current; }
    [[nodiscard]] int pageCount() const { return int(m_pages.size()); }

signals:
    void currentPageChanged(int index);

private:
    struct Page {
        SectionHeader* header = nullptr;
        QWidget* body = nullptr;
        QString tooltip;
    };
    void open(int index);  // -1: none

    QVBoxLayout* m_column = nullptr;
    QVector<Page> m_pages;
    int m_current = -1;
};

}  // namespace aquatrack::ui
