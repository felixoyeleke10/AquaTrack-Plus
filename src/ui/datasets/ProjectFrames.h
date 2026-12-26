#pragma once

#include "application/AnnotatedFrames.h"
#include "data/media/MediaSource.h"

#include <QHash>
#include <QPixmap>
#include <QSet>
#include <QStringList>
#include <QThreadPool>
#include <QWidget>

#include <memory>

class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;
class QStackedWidget;
class QTimer;

// The frames of the open project that somebody has checked, as pictures with
// their boxes, and what each still needs before it can train the detector.
class ProjectFrames final : public QWidget {
    Q_OBJECT

public:
    explicit ProjectFrames(QWidget* parent = nullptr);
    ~ProjectFrames() override;

    // `picturesFolder`: the project's training/ folder, for pictures already
    // saved there. An empty `store` means no project is open.
    void setProject(const QStringList& media, const QString& store, const QString& picturesFolder);
    // The annotations changed; read again now, or when next on screen.
    void refresh();
    // One line for the page's header.
    [[nodiscard]] QString summary() const { return m_summary; }
    [[nodiscard]] int count() const { return int(m_found.frames.size()); }

signals:
    void summaryChanged();
    void openRequested(QString mediaPath, int frame);
    void foldersRequested();
    void retrainRequested();

protected:
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    struct Sources;  // opened media, shared with the picture threads

    void present(const aquatrack::application::AnnotatedFrames& found);
    void fillList();
    void fitCards();
    void showDetail();
    void loadPictures();
    void openCurrent();
    [[nodiscard]] const aquatrack::application::AnnotatedFrame* current() const;
    [[nodiscard]] static QString keyOf(const aquatrack::application::AnnotatedFrame& frame);

    QStringList m_media;
    QString m_store;
    QString m_picturesFolder;
    QString m_summary;
    aquatrack::application::AnnotatedFrames m_found;
    bool m_stale = true;
    int m_request = 0;

    QComboBox* m_state = nullptr;
    QComboBox* m_video = nullptr;
    QPushButton* m_retrain = nullptr;
    QStackedWidget* m_views = nullptr;
    QListWidget* m_grid = nullptr;
    QLabel* m_emptyTitle = nullptr;
    QLabel* m_emptyText = nullptr;
    QLabel* m_note = nullptr;
    QWidget* m_detail = nullptr;
    QLabel* m_picture = nullptr;
    QLabel* m_name = nullptr;
    QLabel* m_facts = nullptr;
    QLabel* m_next = nullptr;

    QHash<QString, QPixmap> m_pictures;
    QStringList m_pictureOrder;  // oldest first, for dropping
    QSet<QString> m_loading;
    QTimer* m_loadTimer = nullptr;
    std::shared_ptr<Sources> m_sources;
    QThreadPool m_reader;
    QThreadPool m_decoder;
};
