// Tests for TrackStats (app/src/gpxfile.cpp): track statistics shown in the track panel
// build (from explore root): make -f testing/tracks.mk  (builds build/Tracks/trackstats)
// run: build/Tracks/trackstats [file.gpx ...]
// - synthetic tracks are always tested; GPX files given on the command line are tested in addition
// - checks:
//  1. full calculation (fresh TrackStats) matches the original single pass loop from MapsTracks::updateStats()
//   (copied below as refStats) exactly, including the Waypoint::dist and Location::spd values it sets
//  2. incremental calculation (one persistent TrackStats, points added one at a time as when recording) matches
//   a full calculation on the same points exactly, after every added point (or every Nth for long tracks)
//  3. w/ windowSecs > 0, recentAscent etc. match sums over the vertical steps of the original loop within the
//   window, for full and incremental calculation
//  4. expected results for simple synthetic tracks
#define GPXFILE_STANDALONE
#include "../../app/src/gpxfile.cpp"
#include "../../styluslabs/pugixml/src/pugixml.cpp"
#define STRINGUTIL_IMPLEMENTATION
#include "ulib/stringutil.h"
#define FILEUTIL_IMPLEMENTATION
#include "ulib/fileutil.h"
#define PLATFORMUTIL_IMPLEMENTATION
#include "ulib/platformutil.h"
#include "../../tangram-es/core/src/data/properties.cpp"
#include <random>
#include <functional>

// marker code in gpxfile.cpp is excluded by GPXFILE_STANDALONE
UniqueMarkerID::~UniqueMarkerID() {}
TrackMarker::~TrackMarker() {}

// from app/src/util.cpp (which can't be built standalone)
double lngLatDist(LngLat r1, LngLat r2)
{
  constexpr double p = 3.14159265358979323846/180;
  double a = 0.5 - cos((r2.latitude-r1.latitude)*p)/2 + cos(r1.latitude*p) * cos(r2.latitude*p) * (1-cos((r2.longitude-r1.longitude)*p))/2;
  return 12742 * asin(sqrt(a));  // kilometers
}

// the stats loop from MapsTracks::updateStats() before TrackStats was split out (commit a619429), unchanged
//  except for taking isTrack, hasSpeed, speedInvTau as args and returning results in a TrackStats, and moving
//  time limited using TrackStats::minMovingSpeed instead of fixed 10 s, and vertical runs counted up to extreme
//  (incl. current run at end)
// vertical step from refStats(): time of point where step was counted, vertical change, time for change
struct RefStep { double time, vert, dt; };

