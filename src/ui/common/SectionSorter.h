#pragma once

#include <QObject>
#include <QStringList>
#include <QVector>

class QVBoxLayout;
class QWidget;

namespace aquatrack::ui {

class SectionHeader;

// Lets the reviewer put a panel's sections in the order they like: by
// dragging a title, with Alt+Up / Alt+Down, or from its right-click menu.
// Each section is a header and the body under it, next to each other in one
// column. Folding, sizes and what a section shows are not affected.
class SectionSorter final : public QObject {
    Q_OBJECT

public:
    explicit SectionSorter(QVBoxLayout* column);

    // The header and body, already in the column after those added before.
    void add(const QString& id, SectionHeader* header, QWidget* body);
    [[nodiscard]] QStringList order() const;
    // Sections not named (new in this version) follow in their usual order;
    // names that are not here are ignored. Does not emit orderChanged().
    void setOrder(const QStringList& ids);

signals:
    // The reviewer moved a section.
    void orderChanged();

private:
    struct Section {
        QString id;
        SectionHeader* header = nullptr;
        QWidget* body = nullptr;
        int stretch = 0;
    };
    [[nodiscard]] int indexOf(const SectionHeader* header) const;
    void drag(SectionHeader* header, int globalY);
    void move(int from, int to);
    void showMenu(SectionHeader* header, const QPoint& globalPosition);
    void layOut();

    QVBoxLayout* m_column;
    QVector<Section> m_sections;  // as shown
    QStringList m_usual;
};

}  // namespace aquatrack::ui
