from __future__ import annotations

import pytest

from aquatrack.detectors.yolo import wanted_classes


def test_weights_without_the_wanted_class_are_refused():
    with pytest.raises(ValueError, match="cannot detect fish"):
        wanted_classes({0: "person", 1: "boat"}, ["fish"], "yolo11n.pt")


def test_matching_generic_and_unfiltered_models_are_accepted():
    assert wanted_classes({0: "Fish", 1: "crab"}, ["fish"], "w") == {"fish"}
    assert wanted_classes({0: "object"}, ["fish"], "w") == set(), "a one-class fish detector"
    assert wanted_classes({0: "person"}, [], "w") == set()
