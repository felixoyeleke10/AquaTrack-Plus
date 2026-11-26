"""Mix prepared single-class "fish" YOLO datasets into one training set.

    python tools/build_mixed_dataset.py --output D:/data/prepared/mixed_v1 \
        --source sfishtrack=D:/data/prepared/sfishtrack_yolo_v2:1:1 \
        --source ozfish=D:/data/prepared/ozfish_yolo:1:2 \
        --source brackish=D:/data/prepared/brackishmot_fish:4:1

Each --source is NAME=DIR:STRIDE:REPEAT - keep every STRIDE-th image (video
frames next to each other are near-duplicates) and list it REPEAT times (a
small but varied source is not drowned out by a big one). Nothing is copied:
the output holds image lists (train/val/test.txt) and a dataset.yaml;
Ultralytics finds each image's labels in the sibling labels/ folder.
Validation and test lists use the stride but never repeat.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path

import yaml

IMAGE_SUFFIXES = {".jpg", ".jpeg", ".png"}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--source", action="append", required=True, help="NAME=DIR:STRIDE:REPEAT")
    args = parser.parse_args()

    args.output.mkdir(parents=True, exist_ok=True)
    counts: dict[str, dict[str, int]] = {}
    lists: dict[str, list[str]] = {"train": [], "val": [], "test": []}
    for spec in args.source:
        name, rest = spec.split("=", 1)
        folder, stride, repeat = rest.rsplit(":", 2)
        stride, repeat = int(stride), int(repeat)
        counts[name] = {}
        for split in lists:
            images = sorted(p for p in (Path(folder) / "images" / split).glob("*")
                            if p.suffix.lower() in IMAGE_SUFFIXES)[::stride]
            times = repeat if split == "train" else 1
            lists[split] += [p.resolve().as_posix() for p in images] * times
            counts[name][split] = len(images) * times
    for split, paths in lists.items():
        (args.output / f"{split}.txt").write_text("\n".join(paths) + "\n", encoding="utf-8")
    (args.output / "dataset.yaml").write_text(yaml.safe_dump(
        {"path": args.output.resolve().as_posix(), "train": "train.txt", "val": "val.txt",
         "test": "test.txt", "names": {0: "fish"}}, sort_keys=False), encoding="utf-8")
    (args.output / "manifest.json").write_text(
        json.dumps({"sources": args.source, "images": counts}, indent=2), encoding="utf-8")
    print(json.dumps(counts, indent=2))


if __name__ == "__main__":
    main()