static TrackStats refStats(std::vector<Waypoint>& locs, bool isTrack, bool hasSpeed, double speedInvTau = 0.5,
    std::vector<RefStep>* steps = NULL)
{
  double movingTime = 0;  //isTrack ? 0 : totalTime;
  double trackDist = 0, trackAscent = 0, trackDescent = 0, ascentTime = 0, descentTime = 0;
  double estSpeed = 0, maxSpeed = 0, movingTimeGps = 0, rawDist = 0;
  size_t prevDistLoc = 0, prevVertLoc = 0, extVertLoc = 0;
  int vertDir = 0;
  double runVert = 0, runTime = 0;
  auto addVertStep = [&](size_t from, size_t to, bool partial) {
    const Location& loc = locs[to].loc;
    double vert = loc.alt - locs[from].loc.alt;
    double vertdt = 0;
    if(partial)
      vertdt = runVert != 0 ? vert*runTime/runVert : 0;
    else {
      double verterr = loc.alterr + locs[from].loc.alterr;
      verterr = verterr > 0 ? verterr : 20;
      for(size_t jj = from; jj < to; ++jj) {
        // idea here is to try to exclude flat sections
        if(std::abs(loc.alt - locs[jj+1].loc.alt) <= verterr) {
          vertdt = loc.time - locs[jj].loc.time;
          break;
        }
      }
      runVert += vert;
      runTime += vertdt;
    }
    trackAscent += std::max(0.0, vert);
    trackDescent += std::min(0.0, vert);
    ascentTime += vert > 0 ? vertdt : 0;
    descentTime += vert < 0 ? vertdt : 0;
    if(steps) steps->push_back({loc.time, vert, vertdt});
  };
  if(!locs.empty()) locs.front().dist = 0;
  for(size_t ii = 1; ii < locs.size(); ++ii) {
    Location& loc = locs[ii].loc;
    double dt = loc.time - locs[ii-1].loc.time;
    double dist = 1000*lngLatDist(loc.lngLat(), locs[prevDistLoc].lngLat());  //prev.lngLat()
    double disterr = loc.poserr + locs[prevDistLoc].loc.poserr;
    double vert = loc.alt - locs[prevVertLoc].loc.alt;
    double verterr = loc.alterr + locs[prevVertLoc].loc.alterr;

    if(loc.spd > 0.1f)
      movingTimeGps += dt;

    rawDist += 1000*lngLatDist(loc.lngLat(), locs[ii-1].lngLat());
    disterr = disterr > 0 ? disterr : 10;
    if(!isTrack)
      trackDist = rawDist;
    else if(dist > disterr/2 || ii == locs.size() - 1) {  // be more generous with distance than vert
      double tdist = loc.time - locs[prevDistLoc].loc.time;
      trackDist += dist;
      movingTime += std::min(tdist, std::max(10.0, dist/TrackStats::minMovingSpeed));

      if(!hasSpeed) {
        double a = std::exp(-dt*speedInvTau);
        estSpeed = a*estSpeed + (1-a)*dist/tdist;
      }
      prevDistLoc = ii;
    }
    locs[ii].dist = trackDist;
    if(!hasSpeed)
      loc.spd = estSpeed;
    maxSpeed = std::max(double(loc.spd), maxSpeed);

    if(vertDir != 0 && (loc.alt - locs[extVertLoc].loc.alt)*vertDir > 0)
      extVertLoc = ii;
    verterr = verterr > 0 ? verterr : 20;
    if(std::abs(vert) > verterr) {
      if(vert*vertDir < 0) {
        if(extVertLoc != prevVertLoc)
          addVertStep(prevVertLoc, extVertLoc, true);
        runVert = runTime = 0;
        prevVertLoc = extVertLoc;
      }
      addVertStep(prevVertLoc, ii, false);
      vertDir = vert > 0 ? 1 : -1;
      prevVertLoc = extVertLoc = ii;
    }
  }
  // current vertical run
  if(vertDir != 0 && extVertLoc != prevVertLoc)
    addVertStep(prevVertLoc, extVertLoc, true);

  TrackStats res(isTrack, hasSpeed, speedInvTau);
  res.trackDist = trackDist;  res.rawDist = rawDist;  res.movingTime = movingTime;
  res.movingTimeGps = movingTimeGps;  res.maxSpeed = maxSpeed;
  res.trackAscent = trackAscent;  res.trackDescent = trackDescent;
  res.ascentTime = ascentTime;  res.descentTime = descentTime;
  return res;
}

static int nfail = 0, ncheck = 0;

// exact comparison is intended: same operations in same order should give identical results
static bool compare(const char* name, const TrackStats& a, const std::vector<Waypoint>& pa,
    const TrackStats& b, const std::vector<Waypoint>& pb)
{
  ++ncheck;
  std::string err;
  auto cmp = [&](const char* field, double x, double y) {
    if(x != y && !(std::isnan(x) && std::isnan(y)))
      err += fstring(" %s: %.17g != %.17g;", field, x, y);
  };
  cmp("trackDist", a.trackDist, b.trackDist);
  cmp("rawDist", a.rawDist, b.rawDist);
  cmp("movingTime", a.movingTime, b.movingTime);
  cmp("movingTimeGps", a.movingTimeGps, b.movingTimeGps);
  cmp("maxSpeed", a.maxSpeed, b.maxSpeed);
  cmp("trackAscent", a.trackAscent, b.trackAscent);
  cmp("trackDescent", a.trackDescent, b.trackDescent);
  cmp("ascentTime", a.ascentTime, b.ascentTime);
  cmp("descentTime", a.descentTime, b.descentTime);
  cmp("recentAscent", a.recentAscent, b.recentAscent);
  cmp("recentDescent", a.recentDescent, b.recentDescent);
  cmp("recentAscentTime", a.recentAscentTime, b.recentAscentTime);
  cmp("recentDescentTime", a.recentDescentTime, b.recentDescentTime);
  if(pa.size() != pb.size())
    err += fstring(" npts: %d != %d;", int(pa.size()), int(pb.size()));
  else {
    for(size_t ii = 0; ii < pa.size(); ++ii) {
      if(pa[ii].dist != pb[ii].dist || (pa[ii].loc.spd != pb[ii].loc.spd
          && !(std::isnan(pa[ii].loc.spd) && std::isnan(pb[ii].loc.spd)))) {
        err += fstring(" point %d: dist %.17g != %.17g, spd %.9g != %.9g;", int(ii),
            pa[ii].dist, pb[ii].dist, pa[ii].loc.spd, pb[ii].loc.spd);
        break;
      }
    }
  }
  if(err.empty()) return true;
  ++nfail;
  fprintf(stderr, "FAIL %s:%s\n", name, err.c_str());
  return false;
}

