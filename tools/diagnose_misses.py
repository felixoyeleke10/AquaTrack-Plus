"""Why does a detector miss fish? Sort every missed labelled fish by cause.

    python tools/diagnose_misses.py --data D:/data/prepared/sfishtrack_yolo_v2/dataset.yaml \
        --model "RT-DETR-L=runs/.../best.pt@640" --conf 0.35 --output runs/diagnosis/rtdetr

Each labelled fish the model does not find (IoU >= 0.5 at the model's
threshold) gets one primary cause, the first that applies in the order of
what would recover it:

  below_threshold  the model boxed it, but scored it under the threshold
  poor_box         a box overlaps it, but loosely (IoU 0.1-0.5)
  at_edge          the fish is cut off by the frame edge
  tiny             under 48 px across (sqrt of box area, source pixels)
  crowded          it overlaps another labelled fish (IoU > 0.2)
  low_contrast     barely differs from its surroundings
  blurred          little detail inside the box
  unexplained      none of the above: the model does not see it

Every applicable flag is counted too, since a tiny fish can also be blurred.
False alarms are split into duplicates (on a fish already found) and
background. A sample of crops per cause is saved for looking at.

Labels can be incomplete (SFISHTRACK leaves some fish in schools unboxed):
"false alarms" then include real fish, so read precision with care.
"""

from __future__ import annotations

import argparse
import json
from collections import Counter, defaultdict
from pathlib import Path

import cv2
import numpy as np
import yaml
from evaluate_detectors import IMAGE_SUFFIXES, _iou, _labels

CAUSES = ["below_threshold", "poor_box", "at_edge", "tiny", "crowded", "low_contrast", "blurred",
          "unexplained"]
TINY_PX = 48.0
CROWD_IOU = 0.2
CONTRAST_MIN = 12.0  # mean colour distance (Lab) between fish and its surroundings
EDGE_PX = 2.0


def _contrast(lab: np.ndarray, box: np.ndarray) -> float:
    """Mean Lab colour distance between a box and the ring around it."""
    h, w = lab.shape[:2]
    x1, y1, x2, y2 = (round(float(v)) for v in box)
    x1, y1, x2, y2 = max(0, x1), max(0, y1), min(w, x2), min(h, y2)
    if x2 - x1 < 2 or y2 - y1 < 2:
        return 0.0
    pad = max(4, int(0.5 * max(x2 - x1, y2 - y1)))
    X1, Y1, X2, Y2 = max(0, x1 - pad), max(0, y1 - pad), min(w, x2 + pad), min(h, y2 + pad)
    outer = lab[Y1:Y2, X1:X2].reshape(-1, 3).astype(np.float32)
    inner = lab[y1:y2, x1:x2].reshape(-1, 3).astype(np.float32)
    ring_sum = outer.sum(0) - inner.sum(0)
    ring_n = len(outer) - len(inner)
    if ring_n <= 0:
        return 0.0
    return float(np.linalg.norm(inner.mean(0) - ring_sum / ring_n))


def _sharpness(gray: np.ndarray, box: np.ndarray) -> float:
    h, w = gray.shape
    x1, y1, x2, y2 = (round(float(v)) for v in box)
    patch = gray[max(0, y1):min(h, y2), max(0, x1):min(w, x2)]
    if patch.size < 16:
        return 0.0
    return float(cv2.Laplacian(patch, cv2.CV_64F).var())


