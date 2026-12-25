#pragma once

#include <QWidget>

class QLabel;

namespace aquatrack::ui {

// A folding section's header, as in VS Code's side bar: a chevron (down
// when open, right when folded), the section's title, and an optional
// quiet detail after it. Clicking anywhere on it folds or unfolds.
class SectionHeader final : public QWidget {
    Q_OBJECT

public:
    // An empty `title` gives a chevron-only toggle (for a tab strip).
    explicit SectionHeader(const QString& title, QWidget* parent = nullptr);

    [[nodiscard]] bool isExpanded() const { return m_expanded; }
    // Changes the state without emitting toggled().
    void setExpanded(bool expanded);
    // The dim text after the title (a subtitle, or a summary when folded).
    [[nodiscard]] QLabel* detail() const { return m_detail; }
    // A hairline above the header, separating it from the section before
    // (sections in one panel, VS Code style).
    void setDivider(bool divider);
    // The chevron at the right edge, so the title lines up with what is
    // under it.
    void setChevronAtEnd();
    // Where the title starts, from the left edge (with the chevron at the end).
    void setContentsInset(int left);
    // The title can be dragged up and down (see SectionSorter).
    void setMovable();
    // There is work in this section: the detail stands out as an amber tag.
    void setAlert(bool alert);
    [[nodiscard]] bool isAlert() const { return m_alert; }
    // What the section is for, instead of "Expand" / "Collapse".
    void setTip(const QString& tip);

signals:
    // The reviewer folded or unfolded the section.
    void toggled(bool expanded);
    // The title is being dragged; the pointer's height on the screen.
    void dragged(int globalY);
    // By keyboard: one place up (-1) or down (+1).
    void moveRequested(int step);
    void menuRequested(const QPoint& globalPosition);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    void toggle();
    void updateTip();
    void changeEvent(QEvent* event) override;

    QString m_tip;
    QLabel* m_title = nullptr;
    QLabel* m_detail = nullptr;
    bool m_expanded = true;
    bool m_hovered = false;
    bool m_alert = false;
    bool m_movable = false;
    bool m_pressed = false;
    bool m_dragging = false;
    int m_pressedAt = 0;
    bool m_chevronOnly = false;
    bool m_divider = false;
    bool m_chevronAtEnd = false;
};

}  // namespace aquatrack::ui
