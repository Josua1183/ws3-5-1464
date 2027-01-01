#!/usr/bin/env python3
"""Independent WS_3 coloring checker based on integer bit masks."""

import argparse
import json
import sys
from pathlib import Path
from typing import Any


def evaluate(payload: Any) -> tuple[list[str], int]:
    if not isinstance(payload, dict):
        return ["INVALID: expected JSON object"], 1

    number_of_colors = payload.get("k")
    if type(number_of_colors) is not int or number_of_colors not in range(1, 6):
        return ["INVALID: k must be an integer from 1 to 5"], 1

    limit = payload.get("m")
    if type(limit) is not int or limit < 0:
        return ["INVALID: m must be a non-negative integer"], 1

    assignment = payload.get("colors")
    if not isinstance(assignment, list) or len(assignment) != limit:
        return ["INVALID: colors length must equal m"], 1
    for color_id in assignment:
        if type(color_id) is not int or color_id not in range(number_of_colors):
            return [f"INVALID: colors must contain integers in 0..{number_of_colors - 1}"], 1

    members = [[] for _ in range(number_of_colors)]
    for value, color_id in enumerate(assignment, 1):
        members[color_id].append(value)

    for color_id, values in enumerate(members):
        presence = 0
        for value in values:
            presence |= 1 << value

        for first_index, first in enumerate(values):
            for second_index in range(first_index + 1, len(values)):
                second = values[second_index]
                for third_index in range(second_index + 1, len(values)):
                    third = values[third_index]
                    candidate = first + second + third
                    if candidate > limit:
                        break
                    if presence & (1 << candidate):
                        return [
                            f"INVALID: conflict={(first, second, third, candidate)} color={color_id}"
                        ], 1

    summary = f"VALID M={limit} (proves WS_3({number_of_colors}) >= {limit + 1})"
    sizes = "Class sizes: " + ", ".join(
        f"{index}={len(group)}" for index, group in enumerate(members)
    )
    return [summary, sizes], 0


def main(argv: list[str] | None = None) -> int:
    command_line = argparse.ArgumentParser(description=__doc__)
    command_line.add_argument("solution", type=Path, help="JSON coloring file")
    options = command_line.parse_args(argv)

    try:
        with options.solution.open(encoding="utf-8") as stream:
            data = json.load(stream)
    except (OSError, json.JSONDecodeError):
        print("INVALID: cannot read JSON input")
        return 1

    messages, result = evaluate(data)
    for message in messages:
        print(message)
    return result


if __name__ == "__main__":
    sys.exit(main())