# Before/after screenshots

`shots.py` drives the real app (`ascend --automation`, see `app/src/automation.cpp`) under Xvfb to take
screenshots of a list of views w/ one or two builds, and compares them. Run from the `styluslabs/maps` root.

```sh
# baseline: build a rev in a git worktree (../explore-base by default, own build dir, incremental)
testing/shots/shots.py base                         # maps HEAD + current tangram-es HEAD
testing/shots/shots.py base --tangram-rev 03cc9974  # e.g. tangram before a change
# screenshots w/ baseline (a) and current build (b, default build/Release/ascend), compared
testing/shots/shots.py run testing/shots/lines.txt --out /tmp/shots --base
# or any one or two executables
testing/shots/shots.py run testing/shots/lines.txt --out /tmp/shots build/Debug/ascend
```

Output in `--out`: `a/NAME.png`, `b/NAME.png`, and for views that differ `NAME-cmp.png` (a | b | a dimmed
w/ differing pixels in red), plus `report.txt` (also printed): differing pixels per view and the grid cells
(`--cell`, default 50 px) w/ the most. `a/app.log`, `b/app.log` are the app logs.

## View files

App automation commands (see `testing/uidrive.sh <fifo> help`), one per line, applied in order, plus
`view NAME LNG LAT ZOOM [ROTATION TILT]` (degrees): set camera, `wait complete`, save `NAME.png`. E.g. `scene`
updates replace editing scene files; they apply to the views after them, and are kept across `source`.

- `lines.txt`: line rendering (polyline joins, caps, dashes) - curvy steps in Montmartre, piste hairpins and
  chevrons in Andorra, w/ steps, paths and pistes widened.

## Notes

- The two builds run in parallel, each on its own Xvfb display (`--size`, default 1600x1000, gives an 800x900
  window) and test folder (`--test-dir`, default `build/shots/{a,b}`): everything but the tile cache is deleted
  before each run, so runs start w/ default config and map sources; the cache keeps later runs fast.
- `--display :0` runs the app(s) on that X display instead of Xvfb: GPU GL on this VM (Xvfb uses llvmpipe
  software GL, about 5x slower for label stability runs), but a window opens on the desktop. The default
  window is half screen width x 0.9 height and the pixel scale comes from the screen width (`:0`, 3840x2400:
  1920x2160 at 2.03; Xvfb default: 800x900 at 0.95), so results differ from Xvfb runs: tiles are built for the
  pixel scale, and text is relatively larger at 2.03 (fewer label candidates). `--window WxH` sets the window
  size (`--ui.position`), e.g. 1707x1920 for the same map area as Xvfb.
- Only frames for screenshots are drawn (app's `draw off`; frames before a screenshot still update tiles, labels and
  the 3D terrain depth pass): about 2x faster under Xvfb (regression.txt 14 vs 24 s, regression-3d.txt 5.6 vs
  11.5 s w/ warm cache), same images within A/A noise. `--draw` draws every frame; an executable w/o the `draw`
  command (older baseline) draws every frame.
- 3D terrain is off (`--terrain_3d.enabled false`, which also skips the prompt on the first tilted view);
  `--terrain3d` turns it on.
- Tiles are live, so runs aren't fully repeatable: running the same build twice (A/A) gave identical images
  except for contour elevation labels placed differently (0.1% of pixels at El Tarter). Run A/A first to see
  the noise for a view list: label placement depends on the order tiles finish loading, so dense POI views
  vary more (2026-11-22, `regression.txt`: A/A and B/B both 2.85% at `paris-z13`, 0.75% at `paris-z15`, all
  POI labels).
- Scene load errors in an app log (failed imports, scene updates or textures; see `SCENE_ERRORS`) mark all
  views UNRELIABLE: e.g. a failed import of `elevation.yaml` drops hillshading, so most pixels differ. Builds
  w/ tangram-es before 3ee7e589 hit this at random (a use-after-free in `Platform::startUrlRequest()`
  corrupted import URLs, e.g. `.../build/shots/b/s`), about 1 in 8 app launches w/ two builds in parallel.
- `run --base` doesn't rebuild the baseline: it prints the worktree's explore and tangram-es revs and build time
  in the report, and warns if the binary is older than any of its sources (per the build's `.d` dependency
  files, so incl. files under folders linked to the current checkout, e.g. `styluslabs/`). Rerun `base` to pick
  up new commits (it stays at the revs it was created w/) or rebuild after edits in linked folders.
- `base` also links `testing/` to this checkout, so the bench replay can be built in the worktree for
  performance A/B (see `../bench/README.md`, "A/B between revisions").
- `base` symlinks the worktree's submodules (third-party deps, `assets/shared`, tangram's deps) and
  `styluslabs` to the current checkout, and warns when a symlinked submodule isn't at the commit the rev
  records (submodules replaced by `styluslabs/` are skipped). Plain `git status` in the worktree fails
  ("expected submodule path ... not to be a symbolic link"); use `git status --ignore-submodules=all`.
  tangram-es gets its own worktree, at `--tangram-rev` or the current tangram-es HEAD (the gitlink in
  the maps repo is often behind). The maps rev needs `app/src/automation.cpp` (c3ef84a or later).
