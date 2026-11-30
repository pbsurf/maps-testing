# Label placement tools

Run from the `styluslabs/maps` root. See `~/maps/HANDOFF-labels.md` for the plan and metrics.

## `labels` automation command

`labels <file.json>` (`app/src/automation.cpp`) writes the labels from the last full `LabelManager` update
(collidable labels only: `LabelManager::labelEntries()`), e.g. `testing/uidrive.sh /tmp/a labels /tmp/l.json`.

- `camera`: lng, lat, zoom, rotation, tilt, window size (px), pixel scale, view position (projected meters).
- `labels`, one per line:
  - `id` (index in the dump), `parent` (id of the label this one is attached to, e.g. an icon's text; -1 if
    none);
  - `text`: label text, or `texture:sprite` for icons (`Label::debugTag`; set in builds w/ `TANGRAM_LABEL_TEXT`,
    which the Makefile defines w/ `AUTOMATION=1`, and in Debug builds; otherwise empty);
  - `style`, `type` (point/line/curved), `state` (`Label::State`), `occluded`;
  - `prio`, `cand` (`candidatePriority()`), `anchor` (index of current anchor), `child`, `group` (repeat group),
    `repeat` (repeat distance), `hash`, `proxy`;
  - `x`, `y`: screen position of the anchor point (px, y down), `depth` (NDC z), `w`, `h`, `obbs` (quads);
  - tile labels: `tile` (z/x/y), `mx`, `my` (world position, projected meters); marker labels: `marker` (id).
- Shown on screen = `state` visible or fading_in and not `occluded`. Collider-dead labels aren't included.

## `stability.py`: temporal stability

Drives the app (via `testing/shots/shots.py`'s `App`, so same test folders and tile cache, `build/shots/{a,b}`)
through zoom and pan sequences, dumps labels at each step, and scores flips.

```sh
testing/labels/stability.py run testing/labels/stability.txt --out /tmp/st              # build/Release/ascend
testing/labels/stability.py run SEQS --out /tmp/st --base                               # A/B w/ shots.py base
testing/labels/stability.py run SEQS --out /tmp/st build/Release/ascend build/Release/ascend   # A/A noise
testing/labels/stability.py score /tmp/st/a /tmp/st/b        # rescore saved dumps (e.g. after metric changes)
```

- Sequence files: automation commands (e.g. `scene ...`) plus `zoom NAME LNG LAT Z0 Z1 STEP [ROT TILT]` and
  `pan NAME LNG0 LAT0 LNG1 LAT1 ZOOM STEPS [ROT TILT]`. Dumps go to `OUT/{a,b}/rN/NAME/NNN.json`.
- Each step waits for `wait complete` (settled placement; tiles loaded, fades done). `--frames K` waits only K
  frames per step after the first (tiles may still be loading, fades running), closer to a real gesture.
- `--repeat N` runs each executable N times (sequentially; a and b run in parallel); the report gives mean
  [min-max].
- Matching: labels are identified by text + style (icons: sprite + attached text). A label at step t matches a
  shown label w/ the same key at t+1 if its world position, projected w/ a homography fitted to step t+1's
  labels (exact for a flat map), is within max(label width, 32 px). Only labels on screen in both steps count.
- Metrics (per sequence): `shown` (mean per step), `vanish`, `appear`, `unexpected` (vanish while zooming in or
  panning, appear while zooming out or panning), `blink` (vanish and back within 3 steps), `jump` (still shown
  but moved > 2 px relative to the map), `key_vanish` (no label w/ that key left on screen); `*_rate`: per 100
  shown labels per step. The report ends w/ the labels w/ the most unexpected flips/blinks.
- Noise: A/A at `paris-in` (2026-11-30): unexpected_rate 8.48 vs 8.38, blink_rate 2.12 vs 2.03.
- Cost: about 3.5 s per settled step (Paris, cached tiles); `stability.txt` takes about 6.5 min.

## `curvedsim.py`

Python port of the `addCurvedTextLabels()` candidate loop (old and `TANGRAM_NEW_CURVED_LABELS`) w/ a minimal MVT
decoder: `python3 -I curvedsim.py tiles.mbtiles <layer> [label_width_px]`. Ignores the straight-label pre-pass.
