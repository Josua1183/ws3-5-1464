import json
from pathlib import Path

M = 1463
try:
    data = json.loads(Path("solution.json").read_text(encoding="utf-8"))
except (OSError, json.JSONDecodeError) as error:
    raise SystemExit(f"INVALID: cannot read solution.json: {error}") from error
if (not isinstance(data, dict) or type(data.get("k")) is not int or data.get("k") != 5
        or type(data.get("m")) is not int or data.get("m") != M):
    raise SystemExit("INVALID: expected k=5 and m=1463")
colors = data.get("colors")
if (not isinstance(colors, list) or len(colors) != M or
        any(type(color) is not int or color not in range(5) for color in colors)):
    raise SystemExit("INVALID: colors must assign each number one color in 0..4")
classes = [[number for number, assigned in enumerate(colors, 1) if assigned == color]
           for color in range(5)]
for color, nums in enumerate(classes):
    color_set = set(nums)
    for i, x1 in enumerate(nums):
        for j in range(i + 1, len(nums)):
            x2 = nums[j]
            for k in range(j + 1, len(nums)):
                x3 = nums[k]
                if x1 + x2 + x3 > M:
                    break
                if x1 + x2 + x3 in color_set:
                    raise SystemExit(f"INVALID: conflict in color {color}")
print(f"VALID: M={M}, proves WS_3(5) >= {M + 1}")
print(f"Class sizes: {[len(group) for group in classes]}")