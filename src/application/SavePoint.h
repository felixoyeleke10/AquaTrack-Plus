#pragma once

#include <QDateTime>
#include <QString>

namespace aquatrack::application {

// Edits save themselves, so that a crash costs nothing, and yet a reviewer
// can close without keeping them: the annotations as they were last saved on
// purpose are set aside before the first edit is written over them.
class SavePoint {
public:
    // Follows another annotation file. Whatever is in it counts as saved.
    void open(const QString& store);
    // Call before writing an edit. False when the file could not be set
    // aside: the edit can still be saved, but not taken back.
    bool keep();
    // Something was written since the last save, and can be taken back.
    [[nodiscard]] bool pending() const { return m_pending; }
    [[nodiscard]] QDateTime since() const { return m_since; }
    // What is in the file now is what the reviewer wants.
    void commit();
    // Puts the file back as it was. What it replaces is set aside in turn, as
    // discardedPath(), until the next time.
    bool restore(QString* error = nullptr);
    [[nodiscard]] QString discardedPath() const;

private:
    [[nodiscard]] QString keptPath() const;
    QString m_store;
    QDateTime m_since;
    bool m_pending = false;
    bool m_wasThere = false;  // the file existed when it was set aside
};

}  // namespace aquatrack::application
