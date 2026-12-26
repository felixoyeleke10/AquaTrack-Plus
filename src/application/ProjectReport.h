#pragma once

#include "application/ClipNotes.h"
#include "application/ProjectHistory.h"
#include "application/ProjectSummary.h"
#include "data/observations/JsonObservationRepository.h"

#include <QDate>
#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVector>

namespace aquatrack::application {

// "Model X (id) · BoT-SORT · threshold 0.25 · run 3 Mar 2026": the settings
// behind a count, in one line. Empty when no run is recorded.
[[nodiscard]] QString methodLine(const data::DetectorRun& run);

// What a report is asked to cover, and where the project keeps it.
struct ReportRequest {
    QString project;
    QString organisation;  // from Settings; may be empty
    QString preparedBy;
    QStringList media;         // what it covers, in project order
    bool wholeProject = true;  // false: `media` is some of its items
    int itemsInProject = 0;    // when it is only some of them
    QDate from;                // activity from this day on; invalid: all of it
    QDate to;                  // and up to this day
    QString detectorId;        // the one the project runs (see summarizeProject)

    QString root;       // the project's folder
    QString store;      // observations.json
    QString history;    // history.jsonl
    QString snapshots;  // folder of saved pictures
};

// One video file: a clip of a sequence, or a video on its own.
struct ReportVideo {
    QString path;
    QString name;
    bool available = false;
    int firstFrame = 1;  // in its sequence
    int frames = 0;
    qint64 durationMs = 0;
    int boxes = 0;
    int checked = 0;
    int tracks = 0;
    int confirmed = 0;  // tracks with at least one checked box
    int watched = 0;    // frames played or stepped through
    int complete = 0;   // frames marked complete
    ClipNote note;
};

// One item of the project: a sequence or a video.
struct ReportMedia {
    QString name;
    media::MediaKind kind = media::MediaKind::Missing;
    bool available = false;
    bool analysed = false;  // detection was run on it, or it was annotated
    int frames = 0;
    qint64 durationMs = 0;
    int boxes = 0;
    int checked = 0;
    int tracks = 0;
    int confirmed = 0;
    int peak = 0;  // most fish in one frame
    int watched = 0;
    int complete = 0;
    QString method;              // see methodLine()
    QVector<ReportVideo> videos;  // its clips; the video itself when it has none
    QVector<int> overTime;       // different tracks in each equal part of it
};

// One tracked fish, for the tables.
struct ReportFish {
    QString media;
    QString video;
    qint64 track = 0;
    QString species;
    qint64 firstFrame = 0;
    qint64 lastFrame = 0;
    qint64 firstMs = 0;
    qint64 lastMs = 0;
    int boxes = 0;
    int checked = 0;
    double meanScore = 0.0;
};

// What one person did to one item in one day, the same action together.
struct ReportActivity {
    QDateTime first;
    QDateTime last;
    QString who;
    QString action;
    QString media;
    int times = 0;
    QStringList details;  // one per time it was given
};

struct ReportPerson {
    QString name;
    int boxes = 0;            // checked by them, as the project is now
    qint64 lastCheckedMs = 0;
    int actions = 0;          // recorded in the period
};

struct ReportPicture {
    QString path;
    QDateTime at;
};

// Everything a project holds and everything that was done to it. Results
// describe the project as it is now; only the activity follows the period.
struct ProjectReport {
    ReportRequest request;
    QDateTime created;
    ProjectSummary totals;  // footage counted once
    QVector<ReportMedia> media;
    QVector<ReportFish> fish;
    QVector<ReportPerson> people;
    QVector<HistoryEntry> history;  // oldest first
    QVector<ReportActivity> activity;  // by day, oldest first
    QVector<ReportPicture> pictures;  // newest first
    int complete = 0;  // frames marked complete, footage counted once
    // Files that are there but could not be read: the report says so rather
    // than leave their contents out quietly.
    QStringList problems;

    // Before the period was applied, so another one needs no second reading.
    QVector<HistoryEntry> allHistory;
    QVector<ReportPicture> allPictures;
};

// Reads the project's files, not the screen: save first. Takes seconds for a
// large project, so not on the interface's thread.
[[nodiscard]] ProjectReport buildProjectReport(const ReportRequest& request);

// Shows only what was done in these days (both included; an invalid day is no
// limit). Quick. The results stay as they are.
void limitActivity(ProjectReport& report, const QDate& from, const QDate& to);

}  // namespace aquatrack::application
