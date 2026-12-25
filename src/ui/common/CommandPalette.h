#pragma once

#include "ui/common/Glyphs.h"

#include <QDialog>
#include <QString>
#include <QVector>

#include <functional>

class QLineEdit;
class QListWidget;

namespace aquatrack::ui {

// Ctrl+K: type a few letters of a command, a video or a track and press Enter.
class CommandPalette final : public QDialog {
    Q_OBJECT

public:
    struct Item {
        QString title;
        QString group;   // "Command", "Video", "Track": what kind of thing it is
        QString detail;  // a shortcut, a folder, a species
        Glyph glyph = Glyph::Search;
        std::function<void()> run;
    };

    CommandPalette(QVector<Item> items, QWidget* parent);

    // Indices of the matches for `text`, best first: every word must appear,
    // and a title that starts with the text beats one that only contains it.
    [[nodiscard]] static QVector<int> matches(const QVector<Item>& items, const QString& text);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void filter(const QString& text);
    void choose();

    QVector<Item> m_items;
    QLineEdit* m_field = nullptr;
    QListWidget* m_list = nullptr;
};

}  // namespace aquatrack::ui
