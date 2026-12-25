"""Find a detector's best confidence threshold and store it in its model.json.

    python tools/tune_threshold.py --data D:/data/prepared/sfishtrack_yolo_v2/dataset.yaml \
        --manifest "demo_projects/Palma Bay Fish Survey/models/rtdetr_l_converged/model.json"

One pass at a low threshold, then every threshold from 0.05 to 0.80 is scored
from it: with greedy matching (most confident box first, IoU >= 0.5), the
boxes above a threshold match exactly as they would in a run at that
threshold. The threshold with the best F1 (fish found vs. false alarms) is
written as "confidence", and the app detects with it from then on.
Tune on held-out videos the model never trained on.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path

import numpy as np
import yaml
from evaluate_detectors import IMAGE_SUFFIXES, _iou, _labels


def score_detections(model, images, label_dir: Path, imgsz: int, device, batch: int):
    """(confidences, is-true-positive flags, number of labelled fish)."""
    confidences, hits, total = [], [], 0
    for start in range(0, len(images), batch):
        chunk = [str(p) for p in images[start:start + batch]]
        for result in model.predict(chunk, imgsz=imgsz, conf=0.05, verbose=False, device=device):
            height, width = result.orig_shape
            truth = _labels(label_dir / (Path(result.path).stem + ".txt"), width, height)
            total += len(truth)
            conf = result.boxes.conf.cpu().numpy()
            order = np.argsort(-conf)
            boxes = result.boxes.xyxy.cpu().numpy()[order]
            matched = np.zeros(len(truth), dtype=bool)
            overlap = _iou(boxes, truth) if len(truth) and len(boxes) else None
            for i, score in enumerate(conf[order]):
                hit = False
                if overlap is not None:
                    row = np.where(matched, -1, overlap[i])
                    best = int(np.argmax(row))
                    if row[best] >= 0.5:
                        matched[best] = hit = True
                confidences.append(float(score))
                hits.append(hit)
    return np.array(confidences), np.array(hits, dtype=bool), total


def sweep(confidences: np.ndarray, hits: np.ndarray, total: int) -> list[dict]:
    rows = []
    for threshold in np.round(np.arange(0.05, 0.801, 0.01), 2):
        keep = confidences >= threshold
        tp = int(hits[keep].sum())
        fp = int(keep.sum()) - tp
        precision = tp / max(1, tp + fp)
        recall = tp / max(1, total)
        f1 = 2 * precision * recall / max(1e-9, precision + recall)
        rows.append({"threshold": float(threshold), "precision": precision, "recall": recall, "f1": f1})
    return rows


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--data", type=Path, required=True, help="dataset.yaml of held-out footage")
    parser.add_argument("--split", default="val")
    parser.add_argument("--manifest", type=Path, required=True, help="model.json to tune (and update)")
    parser.add_argument("--weights", type=Path, help="default: the manifest's artifact")
    parser.add_argument("--stride", type=int, default=1, help="use every Nth image")
    parser.add_argument("--device", default=None)
    parser.add_argument("--batch", type=int, default=4)
    parser.add_argument("--dry-run", action="store_true", help="report only; leave model.json")
    args = parser.parse_args()

    manifest = json.loads(args.manifest.read_text(encoding="utf-8"))
    weights = args.weights or args.manifest.parent / manifest["artifact"]
    imgsz = int(manifest.get("input", [640])[0])
    config = yaml.safe_load(args.data.read_text(encoding="utf-8"))
    root = Path(config["path"])
    images = sorted(p for p in (root / config[args.split]).iterdir()
                    if p.suffix.lower() in IMAGE_SUFFIXES)[::args.stride]

    from ultralytics import RTDETR, YOLO

    model = (RTDETR if "detr" in manifest.get("name", "").lower() or "rtdetr" in str(weights).lower()
             else YOLO)(str(weights))
    confidences, hits, total = score_detections(model, images, root / "labels" / args.split,
                                                imgsz, args.device, args.batch)
    rows = sweep(confidences, hits, total)
    best = max(rows, key=lambda row: row["f1"])
    at_default = next(row for row in rows if row["threshold"] == 0.35)
    print(json.dumps({"model": manifest.get("id"), "images": len(images), "fish": total,
                      "best": {k: round(v, 3) for k, v in best.items()},
                      "at_0.35": {k: round(v, 3) for k, v in at_default.items()}}), flush=True)
    if not args.dry_run:
        manifest["confidence"] = best["threshold"]
        manifest.setdefault("metrics", {}).update({
            "tuned_precision": round(best["precision"], 4), "tuned_recall": round(best["recall"], 4),
            "tuned_f1": round(best["f1"], 4)})
        args.manifest.write_text(json.dumps(manifest, indent=4) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
