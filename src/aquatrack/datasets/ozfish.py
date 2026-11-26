"""OzFish (AIMS) labelled frames -> single-class YOLO dataset.

The labelled part of OzFish (`labelled-zip.zip` on the Pawsey portal, CC BY
3.0 AU) has SageMaker Ground Truth manifests - one JSON object per line:

    {"source-ref": "E000501_R.MP4.31568.png",
     "batch01": {"annotations": [{"class_id": 0, "left": .., "top": ..,
                                  "width": .., "height": ..}, ...],
                 "image_size": [{"width": 1920, "height": 1080, ...}]}, ...}

and the frames under labelled/frames/batchNN/, named after the source-ref with
a portal suffix ("E000501_R.MP4.31568.png-1-1.png"). Every box is "fish".

Frames are grouped by deployment (the recording id without its stereo _L/_R
side), so both cameras of one drop - the same fish from two angles - always
land in the same split.
"""

from __future__ import annotations

import json
import random
import re
from collections import defaultdict
from pathlib import Path

import yaml

from aquatrack.datasets.sfishtrack import _publish_image


def _deployment(source_ref: str) -> str:
    recording = source_ref.split(".", 1)[0]          # "E000501_R"
    return re.sub(r"_[LR]$", "", recording)          # "E000501"


def read_manifests(root: Path) -> list[dict]:
    """Every labelled frame: {"ref", "deployment", "width", "height", "boxes"}
    with boxes as (left, top, width, height) in pixels."""
    frames: list[dict] = []
    for manifest in sorted((root / "labelled" / "manifests").iterdir()):
        for line in manifest.read_text(encoding="utf-8").splitlines():
            if not line.strip():
                continue
            record = json.loads(line)
            ref = record["source-ref"].rsplit("/", 1)[-1]
            job = next(value for key, value in record.items()
                       if isinstance(value, dict) and "annotations" in value)
            size = job["image_size"][0]
            frames.append({
                "ref": ref, "deployment": _deployment(ref),
                "width": int(size["width"]), "height": int(size["height"]),
                "boxes": [(a["left"], a["top"], a["width"], a["height"]) for a in job["annotations"]],
            })
    return frames


def _frame_files(root: Path) -> dict[str, Path]:
    """source-ref -> the frame file, whatever suffix the portal added."""
    files: dict[str, Path] = {}
    for path in (root / "labelled" / "frames").rglob("*.png"):
        ref = path.name.split(".png", 1)[0] + ".png"
        files.setdefault(ref, path)
    return files


def prepare_dataset(source: str | Path, output: str | Path, validation_fraction: float = 0.15,
                    test_fraction: float = 0.15, seed: int = 42, method: str = "hardlink") -> dict:
    source, output = Path(source).resolve(), Path(output).resolve()
    if output.exists() and any(output.iterdir()):
        raise ValueError(f"Output directory must be empty: {output}")
    frames = read_manifests(source)
    files = _frame_files(source)

    deployments = sorted({frame["deployment"] for frame in frames})
    random.Random(seed).shuffle(deployments)
    n_val = max(1, round(len(deployments) * validation_fraction))
    n_test = max(1, round(len(deployments) * test_fraction))
    split_of = {d: "val" for d in deployments[:n_val]}
    split_of.update({d: "test" for d in deployments[n_val:n_val + n_test]})

    stats: dict[str, dict] = defaultdict(lambda: {"images": 0, "annotations": 0, "skipped_boxes": 0,
                                                  "missing_frames": 0, "deployments": set()})
    seen: set[str] = set()
    for frame in frames:
        split = split_of.get(frame["deployment"], "train")
        entry = stats[split]
        image = files.get(frame["ref"])
        if image is None:
            entry["missing_frames"] += 1
            continue
        if frame["ref"] in seen:  # a frame in two manifests: keep the first
            continue
        seen.add(frame["ref"])
        width, height = frame["width"], frame["height"]
        rows = []
        for left, top, w, h in frame["boxes"]:
            x1, y1 = max(0.0, left), max(0.0, top)
            x2, y2 = min(float(width), left + w), min(float(height), top + h)
            if x2 - x1 < 1 or y2 - y1 < 1:
                entry["skipped_boxes"] += 1
                continue
            rows.append(f"0 {(x1 + x2) / 2 / width:.8f} {(y1 + y2) / 2 / height:.8f} "
                        f"{(x2 - x1) / width:.8f} {(y2 - y1) / height:.8f}")
        stem = "ozfish_" + frame["ref"].rsplit(".png", 1)[0].replace(".", "_")
        _publish_image(image, output / "images" / split / f"{stem}.png", method)
        label = output / "labels" / split / f"{stem}.txt"
        label.parent.mkdir(parents=True, exist_ok=True)
        label.write_text("\n".join(rows) + ("\n" if rows else ""), encoding="utf-8")
        entry["images"] += 1
        entry["annotations"] += len(rows)
        entry["deployments"].add(frame["deployment"])

    for split in ("train", "val", "test"):
        (output / "images" / split).mkdir(parents=True, exist_ok=True)
    report = {"source": str(source), "output": str(output), "seed": seed,
              "license": "CC BY 3.0 AU - cite AIMS/UWA/Curtin (2019), doi:10.25845/5e28f062c5097",
              "class_names": {0: "fish"}, "splits": {}}
    for split in ("train", "val", "test"):
        entry = dict(stats[split])
        entry["deployments"] = sorted(entry["deployments"])
        report["splits"][split] = entry
    (output / "dataset.yaml").write_text(yaml.safe_dump(
        {"path": output.as_posix(), "train": "images/train", "val": "images/val",
         "test": "images/test", "names": {0: "fish"}}, sort_keys=False), encoding="utf-8")
    (output / "manifest.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    return report
