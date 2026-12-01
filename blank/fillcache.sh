#!/bin/bash
# usage: fillcache.sh <cache dir> <app.log> [<app.log> ...]
# Views each tile that failed to load (offline run) w/ network on, so it gets stored in the cache dir.
set -u
CACHE=$1; shift
S=$(dirname "$(readlink -f "$0")")
VIEWS=$(python3 -I - "$@" <<'EOF'
import sys, re, math
seen = set()
for f in sys.argv[1:]:
    for m in re.finditer(r'for URL https?://(\S+)', open(f, errors='replace').read()):
        u = m.group(1)
        if u.startswith('tiles.styluslabs.com/v1/'):
            z, x, y = map(int, u.split('/')[-3:])
        elif 'elevation3d.arcgis.com' in u:
            z, y, x = map(int, u.split('/')[-3:])
        else:
            continue
        seen.add((z, x, y))
for z, x, y in sorted(seen):
    n = 1 << z
    lng = (x + 0.5)/n*360 - 180
    lat = math.degrees(math.atan(math.sinh(math.pi*(1 - 2*(y + 0.5)/n))))
    print("%.6f %.6f %.2f" % (lng, lat, min(z, 16) + 0.3))
EOF
)
echo "$(echo "$VIEWS" | grep -c .) tiles to fetch"
WORK=$(mktemp -d); TD=$WORK/testdir; mkdir -p $TD; cp -r "$CACHE" $TD/cache
cd "$S/../.."  # repo root
FIFO=$WORK/fifo; mkfifo $FIFO
xvfb-run -a -s "-screen 0 1600x1000x24" build/Release/ascend --automation $FIFO --test-dir $TD \
  --terrain_3d.enabled false > $WORK/app.log 2>&1 &
APP=$!
U="testing/uidrive.sh $FIFO"
$U set autodump off > /dev/null
$U draw off > /dev/null  # only loading tiles into the cache
echo "$VIEWS" | while read -r lng lat z; do
  [ -z "$lng" ] && continue
  $U view $lng $lat $z > /dev/null
  $U wait complete 20 > /dev/null
done
$U quit > /dev/null 2>&1
wait $APP
rm -rf "$CACHE"; cp -r $TD/cache "$CACHE"
python3 -I -c "
import sqlite3,glob
print(' '.join('%s=%d' % (f.split('/')[-1], sqlite3.connect(f).execute('select count(*) from images').fetchone()[0]) for f in sorted(glob.glob('$CACHE/*.mbtiles'))))"
rm -rf "$WORK"
