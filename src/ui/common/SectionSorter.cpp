#include "ui/common/SectionSorter.h"

#include "ui/common/SectionHeader.h"
#include "ui/common/ContextMenu.h"

#include <QMenu>
#include <QVBoxLayout>

#include <algorithm>

namespace aquatrack::ui {

SectionSorter::SectionSorter(QVBoxLayout* column) : QObject(column), m_column(column) {}

void SectionSorter::add(const QString& id, SectionHeader* header, QWidget* body)
{
    m_sections.push_back({id, header, body, 0});
    m_usual << id;
    header->setDivider(m_sections.size() > 1);
    header->setMovable();
    connect(header, &SectionHeader::dragged, this, [this, header](int globalY) { drag(header, globalY); });
    connect(header, &SectionHeader::moveRequested, this, [this, header](int step) {
        const int from = indexOf(header);
        move(from, from + step);
        header->setFocus();
    });
    connect(header, &SectionHeader::menuRequested, this,
            [this, header](const QPoint& position) { showMenu(header, position); });
}

QStringList SectionSorter::order() const
{
    QStringList ids;
    for (const auto& section : m_sections)
        ids << section.id;
    return ids;
}

void SectionSorter::setOrder(const QStringList& ids)
{
    const auto place = [&](const Section& section) {
        const int named = int(ids.indexOf(section.id));
        return named >= 0 ? named : int(ids.size() + m_usual.indexOf(section.id));
    };
    auto sorted = m_sections;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [&](const Section& left, const Section& right) { return place(left) < place(right); });
    m_sections = std::move(sorted);
    layOut();
}

int SectionSorter::indexOf(const SectionHeader* header) const
{
    for (int index = 0; index < m_sections.size(); ++index)
        if (m_sections[index].header == header)
            return index;
    return -1;
}

void SectionSorter::drag(SectionHeader* header, int globalY)
{
    // Its place is after every other title the pointer is below. Only titles
    // count, so a tall open section cannot make it jump back and forth.
    int to = 0;
    for (const auto& section : std::as_const(m_sections))
        if (section.header != header &&
            globalY > section.header->mapToGlobal(QPoint(0, section.header->height() / 2)).y())
            ++to;
    move(indexOf(header), to);
}

void SectionSorter::move(int from, int to)
{
    if (from < 0 || to < 0 || to >= m_sections.size() || from == to)
        return;
    m_sections.move(from, to);
    layOut();
    emit orderChanged();
}

void SectionSorter::showMenu(SectionHeader* header, const QPoint& globalPosition)
{
    const int at = indexOf(header);
    QMenu menu(header);
    roundMenu(&menu);
    auto* up = menu.addAction(QStringLiteral("Move up\tAlt+Up"));
    up->setEnabled(at > 0);
    auto* down = menu.addAction(QStringLiteral("Move down\tAlt+Down"));
    down->setEnabled(at + 1 < m_sections.size());
    menu.addSeparator();
    auto* usual = menu.addAction(QStringLiteral("Usual order"));
    usual->setEnabled(order() != m_usual);
    const QAction* chosen = menu.exec(globalPosition);
    if (chosen == up) {
        move(at, at - 1);
    } else if (chosen == down) {
        move(at, at + 1);
    } else if (chosen == usual) {
        setOrder(m_usual);
        emit orderChanged();
    }
}

void SectionSorter::layOut()
{
    if (m_sections.isEmpty())
        return;
    int first = m_column->count();
    for (auto& section : m_sections) {
        first = std::min(first, m_column->indexOf(section.header));
        section.stretch = m_column->stretch(m_column->indexOf(section.body));
    }
    for (const auto& section : std::as_const(m_sections)) {
        m_column->removeWidget(section.header);
        m_column->removeWidget(section.body);
    }
    for (int index = 0; index < m_sections.size(); ++index) {
        const auto& section = m_sections[index];
        section.header->setDivider(index > 0);
        m_column->insertWidget(first + 2 * index, section.header);
        m_column->insertWidget(first + 2 * index + 1, section.body, section.stretch);
    }
    m_column->activate();  // the next move of a drag goes by the new places
}

}  // namespace aquatrack::ui
