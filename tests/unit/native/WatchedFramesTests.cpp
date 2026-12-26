// What a reviewer has watched: kept per video, in stretches.
#include "TestSupport.h"

#include "application/WatchedFrames.h"

#include <QFile>
#include <QTemporaryDir>

using aquatrack::application::WatchedFrames;

int main()
{
    QTemporaryDir folder;
    const QString path = folder.filePath("watched.json");
    WatchedFrames watched;
    watched.open(path);
    requireTest(!watched.contains("reef", 1) && !watched.isDirty(), "nothing yet");
    for (int frame = 5; frame <= 9; ++frame)
        requireTest(watched.mark("reef", frame), "seen for the first time");
    requireTest(!watched.mark("reef", 7) && !watched.mark("reef", 0), "once is enough");
    requireTest(watched.mark("reef", 20) && watched.mark("bay", 1), "elsewhere");
    requireTest(watched.save() && !watched.isDirty() && !watched.save(), "written, once");

    WatchedFrames again;
    again.open(path);
    requireTest(!again.contains("reef", 4) && again.contains("reef", 5) && again.contains("reef", 9) &&
                    !again.contains("reef", 10) && again.contains("reef", 20) && !again.contains("reef", 21) &&
                    again.contains("bay", 1),
                "kept for next time");
    again.clear("reef", 6, 8);
    requireTest(again.contains("reef", 5) && !again.contains("reef", 6) && !again.contains("reef", 8) &&
                    again.contains("reef", 9) && again.isDirty(),
                "one clip starts over");
    // Frames 1 to 10 are gone, and the rest move up.
    again.move("reef", "north reef", [](int frame) { return frame > 10 ? frame - 10 : 0; });
    requireTest(!again.contains("reef", 5) && !again.contains("north reef", 5) && again.contains("north reef", 10),
                "a rearranged sequence");
    again.clear("bay");
    requireTest(!again.contains("bay", 1), "all of it");

    QFile damaged(path);
    requireTest(damaged.open(QIODevice::WriteOnly) && damaged.write("{\"watched\":{\"a\":[[0,4],[3],[9,2],\"x\",[2,3]]}}") > 0, "damage");
    damaged.close();
    again.open(path);
    requireTest(!again.contains("a", 1) && again.contains("a", 2) && again.contains("a", 3) && !again.contains("a", 4),
                "a damaged file gives what it can");
    return 0;
}