// expected recentAscent etc. from refStats() steps
static void refRecent(TrackStats& ref, const std::vector<RefStep>& steps, const std::vector<Waypoint>& locs,
    double windowSecs)
{
  if(locs.empty() || windowSecs <= 0) return;
  double tmin = locs.back().loc.time - windowSecs;
  for(const RefStep& step : steps) {
    // fraction of step (over step.dt ending at step.time) inside window
    double f = step.time <= tmin ? 0 : step.dt > step.time - tmin ? (step.time - tmin)/step.dt : 1;
    if(!(f > 0)) continue;
    ref.recentAscent += f*std::max(0.0, step.vert);
    ref.recentDescent += f*std::min(0.0, step.vert);
    ref.recentAscentTime += step.vert > 0 ? f*step.dt : 0;
    ref.recentDescentTime += step.vert < 0 ? f*step.dt : 0;
  }
}

static void testTrack(const std::string& name, const std::vector<Waypoint>& orig, bool isTrack, bool hasSpeed,
    double windowSecs = 0)
{
  // 1. full calculation vs. original (and 3. recentAscent etc. for full calculation)
  std::vector<Waypoint> ptsRef(orig), ptsNew(orig);
  std::vector<RefStep> steps;
  TrackStats ref = refStats(ptsRef, isTrack, hasSpeed, 0.5, &steps);
  refRecent(ref, steps, ptsRef, windowSecs);
  TrackStats full = TrackStats(isTrack, hasSpeed, 0.5, windowSecs).update(ptsNew);
  compare((name + " full vs. original").c_str(), full, ptsNew, ref, ptsRef);

  // 2. incremental vs. full, adding one point at a time; full calc is O(n) so check every Nth point for long
  //  tracks (and always the last few)
  size_t step = std::max(size_t(1), orig.size()/500);
  TrackStats incr(isTrack, hasSpeed, 0.5, windowSecs);
  std::vector<Waypoint> ptsIncr;
  bool ok = true;
  for(size_t ii = 0; ii < orig.size() && ok; ++ii) {
    ptsIncr.push_back(orig[ii]);
    TrackStats res = incr.update(ptsIncr);
    // also check that repeated call w/o new points gives same result
    if(ii % 7 == 3) res = incr.update(ptsIncr);
    if(ii % step == 0 || ii + 3 >= orig.size()) {
      std::vector<Waypoint> ptsFull(orig.begin(), orig.begin() + ii + 1);
      TrackStats full = TrackStats(isTrack, hasSpeed, 0.5, windowSecs).update(ptsFull);
      ok = compare(fstring("%s incremental (%d pts)", name.c_str(), int(ii+1)).c_str(), res, ptsIncr, full, ptsFull);
    }
  }
  fprintf(stderr, "%s %s: %d pts, %s, dist %.1f m (raw %.1f m), moving %.0f s, ascent %.1f m, descent %.1f m",
      ok ? "ok  " : "FAIL", name.c_str(), int(orig.size()), isTrack ? (hasSpeed ? "track w/ speed" : "track")
      : "route", full.trackDist, full.rawDist, full.movingTime, full.trackAscent, full.trackDescent);
  if(windowSecs > 0)
    fprintf(stderr, ", last %.0f s: ascent %.1f m in %.0f s, descent %.1f m in %.0f s", windowSecs,
        full.recentAscent, full.recentAscentTime, full.recentDescent, full.recentDescentTime);
  fprintf(stderr, "\n");
}

