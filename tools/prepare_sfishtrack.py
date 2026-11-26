"""Convert SFISHTRACK into a YOLO detection dataset.

    python tools/prepare_sfishtrack.py --source D:/data/SFISHTRACK/SFISHTRACK \
        --output D:/data/sfishtrack_yolo_v2 --test-fraction 0.1 --frame-stride 3

Every box is kept by default (see aquatrack.datasets.sfishtrack for why the
old fill-ratio filter hurt), and whole videos are held out for validation
and, with --test-fraction, a final test score.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path

from aquatrack.datasets.sfishtrack import prepare_dataset


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--source", type=Path, required=True, help="SFISHTRACK root (has Annotations/)")
    parser.add_argument("--output", type=Path, required=True, help="Empty output directory")
    parser.add_argument("--validation-fraction", type=float, default=0.2)
    parser.add_argument("--test-fraction", type=float, default=0.1)
    parser.add_argument("--frame-stride", type=int, default=3, help="Keep every Nth frame")
    parser.add_argument("--min-fill-ratio", type=float, default=0.0,
                        help="Drop boxes filling less than this share of their rectangle (0 = keep all)")
    parser.add_argument("--seed", type=int, default=42)
    parser.add_argument("--method", choices=["hardlink", "copy"], default="hardlink")
    return parser


def main() -> None:
    args = build_parser().parse_args()
    report = prepare_dataset(
        args.source, args.output, validation_fraction=args.validation_fraction, seed=args.seed,
        method=args.method, min_fill_ratio=args.min_fill_ratio, test_fraction=args.test_fraction,
        frame_stride=args.frame_stride,
    )
    summary = {split: {key: value for key, value in stats.items() if key != "video_names"}
               for split, stats in report["splits"].items()}
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    main()
