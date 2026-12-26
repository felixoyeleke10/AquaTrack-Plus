#include "application/BlindReview.h"

#include "application/ProjectLayout.h"
#include "application/controllers/ProjectController.h"
#include "data/observations/JsonObservationRepository.h"
#include "domain/IoUTracker.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <map>
#include <set>
#include <vector>

namespace aquatrack::application {
namespace {

using Frames = std::map<std::int64_t, std::vector<domain::Observation>>;

Frames boxesIn(const data::JsonObservationRepository& store, const domain::VideoId& id,
               const std::set<std::int64_t>& frames)
{
    Frames result;
    for (auto& item : store.observationsForVideo(id))
        if (frames.contains(item.frameIndex))
            result[item.frameIndex].push_back(std::move(item));
    return result;
}

int fishIn(const Frames& frames)
{
    std::set<domain::LocalTrackId> fish;
    for (const auto& [frame, boxes] : frames)
        for (const auto& box : boxes)
            fish.insert(box.localTrackId);
    return int(fish.size());
}

}  // namespace

QString createBlindProject(const domain::ProjectManifest& source, const QString& parentFolder,
                           const QString& name, QStringList* leftOut, QString* error)
{
    const auto fail = [error](const QString& why) {
        if (error)
            *error = why;
        return QString();
    };
    const QString folderName = ProjectLayout::folderNameFor(name);
    if (name.trimmed().isEmpty() || folderName.isEmpty())
        return fail(QStringLiteral("A name is required"));
    const QString folder = QDir(parentFolder).filePath(folderName);
    // Never into a folder that is in use: it could hold somebody's boxes.
    if (QFileInfo::exists(folder) && !QDir(folder).isEmpty())
        return fail(QStringLiteral("%1 already exists and is not empty")
                        .arg(QDir::toNativeSeparators(folder)));
    if (!QDir().mkpath(folder))
        return fail(QStringLiteral("Could not create %1").arg(QDir::toNativeSeparators(folder)));

    ProjectController project;
    if (!project.createProject(QDir(folder).filePath(folderName + QStringLiteral(".aqp")), name, error))
        return {};
    for (const auto& path : source.mediaPaths) {
        const QString item = QString::fromStdString(path);
        if (QFileInfo::exists(QDir(item).filePath(QStringLiteral("gt/gt.txt")))) {
            if (leftOut)
                *leftOut << QFileInfo(item).fileName();
            continue;
        }
        if (!project.addMedia(item, error))
            return {};
    }
    return project.saveProject(error) ? project.projectPath() : QString();
}

double Agreement::score() const
{
    const int boxes = boxesFirst + boxesSecond;
    return boxes ? 2.0 * matched / boxes : 0.0;
}

Agreement compareReviewers(const data::JsonObservationRepository& first,
                           const data::JsonObservationRepository& second)
{
    constexpr float SameFish = 0.5F;
    Agreement result;
    double overlaps = 0.0;
    std::set<domain::VideoId> media;
    for (const auto& [id, frames] : first.completeFrames())
        media.insert(id);
    for (const auto& [id, frames] : second.completeFrames())
        media.insert(id);

    for (const auto& id : media) {
        const auto framesFirst = first.completeFrames(id);
        const auto framesSecond = second.completeFrames(id);
        std::set<std::int64_t> both;
        std::ranges::set_intersection(framesFirst, framesSecond, std::inserter(both, both.end()));
        result.onlyFirst += int(framesFirst.size() - both.size());
        result.onlySecond += int(framesSecond.size() - both.size());
        if (both.empty())
            continue;
        ++result.media;
        result.frames += int(both.size());

        const Frames a = boxesIn(first, id, both);
        const Frames b = boxesIn(second, id, both);
        result.fishFirst += fishIn(a);
        result.fishSecond += fishIn(b);
        for (const auto& [frame, boxes] : a)
            result.boxesFirst += int(boxes.size());
        for (const auto& [frame, boxes] : b)
            result.boxesSecond += int(boxes.size());

        for (const auto& [frame, mine] : a) {
            const auto theirs = b.find(frame);
            if (theirs == b.end())
                continue;
            struct Pair { float overlap; std::size_t i, j; };
            std::vector<Pair> pairs;
            for (std::size_t i = 0; i < mine.size(); ++i)
                for (std::size_t j = 0; j < theirs->second.size(); ++j)
                    if (const float o = ::aquatrack::intersectionOverUnion(mine[i].box, theirs->second[j].box);
                        o >= SameFish)
                        pairs.push_back({o, i, j});
            std::ranges::stable_sort(pairs, std::greater{}, &Pair::overlap);
            std::set<std::size_t> usedMine;
            std::set<std::size_t> usedTheirs;
            for (const auto& pair : pairs) {
                if (usedMine.contains(pair.i) || usedTheirs.contains(pair.j))
                    continue;
                usedMine.insert(pair.i);
                usedTheirs.insert(pair.j);
                ++result.matched;
                overlaps += pair.overlap;
            }
        }
    }
    if (result.matched)
        result.overlap = overlaps / result.matched;
    return result;
}

QString describe(const Agreement& agreement)
{
    const QString waiting =
        agreement.onlyFirst || agreement.onlySecond
            ? QStringLiteral("\n\nNot compared: %1 frame(s) only this project has marked complete, and %2 only "
                             "the other has.")
                  .arg(agreement.onlyFirst)
                  .arg(agreement.onlySecond)
            : QString();
    if (!agreement.frames)
        return QStringLiteral("There is no frame that both people marked complete yet. Both need to box every "
                              "fish in the same frames and press F on each.") +
               waiting;
    if (!agreement.boxesFirst && !agreement.boxesSecond)
        return QStringLiteral("Both found no fish in the %1 frame(s) compared.").arg(agreement.frames) + waiting;
    // Rounded down: 100% has to mean that every box has a partner.
    QString text =
        QStringLiteral("Agreement: %1%\n\nCompared %2 frame(s) from %3 video(s) or sequence(s).\n"
                       "Boxes: %4 here, %5 in the other project, %6 on the same fish.\n"
                       "Different fish in those frames: %7 here, %8 in the other project.")
            .arg(int(agreement.score() * 100.0 + 1e-9))
            .arg(agreement.frames)
            .arg(agreement.media)
            .arg(agreement.boxesFirst)
            .arg(agreement.boxesSecond)
            .arg(agreement.matched)
            .arg(agreement.fishFirst)
            .arg(agreement.fishSecond);
    if (agreement.matched)
        text += QStringLiteral("\nBoxes on the same fish overlap by %1% on average.")
                    .arg(int(agreement.overlap * 100.0 + 1e-9));
    if (agreement.frames < 50)
        text += QStringLiteral("\n\nThis is a small sample. Aim for a few hundred frames from many videos "
                               "before relying on it.");
    return text + waiting;
}

}  // namespace aquatrack::application
