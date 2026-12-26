"""Turning a tracker's output into one track per fish.

A detector boxes some fish twice, and a tracker gives a fish a new ID each
time it loses it, so the raw number of tracks is several times the number of
fish. Three steps bring it down, each on the geometry alone:

- ``distinct_boxes`` drops the weaker of two boxes on one fish, before tracking;
- ``rejoin_tracks`` joins a track that ends to one that starts shortly after,
  where the first was heading;
- ``drop_brief_tracks`` removes tracks too short to be a fish worth counting.

Rows are [frame, track, class index, confidence, x1, y1, x2, y2].
Measured with tools/evaluate_tracking.py.
"""

from __future__ import annotations

from collections import defaultdict
from collections.abc import Mapping

import numpy as np

# Two boxes overlapping more than this are one fish.
SAME_BOX_IOU = 0.6
# So is a weaker box with more than this share of it inside a surer one.
INSIDE_SHARE = 0.85

# How far from where it was expected a fish may reappear, in fish lengths
# (the square root of its box's area), and how much its size may change.
REJOIN_REACH = 1.0
REJOIN_SIZE_RATIO = 1.8
# The boxes at each end of a track that tell where it was heading, and the
# most frames that heading is trusted for: fish turn.
_END_BOXES = 10
_HEADING_FRAMES = 15
_NEVER = 1e6

Rows = list[list[float]]


def distinct_boxes(boxes: np.ndarray, confidences: np.ndarray) -> np.ndarray:
    """Which boxes (x1, y1, x2, y2) of one frame to keep, as a mask."""
    count = len(boxes)
    keep = np.ones(count, dtype=bool)
    if count < 2:
        return keep
    order = np.argsort(-confidences, kind="stable")
    b = boxes[order].astype(float)
    width = np.minimum(b[:, None, 2], b[None, :, 2]) - np.maximum(b[:, None, 0], b[None, :, 0])
    height = np.minimum(b[:, None, 3], b[None, :, 3]) - np.maximum(b[:, None, 1], b[None, :, 1])
    shared = np.clip(width, 0, None) * np.clip(height, 0, None)
    area = np.maximum((b[:, 2] - b[:, 0]) * (b[:, 3] - b[:, 1]), 1e-9)
    same = shared / (area[:, None] + area[None, :] - shared) > SAME_BOX_IOU
    same |= shared / area[None, :] > INSIDE_SHARE  # column j inside row i
    alive = np.ones(count, dtype=bool)
    for i in range(count):
        if alive[i]:
            alive[i + 1:] &= ~same[i, i + 1:]
    keep[order] = alive
    return keep


def _paths(rows: Rows) -> dict[int, np.ndarray]:
    paths: dict[int, list[list[float]]] = defaultdict(list)
    for row in rows:
        paths[int(row[1])].append(row)
    return {track: np.array(sorted(path, key=lambda row: row[0]), dtype=float)
            for track, path in paths.items()}


def _heading(frames: np.ndarray, points: np.ndarray) -> np.ndarray:
    if len(points) < 5:
        return np.zeros(2)
    return (points[-1] - points[0]) / max(1.0, frames[-1] - frames[0])


def rejoin_tracks(rows: Rows, max_gap: int, camera: Mapping[int, np.ndarray] | None = None) -> int:
    """Give a fish that was lost for up to `max_gap` frames its first ID back.

    `camera` maps a frame to the 3x3 matrix taking a point of the first frame
    to where it is on that one, so that a pan does not look like swimming.
    Changes the track numbers in place and returns how many tracks were joined.
    """
    from scipy.optimize import linear_sum_assignment

    if max_gap < 1:
        return 0
    paths = _paths(rows)
    ids = list(paths)
    if len(ids) < 2:
        return 0

    def steady(path: np.ndarray) -> np.ndarray:
        centres = np.column_stack([(path[:, 4] + path[:, 6]) / 2, (path[:, 5] + path[:, 7]) / 2])
        if camera is None:
            return centres
        moved = []
        for frame, centre in zip(path[:, 0], centres, strict=True):
            matrix = camera.get(int(frame))
            moved.append(centre if matrix is None
                         else np.linalg.solve(matrix, np.append(centre, 1.0))[:2])
        return np.array(moved)

    ends = []
    for path in paths.values():
        head, tail = path[:_END_BOXES], path[-_END_BOXES:]
        start, stop = steady(head), steady(tail)
        size = np.sqrt((path[:, 6] - path[:, 4]) * (path[:, 7] - path[:, 5]))
        ends.append((head[0, 0], tail[-1, 0], start[0], stop[-1], _heading(head[:, 0], start),
                     _heading(tail[:, 0], stop), max(1.0, float(np.median(size[:5]))),
                     max(1.0, float(np.median(size[-5:])))))
    first = np.array([end[0] for end in ends])
    last = np.array([end[1] for end in ends])

    cost = np.full((len(ids), len(ids)), _NEVER)
    for i, before in enumerate(ends):
        gaps = first - last[i]
        for j in np.flatnonzero((gaps > 0) & (gaps <= max_gap)):
            after = ends[j]
            length = max(before[7], after[6])
            if length / min(before[7], after[6]) > REJOIN_SIZE_RATIO:
                continue
            gap = float(gaps[j])
            ahead = min(gap, _HEADING_FRAMES)
            off = min(np.linalg.norm(before[3] + before[5] * ahead - after[2]),
                      np.linalg.norm(before[3] - after[2]),
                      np.linalg.norm(after[2] - after[4] * ahead - before[3])) / length
            if off <= REJOIN_REACH * (1.0 + min(gap, 30.0) / 15.0):
                cost[i, j] = off + 0.01 * gap
    earlier: dict[int, int] = {}
    for i, j in zip(*linear_sum_assignment(cost), strict=True):
        if cost[i, j] < _NEVER:
            earlier[int(j)] = int(i)
    if not earlier:
        return 0

    renamed: dict[int, int] = {}
    for index, track in enumerate(ids):
        while index in earlier:  # always an earlier track, so this ends
            index = earlier[index]
        renamed[track] = ids[index]
    for row in rows:
        row[1] = renamed[int(row[1])]
    return len(earlier)


def drop_brief_tracks(rows: Rows, min_frames: int) -> int:
    """Remove tracks with fewer than `min_frames` boxes, in place."""
    if min_frames < 2:
        return 0
    boxes: dict[int, int] = defaultdict(int)
    for row in rows:
        boxes[int(row[1])] += 1
    brief = {track for track, count in boxes.items() if count < min_frames}
    rows[:] = [row for row in rows if int(row[1]) not in brief]
    return len(brief)
