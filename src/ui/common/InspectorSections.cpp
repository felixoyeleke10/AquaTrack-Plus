#include "ui/common/InspectorSections.h"

#include "ui/common/SectionHeader.h"
#include "ui/common/SectionSorter.h"

#include <QLabel>
#include <QLocale>
#include <QVBoxLayout>

namespace aquatrack::ui {

InspectorSections::InspectorSections(QWidget* parent) : QWidget(parent)
{
    setProperty("role", "bare");
    m_column = new QVBoxLayout(this);
    m_column->setContentsMargins(0, 4, 0, 4);
    m_column->setSpacing(0);
    m_sorter = new SectionSorter(m_column);
    m_column->addStretch(0);  // takes the room while every section is folded
}

int InspectorSections::addPage(const QString& id, const QString& label, QWidget* page, const QString& tooltip)
{
    const int index = int(m_pages.size());
    auto* header = new SectionHeader(label, this);
    header->setObjectName(QStringLiteral("inspectorSection%1").arg(index));
    header->setChevronAtEnd();
    header->setContentsInset(16);
    header->setFixedHeight(38);
    header->setExpanded(false);
    header->setTip(tooltip);
    page->setParent(this);
    page->hide();
    m_column->insertWidget(m_column->count() - 1, header);
    m_column->insertWidget(m_column->count() - 1, page, 1);
    m_pages.push_back({header, page, tooltip});
    m_sorter->add(id, header, page);
    connect(header, &SectionHeader::toggled, this, [this, index](bool open) { this->open(open ? index : -1); });
    if (index == 0)
        open(0);
    return index;
}

QStringList InspectorSections::order() const { return m_sorter->order(); }
void InspectorSections::setOrder(const QStringList& ids) { m_sorter->setOrder(ids); }

void InspectorSections::setPageCount(int index, int count)
{
    if (index < 0 || index >= m_pages.size())
        return;
    auto* detail = m_pages[index].header->detail();
    detail->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    detail->setText(QLocale::system().toString(count));
    detail->setVisible(count > 0);
}

void InspectorSections::setPageAlert(int index, bool alert, const QString& tooltip)
{
    if (index < 0 || index >= m_pages.size())
        return;
    const auto& page = m_pages[index];
    page.header->setAlert(alert);
    page.header->setTip(alert && !tooltip.isEmpty() ? tooltip : page.tooltip);
}

void InspectorSections::setPageEnabled(int index, bool enabled)
{
    if (index < 0 || index >= m_pages.size() || m_pages[index].header->isEnabled() == enabled)
        return;
    const auto& page = m_pages[index];
    page.header->setEnabled(enabled);
    page.header->setTip(enabled ? page.tooltip : page.tooltip + QStringLiteral("\nNothing to show yet"));
    if (enabled || index != m_current)
        return;
    int next = 0;
    while (next < m_pages.size() && !m_pages[next].header->isEnabled())
        ++next;
    open(next < m_pages.size() ? next : -1);
}

void InspectorSections::setCurrentPage(int index)
{
    if (index >= 0 && index < m_pages.size())
        open(index);
}

void InspectorSections::open(int index)
{
    if (index == m_current)
        return;
    // Close before opening, or the panel asks for the height of both.
    if (m_current >= 0) {
        m_pages[m_current].body->hide();
        m_pages[m_current].header->setExpanded(false);
    }
    m_current = index;
    if (index >= 0) {
        m_pages[index].header->setExpanded(true);
        m_pages[index].body->show();
    }
    m_column->setStretch(m_column->count() - 1, index < 0 ? 1 : 0);
    emit currentPageChanged(index);
}

}  // namespace aquatrack::ui