// noisy random walk w/ occasional stops, altitude variation and position/altitude errors; spd = 0 if
//  !hasSpeed, as for GPX file w/o <speed>
static std::vector<Waypoint> synthTrack(unsigned seed, size_t npts, bool hasSpeed, bool hasErrors = true)
{
  std::mt19937 rng(seed);
  std::normal_distribution<double> noise(0, 1);
  std::uniform_real_distribution<double> unif(0, 1);
  std::vector<Waypoint> pts;
  double t = 1.7E9, lat = 46.5, lng = 1.5, alt = 1000, hdg = unif(rng)*2*M_PI;
  bool stopped = false;
  for(size_t ii = 0; ii < npts; ++ii) {
    double dt = unif(rng) < 0.1 ? 1 + unif(rng)*20 : 1;  // occasional gaps
    if(unif(rng) < 0.02) stopped = !stopped;
    double spd = stopped ? 0 : std::max(0.0, 1.4 + 0.5*noise(rng));
    hdg += 0.2*noise(rng);
    double dm = spd*dt;
    lat += dm*std::cos(hdg)/111320;
    lng += dm*std::sin(hdg)/(111320*std::cos(lat*M_PI/180));
    alt += 0.3*dm*std::sin(ii/200.0) + 0.5*noise(rng);
    t += dt;
    float poserr = hasErrors ? 3 + 10*unif(rng) : 0;
    float alterr = hasErrors ? 5 + 10*unif(rng) : 0;
    // measured position includes noise
    double mlat = lat + (hasErrors ? 2*noise(rng)/111320 : 0);
    double mlng = lng + (hasErrors ? 2*noise(rng)/111320 : 0);
    double malt = alt + (hasErrors ? 3*noise(rng) : 0);
    float mspd = hasSpeed ? float(std::max(0.0, spd + 0.2*noise(rng))) : 0;
    pts.emplace_back(Location{t, mlat, mlng, poserr, malt, alterr, 0, 0, mspd, 0});
  }
  return pts;
}

static void expectRange(const std::string& name, const char* fmt, double val, double lo, double hi)
{
  bool ok = val >= lo && val <= hi;
  ++ncheck;
  if(!ok) ++nfail;
  fprintf(stderr, "%s %s: ", ok ? "ok  " : "FAIL", name.c_str());
  fprintf(stderr, fmt, val);
  fprintf(stderr, " (expected %g to %g)\n", lo, hi);
}

// straight line east at spd (m/s), 1 s samples, position noise w/ std dev noisem, altitude altfn(t)
static std::vector<Waypoint> lineTrack(double secs, double spd, float poserr, double noisem, float alterr,
    std::function<double(double)> altfn, unsigned seed = 1)
{
  std::mt19937 rng(seed);
  std::normal_distribution<double> noise(0, 1);
  std::vector<Waypoint> pts;
  double x = 0;
  for(double t = 0; t <= secs; t += 1) {
    x += spd;
    double lat = 46.5 + noisem*noise(rng)/111320;
    double lng = 1.5 + (x + noisem*noise(rng))/(111320*std::cos(46.5*M_PI/180));
    pts.emplace_back(Location{1.7E9 + t, lat, lng, poserr, altfn(t), alterr, 0, 0, 0, 0});
  }
  return pts;
}

// append b to a, continuing in time and position
static void appendTrack(std::vector<Waypoint>& a, std::vector<Waypoint> b)
{
  double dt = a.back().loc.time + 1 - b.front().loc.time, dlng = a.back().loc.lng - 1.5;
  for(auto& p : b) { p.loc.time += dt;  p.loc.lng += dlng; }
  a.insert(a.end(), b.begin(), b.end());
}