def diagnose(model, images: list[Path], label_dir: Path, imgsz: int, conf: float, device, batch: int,
             crops_dir: Path | None, crops_per_cause: int) -> dict:
    primary = Counter()
    flags = Counter()
    false_alarms = Counter()
    found = total = 0
    samples: dict[str, int] = defaultdict(int)
    sharpness_all: list[float] = []
    # (flags, box, image path, sharpness, small crop): blur is judged against
    # the set's own median, known only at the end; crops, not frames, are kept.
    misses: list[tuple[dict, np.ndarray, Path, float, np.ndarray]] = []
    every_fish: list[tuple[dict, float, bool]] = []  # (properties, sharpness, found)

    for start in range(0, len(images), batch):
        chunk = [str(p) for p in images[start:start + batch]]
        for result in model.predict(chunk, imgsz=imgsz, conf=0.05, verbose=False, device=device):
            image = result.orig_img
            height, width = result.orig_shape
            truth = _labels(label_dir / (Path(result.path).stem + ".txt"), width, height)
            boxes = result.boxes.xyxy.cpu().numpy()
            scores = result.boxes.conf.cpu().numpy()
            order = np.argsort(-scores)
            boxes, scores = boxes[order], scores[order]
            kept = scores >= conf
            total += len(truth)

            # Greedy matching at the threshold, as the app would see it.
            matched = np.zeros(len(truth), dtype=bool)
            if len(truth) and kept.any():
                for row in _iou(boxes[kept], truth):
                    free = np.where(matched, -1.0, row)
                    best = int(np.argmax(free))
                    if free[best] >= 0.5:
                        matched[best] = True
                    else:
                        # A false alarm: a second box on a fish already found,
                        # or a box on no labelled fish at all.
                        false_alarms["duplicate" if row.max() >= 0.5 else "background"] += 1
            elif kept.any():
                false_alarms["background"] += int(kept.sum())
            found += int(matched.sum())
            if not len(truth):
                continue

            lab = cv2.cvtColor(image, cv2.COLOR_BGR2LAB)
            gray = cv2.cvtColor(image, cv2.COLOR_BGR2GRAY)
            all_iou = _iou(boxes, truth) if len(boxes) else np.zeros((0, len(truth)))
            kept_iou = all_iou[kept] if len(boxes) else all_iou
            truth_iou = _iou(truth, truth)
            np.fill_diagonal(truth_iou, 0.0)
            for index, box in enumerate(truth):
                sharp = _sharpness(gray, box)
                sharpness_all.append(sharp)
                size = float(np.sqrt(max(0.0, (box[2] - box[0]) * (box[3] - box[1]))))
                # What the fish is like, for found and missed fish alike: a
                # property explains misses only if missed fish have it more.
                properties = {
                    "at_edge": bool(box[0] <= EDGE_PX or box[1] <= EDGE_PX or box[2] >= width - EDGE_PX
                                    or box[3] >= height - EDGE_PX),
                    "tiny": size < TINY_PX,
                    "crowded": bool(truth_iou[index].max(initial=0.0) > CROWD_IOU),
                    "low_contrast": _contrast(lab, box) < CONTRAST_MIN,
                }
                every_fish.append((properties, sharp, bool(matched[index])))
                if matched[index]:
                    continue
                fish_flags = {
                    "below_threshold": bool(len(boxes) and (all_iou[~kept, index] >= 0.5).any())
                    if (~kept).any() else False,
                    "poor_box": bool(len(kept_iou) and ((kept_iou[:, index] >= 0.1) &
                                                        (kept_iou[:, index] < 0.5)).any()),
                    **properties,
                }
                # The fish with some surroundings, its label box in red.
                x1, y1, x2, y2 = (round(float(v)) for v in box)
                pad = max(12, int(0.6 * max(x2 - x1, y2 - y1)))
                left, top = max(0, x1 - pad), max(0, y1 - pad)
                crop = image[top:min(height, y2 + pad), left:min(width, x2 + pad)].copy()
                cv2.rectangle(crop, (x1 - left, y1 - top), (x2 - left, y2 - top), (0, 0, 255), 1)
                misses.append((fish_flags, box, Path(result.path), sharp, crop))

    # Blur is relative: a box much softer than the typical fish in this set.
    blur_cut = 0.25 * float(np.median(sharpness_all)) if sharpness_all else 0.0
    for fish_flags, box, path, sharp, crop in misses:
        fish_flags["blurred"] = sharp < blur_cut
        cause = next((c for c in CAUSES[:-1] if fish_flags.get(c)), "unexplained")
        primary[cause] += 1
        for name, on in fish_flags.items():
            flags[name] += int(on)
        if crops_dir and samples[cause] < crops_per_cause:
            (crops_dir / cause).mkdir(parents=True, exist_ok=True)
            cv2.imwrite(str(crops_dir / cause / f"{path.stem}_{int(box[0])}_{int(box[1])}.jpg"), crop)
            samples[cause] += 1

    # Recall with and without each property: the honest test of a cause.
    by_property = {}
    for name in ("at_edge", "tiny", "crowded", "low_contrast", "blurred"):
        with_it = [hit for properties, sharp, hit in every_fish
                   if (sharp < blur_cut if name == "blurred" else properties[name])]
        without = [hit for properties, sharp, hit in every_fish
                   if not (sharp < blur_cut if name == "blurred" else properties[name])]
        by_property[name] = {
            "share_of_fish": round(len(with_it) / max(1, len(every_fish)), 3),
            "recall_with": round(sum(with_it) / max(1, len(with_it)), 3),
            "recall_without": round(sum(without) / max(1, len(without)), 3),
        }

    missed = total - found
    return {
        "fish": total, "found": found, "missed": missed,
        "recall": found / max(1, total),
        "primary_cause": {c: primary[c] for c in CAUSES},
        "primary_share": {c: round(primary[c] / max(1, missed), 3) for c in CAUSES},
        "flag_share": {c: round(flags[c] / max(1, missed), 3) for c in CAUSES[:-1]},
        "recall_by_property": by_property,
        "false_alarms": dict(false_alarms),
    }


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--data", type=Path, required=True)
    parser.add_argument("--split", default="val")
    parser.add_argument("--model", required=True, help="NAME=weights.pt@imgsz")
    parser.add_argument("--conf", type=float, default=0.35, help="the threshold the app uses")
    parser.add_argument("--stride", type=int, default=1, help="use every Nth image")
    parser.add_argument("--device", default=None)
    parser.add_argument("--batch", type=int, default=4)
    parser.add_argument("--output", type=Path, required=True, help="folder for report.json and crops/")
    parser.add_argument("--crops-per-cause", type=int, default=24)
    args = parser.parse_args()

    from ultralytics import RTDETR, YOLO

    name, rest = args.model.split("=", 1)
    weights, imgsz = rest.rsplit("@", 1)
    model = (RTDETR if "rtdetr" in weights.lower() else YOLO)(weights)
    config = yaml.safe_load(args.data.read_text(encoding="utf-8"))
    root = Path(config["path"])
    images = sorted(p for p in (root / config[args.split]).iterdir()
                    if p.suffix.lower() in IMAGE_SUFFIXES)[::args.stride]
    args.output.mkdir(parents=True, exist_ok=True)
    report = diagnose(model, images, root / "labels" / args.split, int(imgsz), args.conf, args.device,
                      args.batch, args.output / "crops", args.crops_per_cause)
    report.update({"model": name, "threshold": args.conf, "images": len(images),
                   "dataset": str(args.data), "split": args.split})
    (args.output / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report), flush=True)


if __name__ == "__main__":
    main()
