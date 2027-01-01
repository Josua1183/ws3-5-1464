#!/usr/bin/env python3
"""Encode a fixed Zone-1 basis and a Zone-3 wing as an exact 4-color SAT problem."""

import argparse
import itertools
import json
from pathlib import Path


def load_problem(solution_path, base_size, zone2_end, width):
    solution = json.loads(Path(solution_path).read_text())
    colors = solution["colors"]
    if solution.get("k") != 5 or len(colors) != solution.get("m"):
        raise ValueError("solution must contain a complete k=5 coloring")
    if base_size < 1 or zone2_end < base_size or zone2_end > len(colors):
        raise ValueError("fixed zones are outside the supplied coloring")
    base = colors[:base_size]
    if any(color not in range(4) for color in base):
        raise ValueError("Zone 1 must use colors 0..3")
    if any(color != 4 for color in colors[base_size:zone2_end]):
        raise ValueError("Zone 2 must be entirely color 4")

    members = [[value for value in range(1, base_size + 1)
                if base[value - 1] == color] for color in range(4)]
    differences = [
        {left + right for i, left in enumerate(group) for right in group[i + 1:]}
        for group in members
    ]
    wing = colors[zone2_end:zone2_end + width]
    if len(wing) != width:
        wing = None
    if wing is not None and any(color not in range(4) for color in wing):
        raise ValueError("Zone 3 must use colors 0..3")
    return solution, differences, wing


def variable(position, color):
    return 4 * position + color + 1


def clauses_for(differences, width):
    for position in range(width):
        variables = [variable(position, color) for color in range(4)]
        yield variables
        for first, second in itertools.combinations(variables, 2):
            yield [-first, -second]
    for color, sums in enumerate(differences):
        for distance in sorted(sums):
            if distance >= width:
                continue
            for position in range(width - distance):
                yield [-variable(position, color), -variable(position + distance, color)]


def assignment_for(wing):
    return {variable(position, color): color == wing[position]
            for position in range(len(wing)) for color in range(4)}


def satisfies(clauses, assignment):
    return all(any(assignment[abs(literal)] == (literal > 0) for literal in clause)
               for clause in clauses)


def write_dimacs(path, differences, width):
    clauses = list(clauses_for(differences, width))
    with Path(path).open("w") as output:
        output.write(f"p cnf {4 * width} {len(clauses)}\n")
        for clause in clauses:
            output.write(" ".join(map(str, clause)) + " 0\n")
    return clauses


def self_test():
    differences = [{1}, {2}, set(), set()]
    clauses = list(clauses_for(differences, 3))
    satisfying_assignments = 0
    for coloring in itertools.product(range(4), repeat=3):
        if satisfies(clauses, assignment_for(coloring)):
            satisfying_assignments += 1
    if satisfying_assignments == 0:
        raise AssertionError("small SAT control case unexpectedly has no model")
    if satisfies(clauses, assignment_for([0, 0, 1])):
        raise AssertionError("small control case accepted a forbidden same-color pair")
    print(f"SELF_TEST SAT models={satisfying_assignments} clauses={len(clauses)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--solution", default="best/solution.json")
    parser.add_argument("--base-size", type=int, default=365)
    parser.add_argument("--zone2-end", type=int, default=1100)
    parser.add_argument("--width", type=int, required=True)
    parser.add_argument("--cnf", required=True, help="write DIMACS CNF to this path")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()

    if args.width < 1:
        parser.error("--width must be positive")
    if args.self_test:
        self_test()
    solution, differences, wing = load_problem(
        args.solution, args.base_size, args.zone2_end, args.width
    )
    clauses = write_dimacs(args.cnf, differences, args.width)
    if wing is not None:
        if not satisfies(clauses, assignment_for(wing)):
            raise SystemExit("known coloring does not satisfy the encoded CNF")
        print(f"WITNESS SAT M={args.zone2_end + args.width} clauses={len(clauses)}")
    else:
        print(f"CNF width={args.width} clauses={len(clauses)}")
    print(f"DIMACS {args.cnf}; source M={solution['m']}")


if __name__ == "__main__":
    main()