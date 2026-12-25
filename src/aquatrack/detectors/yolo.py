from __future__ import annotations

import numpy as np

from aquatrack.config import ModelConfig
from aquatrack.types import GENERIC_CLASS_NAMES, BoundingBox, Detection


def wanted_classes(names: dict[int, str], classes: list[str], weights: str) -> set[str]:
    """The model's class names to keep, casefolded; empty keeps every class.

    Raises ValueError when the model has none of `classes`: every detection
    would be thrown away and the survey would report no fish.
    """
    allowed = {name.casefold() for name in classes}
    known = {str(name).casefold() for name in names.values()}
    if not allowed or allowed & known:
        return allowed
    if "fish" in allowed and len(known) == 1 and known <= GENERIC_CLASS_NAMES:
        return set()  # a fish detector whose only class has no real name
    listed = ", ".join(sorted(known)[:8]) + (", ..." if len(known) > 8 else "")
    raise ValueError(
        f"{weights} cannot detect {', '.join(classes)}: its classes are {listed}. "
        "Use fish-detector weights (--weights), or set model.classes in the configuration.")


class YoloDetector:
    """Ultralytics YOLO adapter with optional class-name filtering."""

    def __init__(self, config: ModelConfig) -> None:
        from ultralytics import YOLO

        self.config = config
        self.model = YOLO(config.weights)
        self.allowed = wanted_classes(self.model.names, config.classes, config.weights)

    def detect(self, frame: np.ndarray) -> list[Detection]:
        device = None if self.config.device == "auto" else self.config.device
        results = self.model.predict(
            source=frame,
            conf=self.config.confidence,
            iou=self.config.iou_threshold,
            device=device,
            verbose=False,
        )
        detections: list[Detection] = []
        for result in results:
            names = result.names
            for box in result.boxes:
                class_id = int(box.cls.item())
                class_name = str(names[class_id])
                if self.allowed and class_name.casefold() not in self.allowed:
                    continue
                x1, y1, x2, y2 = (float(value) for value in box.xyxy[0].tolist())
                detections.append(
                    Detection(
                        bbox=BoundingBox(x1, y1, x2, y2),
                        confidence=float(box.conf.item()),
                        class_id=class_id,
                        class_name=class_name,
                    )
                )
        return detections

