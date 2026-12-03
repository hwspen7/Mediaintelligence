"""Compare complete CPU reference tensors from independent operating systems."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
import math
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("first", type=Path)
    parser.add_argument("second", type=Path)
    args = parser.parse_args()
    a, b = [json.loads(path.read_text(encoding="utf-8")) for path in (args.first, args.second)]
    if a["input_shape"] != b["input_shape"] or set(a["models"]) != set(b["models"]):
        raise ValueError("Incompatible inference evidence")
    for name in a["models"]:
        left, right = a["models"][name], b["models"][name]
        if left["sha256"] != right["sha256"] or left["output_shape"] != right["output_shape"]:
            raise ValueError("Incompatible model evidence")
        errors = []
        for row_a, row_b in zip(left["outputs"], right["outputs"], strict=True):
            if len(row_a) != 1000 or len(row_b) != 1000:
                raise ValueError("Incomplete output tensor")
            for x, y in zip(row_a, row_b, strict=True):
                error = abs(x - y)
                if not math.isfinite(error) or error > 2e-4 + 2e-4 * max(abs(x), abs(y)):
                    raise ValueError(f"Cross-platform inference tolerance failed: {name}, {error}")
                errors.append(error)
        if len(errors) != math.prod(left["output_shape"]):
            raise ValueError("Incomplete output evidence")
        print(f"{name}: cross-platform max absolute error {max(errors):.9g}")


if __name__ == "__main__":
    main()
