#include "ui/common/CommandPalette.h"

#include "ui/AppTheme.h"
#include "ui/common/Widgets.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace aquatrack::ui {
namespace {
constexpr int kShown = 60;
}

QVector<int> CommandPalette::matches(const QVector<Item>& items, const QString& text)
{
    const QString wanted = text.simplified();
    const QStringList words = wanted.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    QVector<std::pair<int, int>> found;  // (rank, index)
    for (int index = 0; index < items.size(); ++index) {
        const auto& item = items.at(index);
        const QString all = item.title + QLatin1Char(' ') + item.group + QLatin1Char(' ') + item.detail;
        const bool every = std::all_of(words.cbegin(), words.cend(), [&](const QString& word) {
            return all.contains(word, Qt::CaseInsensitive);
        });
        if (!every)
            continue;
        int rank = 3;
        if (item.title.compare(wanted, Qt::CaseInsensitive) == 0)
            rank = 0;
        else if (item.title.startsWith(wanted, Qt::CaseInsensitive))
            rank = 1;
        else if (item.title.contains(wanted, Qt::CaseInsensitive))
            rank = 2;
        found.push_back({rank, index});
    }
    std::sort(found.begin(), found.end());
    QVector<int> result;
    for (const auto& [rank, index] : std::as_const(found))
        result.push_back(index);
    return result;
}

CommandPalette::CommandPalette(QVector<Item> items, QWidget* parent)
    : QDialog(parent, Qt::Popup | Qt::FramelessWindowHint), m_items(std::move(items))
{
    setObjectName(QStringLiteral("commandPalette"));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(620, 440);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* frame = new QFrame(this);
    frame->setProperty("role", "popup");
    outer->addWidget(frame);
    auto* column = new QVBoxLayout(frame);
    column->setContentsMargins(12, 12, 12, 12);
    column->setSpacing(8);
    m_field = new QLineEdit(frame);
    m_field->setObjectName(QStringLiteral("paletteField"));
    m_field->setPlaceholderText(QStringLiteral("Search commands, videos and tracks"));
    m_field->setAccessibleName(m_field->placeholderText());
    m_field->installEventFilter(this);
    column->addWidget(m_field);
    m_list = new QListWidget(frame);
    m_list->setObjectName(QStringLiteral("paletteList"));
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->setIconSize(QSize(16, 16));
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    column->addWidget(m_list, 1);
    column->addWidget(typedLabel(QStringLiteral("↑ ↓ to choose  ·  Enter to go  ·  Esc to close"),
                                 "dim", frame));
    connect(m_field, &QLineEdit::textChanged, this, &CommandPalette::filter);
    connect(m_field, &QLineEdit::returnPressed, this, &CommandPalette::choose);
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        m_list->setCurrentItem(item);
        choose();
    });
    filter(QString());
    m_field->setFocus();
}

void CommandPalette::filter(const QString& text)
{
    m_list->clear();
    const auto found = matches(m_items, text);
    for (const int index : found) {
        if (m_list->count() >= kShown)
            break;
        const auto& item = m_items.at(index);
        auto* row = new QListWidgetItem(
            glyphIcon(item.glyph, 16, palette::TextSecondary, palette::TextPrimary), item.title, m_list);
        row->setData(Qt::UserRole, index);
        const QString right = item.detail.isEmpty() ? item.group
                                                    : item.group + QStringLiteral("  ·  ") + item.detail;
        auto* host = new QWidget(m_list);
        host->setAttribute(Qt::WA_TransparentForMouseEvents);
        host->setProperty("role", "bare");
        auto* layout = new QHBoxLayout(host);
        layout->setContentsMargins(0, 0, 12, 0);
        layout->addStretch();
        layout->addWidget(typedLabel(right, "dim", host));
        m_list->setItemWidget(row, host);
    }
    if (m_list->count() == 0) {
        auto* none = new QListWidgetItem(QStringLiteral("Nothing matches. Try fewer letters."), m_list);
        none->setFlags(Qt::NoItemFlags);
    } else {
        m_list->setCurrentRow(0);
    }
}

void CommandPalette::choose()
{
    auto* item = m_list->currentItem();
    if (!item || !item->flags().testFlag(Qt::ItemIsEnabled))
        return;
    const int index = item->data(Qt::UserRole).toInt();
    const auto run = m_items.at(index).run;
    QWidget* window = parentWidget();
    close();
    // After the popup is gone, so a dialog the command opens gets the focus.
    if (run && window)
        QTimer::singleShot(0, window, run);
}

bool CommandPalette::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_field && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        const int rows = m_list->count();
        int step = 0;
        if (key == Qt::Key_Down)
            step = 1;
        else if (key == Qt::Key_Up)
            step = -1;
        else if (key == Qt::Key_PageDown)
            step = 8;
        else if (key == Qt::Key_PageUp)
            step = -8;
        if (step != 0 && rows > 0) {
            m_list->setCurrentRow(std::clamp(m_list->currentRow() + step, 0, rows - 1));
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

}  // namespace aquatrack::ui
