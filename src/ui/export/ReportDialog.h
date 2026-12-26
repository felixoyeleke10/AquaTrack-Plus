#pragma once

#include "ui/export/ProjectReportWriter.h"

#include <QDate>
#include <QDialog>
#include <QPair>
#include <QString>
#include <QTimer>
#include <QVector>

#include <functional>
#include <memory>
#include <optional>

class QCheckBox;
class QComboBox;
class QDateEdit;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class QVBoxLayout;
class QWidget;

namespace aquatrack::ui {

class ReportPages;
class ReportPreview;

// The report builder. On the left what the report covers, what goes in it and
// in which order, its words, and the files; on the right the pages (or the
// tables) as they will come out. Reading and writing happen in the
// background; the window can be closed while a report is being written.
class ReportDialog final : public QDialog {
    Q_OBJECT

public:
    struct Setup {
        QString project;
        // (name, path) of everything in the project.
        QVector<QPair<QString, QString>> media;
        QString folder;  // where reports go unless another is chosen
        QString preparedBy;
        QString organisation;
        // Saves what is on screen and says where everything is kept; nothing
        // when the reviewer called it off. `media` is empty for the whole
        // project.
        std::function<std::optional<application::ReportRequest>(const QStringList& media)> prepare;
        // The report was written (or not), also when this window was closed
        // meanwhile: `seen` is false then.
        std::function<void(const ReportOutcome& outcome, const QString& covers, bool seen)> done;
        std::function<void(const QString& covers)> printed;
    };
    explicit ReportDialog(Setup setup, QWidget* parent = nullptr);

    // Cover one item instead of the whole project.
    void cover(const QString& mediaPath);

    // What the choices on the left come to.
    [[nodiscard]] ReportContents contents() const;

protected:
    void showEvent(QShowEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void done(int result) override;

private:
    struct Preview {
        std::shared_ptr<ReportPages> pages;
        QVector<ReportTable> tables;
    };
    struct Period {
        QDate from;
        QDate to;
    };

    // The left side, one section each.
    QWidget* buildChoices();
    void buildScope(QVBoxLayout* column);
    void buildContents(QVBoxLayout* column);
    void buildWords(QVBoxLayout* column);
    void buildFormat(QVBoxLayout* column);
    QWidget* buildPreview();
    QWidget* buildFooter();

    void applyTemplate(int index);
    void showTemplate();  // the one the parts match, or "My own choice"
    void movePart(int step);
    void setParts(const QVector<ReportPart>& order, const QVector<ReportPart>& chosen);
    void setLogo(const QString& path);
    void saveChoices() const;

    [[nodiscard]] QStringList chosenMedia() const;  // empty: the whole project
    [[nodiscard]] bool anythingChosen() const;
    [[nodiscard]] QString coverText() const;
    [[nodiscard]] QString fileName() const;
    [[nodiscard]] Period period() const;
    [[nodiscard]] ReportFormats formats() const;
    void applyWords(application::ReportRequest& request) const;

    void scopeChanged();
    void readProject();     // again, in the background
    void refreshPreview();  // soon; several changes at once make one preview
    void makePreview();
    void showTables(bool tables);
    void fillTable();
    void refresh();
    void showFolder();

    void generate();
    void finish(const ReportOutcome& outcome);
    void print();
    void openFile(const QString& path);

    Setup m_setup;
    QString m_folder;
    QString m_logoPath;
    QImage m_logo;
    bool m_shown = false;
    bool m_filling = false;  // the choices are being set by the program
    bool m_writing = false;

    std::shared_ptr<const application::ProjectReport> m_report;
    int m_reading = 0;  // the newest reading; an older one is ignored
    bool m_composing = false;
    bool m_composeAgain = false;
    int m_goTo = -1;  // the part just added: shown once it is on the page
    QTimer m_soon;
    Preview m_preview;

    QWidget* m_choices = nullptr;
    QComboBox* m_scope = nullptr;
    QListWidget* m_several = nullptr;
    QComboBox* m_period = nullptr;
    QWidget* m_dates = nullptr;
    QDateEdit* m_from = nullptr;
    QDateEdit* m_to = nullptr;
    QComboBox* m_template = nullptr;
    QListWidget* m_parts = nullptr;
    QCheckBox* m_charts = nullptr;
    QLineEdit* m_title = nullptr;
    QPlainTextEdit* m_introduction = nullptr;
    QLineEdit* m_preparedBy = nullptr;
    QLineEdit* m_organisation = nullptr;
    QLabel* m_logoText = nullptr;
    QPushButton* m_logoClear = nullptr;
    QVector<QPair<QCheckBox*, bool ReportFormats::*>> m_formats;
    QComboBox* m_paper = nullptr;
    QComboBox* m_turn = nullptr;
    QLineEdit* m_name = nullptr;
    QLabel* m_folderText = nullptr;

    QPushButton* m_pagesTab = nullptr;
    QPushButton* m_tablesTab = nullptr;
    QStackedWidget* m_views = nullptr;
    ReportPreview* m_pages = nullptr;
    QLabel* m_place = nullptr;
    QWidget* m_zoomTools = nullptr;
    QLabel* m_zoomText = nullptr;
    QPushButton* m_fit = nullptr;
    QComboBox* m_table = nullptr;
    QTableWidget* m_cells = nullptr;
    QLabel* m_tableNote = nullptr;

    QLabel* m_statusText = nullptr;
    QProgressBar* m_progress = nullptr;
    QWidget* m_links = nullptr;
    QPushButton* m_print = nullptr;
    QPushButton* m_generate = nullptr;
};

}  // namespace aquatrack::ui
