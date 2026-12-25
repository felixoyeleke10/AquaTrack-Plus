#pragma once

#include <QDateTime>
#include <QFrame>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>

class QVBoxLayout;

namespace aquatrack::ui {

enum class NoticeKind { Info, Success, Warning, Error };

// Something the app has to say that needs no answer. (A decision - keep or
// replace, copy or link - is still a dialog: it has to stop and wait.)
struct Notice {
    NoticeKind kind = NoticeKind::Info;
    QString title;  // what happened
    QString text;   // why
    QString next;   // what to do about it
    QString actionText;             // e.g. "Undo"; empty for none
    std::function<void()> action;
    QPointer<QObject> owner;        // the action is dropped with it
    QString tag;                    // retire(tag) takes the offer back
    QDateTime at;
    int id = 0;
};

// Work running in the background, and how it ended.
struct Job {
    QString text;
    int percent = -1;  // -1: no telling
    QDateTime started;
    QDateTime ended;   // null while it runs
    bool failed = false;
};

// Everything said and run this session. Toasts show notices as they arrive;
// the activity centre lists them afterwards.
class NoticeCenter final : public QObject {
    Q_OBJECT

public:
    static NoticeCenter& instance();

    void post(Notice notice);
    // The offer no longer applies (another edit was made since).
    void retire(const QString& tag);
    // What is running; empty text when it stopped. Jobs that were over in a
    // moment (an autosave) are not kept in the list.
    void setJob(const QString& text, int percent);
    void clear();

    [[nodiscard]] const QList<Notice>& notices() const { return m_notices; }
    [[nodiscard]] const QList<Job>& jobs() const { return m_jobs; }  // newest first

signals:
    void posted(const aquatrack::ui::Notice& notice);
    void retired(const QString& tag);
    void changed();

private:
    QList<Notice> m_notices;  // newest first
    QList<Job> m_jobs;
    int m_nextId = 1;
};

// Drop-in for the message boxes that only had an OK button.
namespace notify {
void warning(QObject* owner, const QString& title, const QString& text);
void information(QObject* owner, const QString& title, const QString& text);
void success(QObject* owner, const QString& title, const QString& text = {});
// With something to do about it, such as Undo.
void offer(QObject* owner, NoticeKind kind, const QString& title, const QString& text,
           const QString& actionText, std::function<void()> action, const QString& tag = {});
}  // namespace notify

// Shows notices in the bottom right corner of `parent`, above `bottomMargin`
// pixels. Errors stay until closed; the rest leave by themselves.
class ToastHost final : public QWidget {
    Q_OBJECT

public:
    ToastHost(QWidget* parent, int bottomMargin);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void show(const Notice& notice);
    void place();

    int m_bottomMargin = 0;
    QVBoxLayout* m_column = nullptr;
};

// The panel behind the bell: what is running, what needs attention, and what
// was said earlier.
class ActivityCentre final : public QFrame {
    Q_OBJECT

public:
    explicit ActivityCentre(QWidget* parent);
    // Standing problems (a missing FFmpeg, a broken model manifest).
    void setProblems(const QStringList& problems);
    void popUpUnder(QWidget* anchor);

private:
    void rebuild();

    QStringList m_problems;
    QVBoxLayout* m_list = nullptr;
};

}  // namespace aquatrack::ui