static void testExpected()
{
  auto flat = [](double){ return 100.0; };
  // slow walk (1 m/s) w/ large position error (15 m): moves are only counted every ~15 m, so previous 10 s limit
  //  per move gave ~2/3 of actual moving time
  auto slow = lineTrack(600, 1.0, 15, 2, 5, flat);
  expectRange("slow walk w/ large poserr: moving time", "%.0f s", TrackStats().update(slow).movingTime, 570, 600);
  // walk 300 s, stop 600 s, walk 300 s: position noise during stop exceeds distance threshold every 30 - 70 s and
  //  each such move counts ~10 s (as w/ previous 10 s limit)
  auto walk = lineTrack(300, 1.4, 5, 1, 5, flat, 2);
  appendTrack(walk, lineTrack(600, 0, 5, 1, 5, flat, 3));
  appendTrack(walk, lineTrack(300, 1.4, 5, 1, 5, flat, 4));
  expectRange("walk w/ 10 min stop: moving time", "%.0f s", TrackStats().update(walk).movingTime, 590, 760);

  // hills, 60 m from valley to peak, every 10 min: previously, up to the threshold (sum of altitude errors, or 20 m
  //  if not available) was lost at each end of every climb and descent
  for(float alterr : {5.0f, 0.0f}) {
    auto hills = lineTrack(6000, 1.4, 5, 1, alterr, [](double t){ return 100 - 30*std::cos(2*M_PI*t/600); });
    TrackStats st = TrackStats().update(hills);
    std::string name = fstring("hills w/ alterr %.0f: ", alterr);
    expectRange(name + "ascent", "%.1f m", st.trackAscent, 599, 601);  // 10 cycles of 60 m
    expectRange(name + "descent", "%.1f m", st.trackDescent, -601, -599);
  }
  // climb 100 m in 10 min, 1 hour stop at top (w/ altitude noise), descend: rest of climb up to the peak should get
  //  climb's rate (not include the stop); time for steps during climb is somewhat low (456 s before this change)
  {
    std::mt19937 rng(6);
    std::normal_distribution<double> noise(0, 2);
    auto pts = lineTrack(5400, 1.0, 5, 1, 5, [&](double t){
      return noise(rng) + (t < 600 ? 100 + t/6 : t < 4200 ? 200 : t < 4800 ? 200 - (t - 4200)/6 : 100); });
    TrackStats st = TrackStats().update(pts);
    expectRange("climb, stop, descend: ascent", "%.1f m", st.trackAscent, 98, 110);
    expectRange("climb, stop, descend: ascent time", "%.0f s", st.ascentTime, 440, 700);
  }
  // flat w/ altitude noise (std dev 2 m, alterr 5 m)
  {
    std::mt19937 rng(5);
    std::normal_distribution<double> noise(0, 2);
    auto pts = lineTrack(1800, 1.4, 5, 1, 5, [&](double){ return 100 + noise(rng); });
    expectRange("flat w/ altitude noise: ascent", "%.1f m", TrackStats().update(pts).trackAscent, 0, 15);
  }
}

int main(int argc, char* argv[])
{
  testExpected();

  // edge cases
  testTrack("empty", {}, true, false);
  testTrack("single point", synthTrack(1, 1, false), true, false);
  testTrack("two points", synthTrack(2, 2, false), true, false);

  // synthetic tracks
  for(unsigned seed = 10; seed < 14; ++seed) {
    testTrack(fstring("synth %u", seed), synthTrack(seed, 3000, false), true, false);
    testTrack(fstring("synth %u w/ speed", seed), synthTrack(seed, 3000, true), true, true);
    testTrack(fstring("synth %u no errors", seed), synthTrack(seed, 1000, false, false), true, false);
    testTrack(fstring("synth %u route", seed), synthTrack(seed, 1000, false), false, false);
    // recent ascent/descent (as for recording)
    testTrack(fstring("synth %u window", seed), synthTrack(seed, 3000, false), true, false, 600);
    testTrack(fstring("synth %u w/ speed window", seed), synthTrack(seed, 3000, true), true, true, 600);
  }

  // movingTimeGps now only uses GPS speed (hasSpeed); previously, speeds estimated by an earlier updateStats()
  //  call for a track w/o GPS speed were counted
  {
    ++ncheck;
    std::vector<Waypoint> pts = synthTrack(20, 500, false);
    TrackStats(true, false).update(pts);  // sets estimated speeds
    if(TrackStats(true, false).update(pts).movingTimeGps != 0) {
      ++nfail;
      fprintf(stderr, "FAIL movingTimeGps should be 0 for track w/o GPS speed\n");
    }
  }

  // GPX files
  for(int ii = 1; ii < argc; ++ii) {
    GpxFile gpx;
    gpx.filename = argv[ii];
    if(!loadGPX(&gpx)) {
      ++nfail;
      fprintf(stderr, "FAIL error loading %s\n", argv[ii]);
      continue;
    }
    std::string base = FSPath(argv[ii]).fileName();
    for(size_t jj = 0; jj < gpx.tracks.size(); ++jj)
      testTrack(fstring("%s trk %d", base.c_str(), int(jj)), gpx.tracks[jj].pts, true, gpx.hasSpeed);
    for(size_t jj = 0; jj < gpx.routes.size(); ++jj)
      testTrack(fstring("%s rte %d", base.c_str(), int(jj)), gpx.routes[jj].pts, false, gpx.hasSpeed);
  }

  fprintf(stderr, "%s: %d of %d checks failed\n", nfail ? "FAILED" : "PASSED", nfail, ncheck);
  return nfail ? 1 : 0;
}
