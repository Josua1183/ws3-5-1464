# Improved lower bound for `WS_3(5)`

[![DOI](https://zenodo.org/badge/DOI/10.5281/zenodo.25870020.svg)](https://doi.org/10.5281/zenodo.25870020)

This release contains a verified five-coloring of `1..1463`, proving the lower
bound `WS_3(5) >= 1464`. It establishes a lower bound, not the exact value of
`WS_3(5)`.

## Verify

Run the minimal, standard-library-only checker from this directory:

```sh
python3 verify_minimal.py
```

Two additional independent checks are included:

```sh
python3 src/verify_full.py solution.json
python3 src/check_ws3_independent.py solution.json
```

All three validate the coloring against the same forbidden configuration; the
minimal checker is intentionally self-contained and reads `solution.json` in
the current directory.

## Definition

`WS_3(5)` is the least integer `N` such that every five-coloring of
`{1, ..., N}` contains four pairwise distinct, same-colored positive integers
with `x1 + x2 + x3 = x4`. A valid coloring of `{1, ..., M}` therefore proves
`WS_3(5) >= M + 1`. The checker considers the equivalent ordered form
`x1 < x2 < x3 < x4` and excludes a monochromatic triple whose sum is also in
that color class.

## Coloring and zones

The `colors` array in `solution.json` assigns one zero-based color to each
integer, in order from 1 through 1463. The five class sizes, read from that
file, are:

| Color | 0 | 1 | 2 | 3 | 4 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Elements | 74 | 188 | 108 | 352 | 741 |

The construction is organized into three intervals:

| Zone | Interval | Counts by color 0, 1, 2, 3, 4 |
| --- | --- | --- |
| 1 | `1..368` | `[23, 100, 54, 191, 0]` |
| 2 | `369..1109` | `[0, 0, 0, 0, 741]` |
| 3 | `1110..1463` | `[51, 88, 54, 161, 0]` |

Zone 1 is the fixed four-color basis; Zone 2 is entirely color 4; Zone 3
continues with colors 0 through 3. These counts sum to the class sizes above.

For this specific fixed `n=368` basis and Zone 2, the recorded CaDiCaL SAT
calculation found Zone-3 width `W=354` SAT and `W=355` UNSAT. This gives the
exact extension width only for that fixed basis and encoded setup; it is not a
global upper bound over other bases or all five-colorings. The solver binary
and temporary CNF files are not included in this release. The coloring itself
is independently checked by the included scripts.

## References and scope

- [Proof, exhaustive search, and checker for `WS_3(4)`](https://github.com/Not-Faizyab/weak-schur-3-4), whose README discusses the related five-color lower bound.
- L. Boza, M. P. Revuelta, and M. I. Sanz, “A general lower bound on the weak Schur number,” *Electronic Notes in Discrete Mathematics* 68 (2018), 137–142. [DOI](https://doi.org/10.1016/j.endm.2018.06.024).
- T. Ahmed, L. Boza, M. P. Revuelta, and M. I. Sanz, “Exact values and lower bounds on the n-color weak Schur numbers for n=2,3,” *The Ramanujan Journal* 62 (2023), 347–363. [DOI](https://doi.org/10.1007/s11139-023-00760-y).
- [OEIS A365191](https://oeis.org/A365191) is the sequence of weak Schur numbers for **3-coloring**. It is related background, not a record or entry for this five-color result.

## AI disclosure

AI assistance (JetBrains Junie) was used to assemble and document this release,
including the minimal checker. The supplied coloring is treated as a
computational artifact, not as an AI-derived proof: the included independent
programs check its partition and forbidden-sum conditions directly.
