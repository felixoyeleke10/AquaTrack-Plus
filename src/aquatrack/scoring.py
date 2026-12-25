"""Scoring a fish detector against hand-checked boxes, as the app uses it.

A box counts as found when a prediction overlaps it with IoU >= 0.5, matched
greedily with the most confident prediction first.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path

import numpy as np

IMAGE_SUFFIXES = {".jpg", ".jpeg", ".png"}


def labels(label_path: Path, width: int, height: int) -> np.ndarray:
    """The boxes of a YOLO label file as x1, y1, x2, y2 in pixels."""
    if not label_path.is_file():
        return np.zeros((0, 4))
    rows = [line.split() for line in label_path.read_text(encoding="utf-8").splitlines()
            if line.strip()]
    boxes = []
    for _, cx, cy, w, h in ((r[0], *map(float, r[1:5])) for r in rows):
        boxes.append([(cx - w / 2) * width, (cy - h / 2) * height,
                      (cx + w / 2) * width, (cy + h / 2) * height])
    return np.array(boxes).reshape(-1, 4)


def iou(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    x1 = np.maximum(a[:, None, 0], b[None, :, 0])
    y1 = np.maximum(a[:, None, 1], b[None, :, 1])
    x2 = np.minimum(a[:, None, 2], b[None, :, 2])
    y2 = np.minimum(a[:, None, 3], b[None, :, 3])
    inter = np.clip(x2 - x1, 0, None) * np.clip(y2 - y1, 0, None)
    area_a = (a[:, 2] - a[:, 0]) * (a[:, 3] - a[:, 1])
    area_b = (b[:, 2] - b[:, 0]) * (b[:, 3] - b[:, 1])
    return inter / (area_a[:, None] + area_b[None, :] - inter + 1e-9)


@dataclass(slots=True)
class FrameScore:
    """One frame's predictions, most confident first, and its labelled fish."""

    confidences: np.ndarray
    hits: np.ndarray  # was each prediction a real fish?
    fish: int

    def at(self, threshold: float) -> tuple[int, int, int]:
        """(fish found, false alarms, fish) with predictions above `threshold`."""
        keep = self.confidences >= threshold
        found = int(self.hits[keep].sum())
        return found, int(keep.sum()) - found, self.fish


def match(boxes: np.ndarray, confidences: np.ndarray, truth: np.ndarray) -> FrameScore:
    """With greedy matching, the boxes above any threshold match exactly as
    they would in a run at that threshold, so one pass scores them all."""
    order = np.argsort(-confidences, kind="stable")
    hits = np.zeros(len(order), dtype=bool)
    if len(truth) and len(order):
        overlap = iou(boxes[order], truth)
        matched = np.zeros(len(truth), dtype=bool)
        for index, row in enumerate(overlap):
            row = np.where(matched, -1, row)
            best = int(np.argmax(row))
            if row[best] >= 0.5:
                matched[best] = hits[index] = True
    return FrameScore(confidences[order], hits, len(truth))


def rates(found: int, false_alarms: int, fish: int) -> dict[str, float]:
    precision = found / max(1, found + false_alarms)
    recall = found / max(1, fish)
    return {"precision": precision, "recall": recall,
            "f1": 2 * precision * recall / max(1e-9, precision + recall)}


def best_threshold(frames: list[FrameScore]) -> dict[str, float]:
    """The threshold with the best F1, and the scores there."""
    rows = []
    for threshold in np.round(np.arange(0.05, 0.801, 0.01), 2):
        counts = np.sum([frame.at(threshold) for frame in frames], axis=0)
        rows.append({"threshold": float(threshold), **rates(*(int(c) for c in counts))})
    return max(rows, key=lambda row: row["f1"])


def improvement(current: list[FrameScore], new: list[FrameScore], groups: list[str],
                thresholds: tuple[float, float], draws: int = 2000,
                seed: int = 42) -> tuple[float, float]:
    """The 90 % range of (new F1 - current F1) over resampled footage.

    Both models are scored on the same resampled frames. Whole videos are
    drawn when there are enough of them, since frames of one video are alike
    and would make the difference look surer than it is; else single frames.
    """
    a = np.array([frame.at(thresholds[0]) for frame in current], dtype=float)
    b = np.array([frame.at(thresholds[1]) for frame in new], dtype=float)
    names = sorted(set(groups))
    if len(names) >= 5:
        member = np.array([[group == name for group in groups] for name in names], dtype=float)
        a, b = member @ a, member @ b
    rng = np.random.default_rng(seed)
    differences = np.empty(draws)
    for draw in range(draws):
        picked = rng.integers(0, len(a), len(a))
        differences[draw] = rates(*b[picked].sum(axis=0))["f1"] - rates(*a[picked].sum(axis=0))["f1"]
    low, high = np.percentile(differences, [5, 95])
    return float(low), float(high)
