// Comments and tags on videos: kept with the project, never lost to a file
// that could not be read.
#include "TestSupport.h"

#include "application/ClipNotes.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

using aquatrack::application::ClipNote;
using aquatrack::application::ClipNotes;

int main()
{
    QTemporaryDir folder;
    const QString project = folder.filePath("Survey");
    requireTest(QDir().mkpath(project + "/annotations"), "a project");
    const QString kept = project + "/annotations/clip_notes.json";
    const QString inside = project + "/media/videos/reef.mp4";
    const QString outside = folder.filePath("elsewhere/bay.mp4");

    ClipNotes notes;
    requireTest(!notes.isOpen() && !notes.set(inside, {"lost", {}}), "nowhere to keep it without a project");
    requireTest(notes.open(kept, project) && notes.note(inside).isEmpty(), "nothing yet");
    requireTest(notes.set(inside, {"  Big school\nat the start ", {" Look again", "look  AGAIN", "", "No fish"}}),
                "written");
    requireTest(notes.set(outside, {"", {"Dark"}}), "a video elsewhere");
    requireTest(notes.note(inside) == ClipNote{"Big school\nat the start", {"Look again", "No fish"}}, "tidied");
    requireTest(notes.tags() == QStringList({"Dark", "Look again", "No fish"}), "the tags in use");

    // The project folder was moved: its own videos keep their notes.
    const QString moved = folder.filePath("Moved");
    requireTest(QDir().rename(project, moved), "moved");
    ClipNotes again;
    requireTest(again.open(moved + "/annotations/clip_notes.json", moved), "opened again");
    requireTest(again.note(moved + "/media/videos/REEF.mp4").comment.startsWith("Big school"), "kept");
    requireTest(again.note(outside).tags == QStringList{"Dark"}, "and the one elsewhere");
    requireTest(again.set(outside, {}) && again.note(outside).isEmpty() && !again.tags().contains("Dark"), "removed");

    // A damaged file is reported and left alone.
    const QString damaged = folder.filePath("damaged.json");
    QFile file(damaged);
    requireTest(file.open(QIODevice::WriteOnly) && file.write("{\"videos\": [") > 0, "damaged");
    file.close();
    QString error;
    requireTest(!again.open(damaged, moved, &error) && !error.isEmpty(), "said so");
    requireTest(!again.set(inside, {"new", {}}) && again.note(inside).isEmpty(), "not written over");
    requireTest(file.open(QIODevice::ReadOnly) && file.readAll() == "{\"videos\": [", "still as it was");
    return 0;
}
