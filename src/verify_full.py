#!/usr/bin/env python3
"""Validate a WS_3(k) coloring using sorted color classes."""

import argparse
import json
import sys
from pathlib import Path
from typing import Any


def evaluate(payload: Any) -> tuple[list[str], int]:
    if not isinstance(payload, dict):
        return ["INVALID: expected JSON object"], 1

    k = payload.get("k")
    if type(k) is not int or not 1 <= k <= 5:
        return ["INVALID: k must be an integer from 1 to 5"], 1

    m = payload.get("m")
    if type(m) is not int or m < 0:
        return ["INVALID: m must be a non-negative integer"], 1

    colors = payload.get("colors")
    if not isinstance(colors, list) or len(colors) != m:
        return ["INVALID: colors length must equal m"], 1
    if any(type(color) is not int or not 0 <= color < k for color in colors):
        return [f"INVALID: colors must contain integers in 0..{k - 1}"], 1

    classes = [[] for _ in range(k)]
    for number, color in enumerate(colors, start=1):
        classes[color].append(number)

    for color, values in enumerate(classes):
        values.sort()
        values_set = set(values)
        for i in range(len(values) - 2):
            for j in range(i + 1, len(values) - 1):
                for l in range(j + 1, len(values)):
                    total = values[i] + values[j] + values[l]
                    if total > m:
                        break
                    if total in values_set:
                        conflict = (values[i], values[j], values[l], total)
                        return [f"INVALID: conflict={conflict} color={color}"], 1

    lines = [f"VALID M={m} (proves WS_3({k}) >= {m + 1})"]
    lines.append("Class sizes: " + ", ".join(
        f"{color}={len(values)}" for color, values in enumerate(classes)
    ))
    return lines, 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("solution", type=Path, help="JSON coloring file")
    args = parser.parse_args(argv)

    try:
        with args.solution.open(encoding="utf-8") as solution_file:
            payload = json.load(solution_file)
    except (OSError, json.JSONDecodeError):
        print("INVALID: cannot read JSON input")
        return 1

    lines, exit_code = evaluate(payload)
    print("\n".join(lines))
    return exit_code


if __name__ == "__main__":
    sys.exit(main())