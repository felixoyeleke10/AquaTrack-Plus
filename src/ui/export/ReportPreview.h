#pragma once

#include "ui/export/ReportPages.h"

#include <QAbstractScrollArea>
#include <QHash>
#include <QPixmap>

#include <memory>

namespace aquatrack::ui {

// The pages of a report, one under the other, as they will be printed. Only
// the pages in sight are drawn, so a long activity log costs nothing.
class ReportPreview final : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit ReportPreview(QWidget* parent = nullptr);

    // Keeps the place in the report. Null shows `message` instead.
    void setPages(std::shared_ptr<ReportPages> pages, const QString& message = {});
    [[nodiscard]] const std::shared_ptr<ReportPages>& pages() const { return m_pages; }

    // 1.0 is the size on paper; 0 fits the width of the window.
    void setZoom(double zoom);
    [[nodiscard]] double zoom() const;  // as shown
    [[nodiscard]] bool fitsWidth() const { return m_zoom <= 0.0; }
    void zoomBy(int steps);

    [[nodiscard]] int currentPage() const;  // from 0
    // Scrolls to where a ReportPart starts; does nothing when it has no
    // heading in this report.
    void goToPart(int part);

signals:
    void viewChanged();  // another page or zoom

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void scrollContentsBy(int dx, int dy) override;

private:
    [[nodiscard]] QSizeF pageSize() const;
    [[nodiscard]] double topOf(int page) const;
    [[nodiscard]] QPixmap picture(int page);
    void layOut();

    std::shared_ptr<ReportPages> m_pages;
    QString m_message;
    QHash<int, QPixmap> m_drawn;
    double m_zoom = 0.0;
};

}  // namespace aquatrack::ui
