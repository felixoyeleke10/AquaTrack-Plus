"""Compare fish detectors on one split of a YOLO dataset, as the app uses them.

    python tools/evaluate_detectors.py --data D:/data/sfishtrack_yolo_v2/dataset.yaml --split val \
        --model "YOLO11n=runs/detect/sfishtrack_15ep/weights/best.pt@640" \
        --model "RT-DETR-L=runs/fish_detector_benchmark/rtdetr_l_converged/weights/best.pt@640"

Reports Ultralytics' mAP50 / mAP50-95 and, more to the point for the app,
precision and recall at the confidence the app detects with (0.35 by
default): a box counts as found when a prediction overlaps it with IoU >= 0.5
(greedy, most confident first). Recall is also split by fish size, since
small fish are where these detectors fail.
"""

from __future__ import annotations

import argparse
import csv
import json
from pathlib import Path

import numpy as np
import yaml

# Fish size, sqrt(box area) in original-frame pixels (1080p footage); the same
# fish falls in the same band for every model. <48 px is under 16 px once a
# 1920-wide frame is shrunk to 640.
SIZE_BANDS = [("<48px", 0, 48), ("48-96px", 48, 96), (">=96px", 96, 1e9)]
IMAGE_SUFFIXES = {".jpg", ".jpeg", ".png"}


def _labels(label_path: Path, width: int, height: int) -> np.ndarray:
    if not label_path.is_file():
        return np.zeros((0, 4))
    rows = [line.split() for line in label_path.read_text(encoding="utf-8").splitlines() if line.strip()]
    boxes = []
    for _, cx, cy, w, h in ((r[0], *map(float, r[1:5])) for r in rows):
        boxes.append([(cx - w / 2) * width, (cy - h / 2) * height,
                      (cx + w / 2) * width, (cy + h / 2) * height])
    return np.array(boxes).reshape(-1, 4)


def _iou(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    x1 = np.maximum(a[:, None, 0], b[None, :, 0])
    y1 = np.maximum(a[:, None, 1], b[None, :, 1])
    x2 = np.minimum(a[:, None, 2], b[None, :, 2])
    y2 = np.minimum(a[:, None, 3], b[None, :, 3])
    inter = np.clip(x2 - x1, 0, None) * np.clip(y2 - y1, 0, None)
    area_a = (a[:, 2] - a[:, 0]) * (a[:, 3] - a[:, 1])
    area_b = (b[:, 2] - b[:, 0]) * (b[:, 3] - b[:, 1])
    return inter / (area_a[:, None] + area_b[None, :] - inter + 1e-9)


def _operating_point(model, images: list[Path], label_dir: Path, imgsz: int, conf: float,
                     device: str | None, batch: int) -> dict:
    """Precision/recall at `conf`, and recall by fish size."""
    tp = fp = 0
    found = {name: 0 for name, _, _ in SIZE_BANDS}
    total = {name: 0 for name, _, _ in SIZE_BANDS}
    # In chunks of `batch`: given the whole list, Ultralytics preprocesses it
    # as one batch (on a 1,311-image split, a 32 GiB request).
    def results():
        for start in range(0, len(images), batch):
            chunk = [str(p) for p in images[start:start + batch]]
            yield from model.predict(chunk, imgsz=imgsz, conf=conf, verbose=False, device=device)

    for result in results():
        height, width = result.orig_shape
        truth = _labels(label_dir / (Path(result.path).stem + ".txt"), width, height)
        boxes = result.boxes.xyxy.cpu().numpy()
        order = np.argsort(-result.boxes.conf.cpu().numpy())
        matched = np.zeros(len(truth), dtype=bool)
        if len(truth) and len(boxes):
            overlap = _iou(boxes[order], truth)
            for row in overlap:
                row = np.where(matched, -1, row)
                best = int(np.argmax(row))
                if row[best] >= 0.5:
                    matched[best] = True
                    tp += 1
                else:
                    fp += 1
        else:
            fp += len(boxes)
        sizes = np.sqrt((truth[:, 2] - truth[:, 0]) * (truth[:, 3] - truth[:, 1]))
        for name, low, high in SIZE_BANDS:
            band = (sizes >= low) & (sizes < high)
            total[name] += int(band.sum())
            found[name] += int((band & matched).sum())
    fn = sum(total.values()) - tp
    result = {"precision": tp / max(1, tp + fp), "recall": tp / max(1, tp + fn)}
    for name, _, _ in SIZE_BANDS:
        result[f"recall {name}"] = found[name] / max(1, total[name])
    return result


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--data", type=Path, required=True)
    parser.add_argument("--split", default="val", choices=["val", "test"])
    parser.add_argument("--model", action="append", required=True,
                        help="NAME=weights.pt@imgsz (repeatable)")
    parser.add_argument("--conf", type=float, default=0.35)
    parser.add_argument("--device", default=None, help="e.g. 0 or cpu (default: Ultralytics' choice)")
    parser.add_argument("--batch", type=int, default=8)
    parser.add_argument("--gpu-memory-fraction", type=float, default=None,
                        help="Cap this process's share of GPU memory (e.g. 0.25 while training "
                             "runs on the same GPU): going over fails here, not in the training")
    parser.add_argument("--output", type=Path, help="CSV to write the table to")
    args = parser.parse_args()

    if args.gpu_memory_fraction:
        import torch

        if torch.cuda.is_available():
            torch.cuda.set_per_process_memory_fraction(args.gpu_memory_fraction)
    from ultralytics import RTDETR, YOLO

    config = yaml.safe_load(args.data.read_text(encoding="utf-8"))
    root = Path(config["path"])
    image_dir = root / config[args.split]
    label_dir = root / "labels" / args.split
    images = sorted(p for p in image_dir.iterdir() if p.suffix.lower() in IMAGE_SUFFIXES)
    rows = []
    for spec in args.model:
        name, rest = spec.split("=", 1)
        weights, imgsz = rest.rsplit("@", 1)
        imgsz = int(imgsz)
        model = (RTDETR if "rtdetr" in weights.lower() else YOLO)(weights)
        metrics = model.val(data=str(args.data), split=args.split, imgsz=imgsz, batch=args.batch,
                            device=args.device, verbose=False, plots=False)
        row = {"model": name, "imgsz": imgsz, "mAP50": metrics.box.map50, "mAP50-95": metrics.box.map}
        row.update(_operating_point(model, images, label_dir, imgsz, args.conf, args.device,
                                    args.batch))
        rows.append(row)
        print(json.dumps({k: round(v, 3) if isinstance(v, float) else v for k, v in row.items()}),
              flush=True)

    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        with args.output.open("w", newline="", encoding="utf-8") as handle:
            writer = csv.DictWriter(handle, fieldnames=list(rows[0]))
            writer.writeheader()
            writer.writerows(rows)


if __name__ == "__main__":
    main()
