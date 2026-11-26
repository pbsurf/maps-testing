# Code complexity summary

Rough metrics for telling whether a refactor simplified code: run on both revisions and compare.

    pip install lizard        # installed in ~/.py313 (default python3) on the dev VM
    testing/complexity/complexity.py --json A.json     # from explore root; default: tangram tile loading code
    testing/complexity/complexity.py compare A.json B.json

Default file set (globs, so new files are included): `tangram-es/core/src/{tile,data}/*.{cpp,h}` and
`tangram-es/core/include/tangram/{tile,data}/*.h`. Pass files/globs to use another set; keep the set the
same for both sides of a comparison.

Reported:
- NLOC (lizard: non-comment, non-blank lines), function count
- cyclomatic complexity (CCN, McCabe: 1 + branches incl. `&&`, `||`, `?:`): sum, max, functions over 10;
  max nesting of control structures; top functions by CCN
- state, per class/struct (regex parser, approximate): fields (non-static data members), flags (`bool`,
  `atomic<bool>`), containers (vector, map, set, deque, ...) and shared refs (`shared_ptr`/`weak_ptr` fields)

Treat changes of a few percent as noise; the per-function and per-class lists show where a change came from.

Baseline, tangram `c9d033ff` (2026-11-22): 29 files, NLOC 3022, 286 functions, CCN sum 768, max 78
(`TileManager::updateTileSet`), 13 functions > 10, max nesting 7; 165 fields, 18 flags, 23 containers, 10
shared refs.
