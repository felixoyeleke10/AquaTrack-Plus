"""Compare fish counts and tracks with hand-labelled ones.

    python tools/evaluate_tracking.py --pair results.json=ground_truth.txt [--pair ...]

Each results file is what ``python -m aquatrack.analyze`` wrote for one video;
each ground truth is a MOTChallenge file for the same frames (made with
tools/sfishtrack_to_mot.py, or exported from the app). Boxes match at an
overlap (IoU) of 0.5.

- tracks / fish: how many the app would report, and how many were labelled;
- error/video: how far off the count is in a video, on average. Totals alone
  flatter: a missed fish and an invented one cancel out;
- found: labelled fish followed for at least a fifth of their time;
- ghosts: tracks on no labelled fish at all (some are fish the labels miss);
- IDF1: how much of the time the right fish has the right ID, 0 to 1.
"""

from __future__ import annotations

import argparse
import json
from collections import defaultdict
from pathlib import Path

import numpy as np
from scipy.optimize import linear_sum_assignment

from aquatrack.scoring import iou


def read_truth(path: Path) -> dict[int, np.ndarray]:
    frames = defaultdict(list)
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.strip():
            frame, track, x, y, w, h = map(float, line.split(",")[:6])
            frames[int(frame)].append((track, x, y, x + w, y + h))
    return {frame: np.array(boxes) for frame, boxes in frames.items()}


def read_results(path: Path) -> dict[int, np.ndarray]:
    frames = defaultdict(list)
    for frame, track, _, _, x1, y1, x2, y2 in json.loads(path.read_text(encoding="utf-8"))["observations"]:
        frames[int(frame)].append((track, x1, y1, x2, y2))
    return {frame: np.array(boxes) for frame, boxes in frames.items()}


def score(results: dict[int, np.ndarray], truth: dict[int, np.ndarray]) -> dict[str, float]:
    last = max(truth)  # labels may stop a little before the video does
    results = {frame: boxes for frame, boxes in results.items() if frame <= last}
    fish = {int(track): i for i, track in enumerate(sorted({t for b in truth.values() for t in b[:, 0]}))}
    tracks = {int(track): i for i, track in enumerate(sorted({t for b in results.values() for t in b[:, 0]}))}
    together = np.zeros((len(fish), len(tracks)))
    life = np.zeros(len(fish))
    matched = 0
    for frame, labelled in truth.items():
        for track in labelled[:, 0]:
            life[fish[int(track)]] += 1
        if frame not in results:
            continue
        found = results[frame]
        same = iou(labelled[:, 1:], found[:, 1:]) >= 0.5
        for i, j in zip(*np.nonzero(same), strict=True):
            together[fish[int(labelled[i, 0])], tracks[int(found[j, 0])]] += 1
        rows, columns = linear_sum_assignment(-same.astype(float))
        matched += int(same[rows, columns].sum())
    rows, columns = linear_sum_assignment(-together)
    return {"fish": len(fish), "tracks": len(tracks), "labelled": life.sum(), "matched": matched,
            "boxes": sum(map(len, results.values())), "identified": together[rows, columns].sum(),
            "found": int((together.sum(axis=1) >= 0.2 * life).sum()) if tracks else 0,
            "ghosts": int((together.sum(axis=0) == 0).sum())}


def summary(scores: list[dict[str, float]]) -> dict[str, float]:
    total = {key: sum(score[key] for score in scores) for key in scores[0]}
    return {"fish": total["fish"], "tracks": total["tracks"], "found": total["found"],
            "ghosts": total["ghosts"],
            "error/video": round(float(np.mean([abs(s["tracks"] - s["fish"]) for s in scores])), 1),
            "precision": round(total["matched"] / max(1, total["boxes"]), 3),
            "recall": round(total["matched"] / max(1, total["labelled"]), 3),
            "IDF1": round(2 * total["identified"] / max(1, total["boxes"] + total["labelled"]), 3)}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--pair", action="append", required=True, metavar="RESULTS=TRUTH")
    args = parser.parse_args()
    scores = []
    for pair in args.pair:
        results, truth = pair.split("=", 1)
        scores.append(score(read_results(Path(results)), read_truth(Path(truth))))
        print(json.dumps({"video": Path(results).stem, **summary(scores[-1:])}))
    print(json.dumps({"video": f"all {len(scores)}", **summary(scores)}))


if __name__ == "__main__":
    main()
