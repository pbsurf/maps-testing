// tests for routing plugins (valhalla-osmde.js, brouter.js): route steps passed to addRouteStep() as maneuver
//  keyword + street (keywords checked against default scene's route-icons sprites, named after them); run with `make` (VERBOSE=1 to list steps)
// - fixed cases: small responses written inline
// - live data: data/valhalla-strasbourg.json, data/brouter-strasbourg.json from fetch-data.sh (not committed;
//   skipped if missing); only checks that hold for any route are applied

// "Route to Campus Centre" test route (HANDOFF-routesteps.md); BRouter car-fast can't reach the end, so use bike
const WAYPTS = [[7.7449965, 48.5927711], [7.7528269, 48.5891878], [7.7505144, 48.5898283], [7.7652740, 48.5797126]];

// sprite names in route-icons.svg (= maneuver keywords)
const svg = readFile("../../assets/scenes/img/route-icons.svg");
var sprites = {}, re = /<svg id="([^"]+)"/g, m;
while((m = re.exec(svg))) { sprites[m[1]] = true; }
check(sprites.start && sprites.arrive && sprites.sharp_right, "route-icons.svg sprites not found");

function routeSteps() {
  return appCalls.filter(function(c) { return c[0] == "addRouteStep"; })
      .map(function(c) { return {instr: c[1], idx: c[2], turn: c[3], street: c[4]}; });
}

// checks that hold for any route
function checkSteps(name, steps, npts) {
  check(steps.length > 0, name + ": no steps");
  for(var ii = 0; ii < steps.length; ii++) {
    const s = steps[ii];
    if(verbose) { print(name + " [" + s.idx + "] " + s.turn + " | " + s.street + " | " + s.instr); }
    check(sprites[s.turn], name + ": no sprite for turn '" + s.turn + "'");
    check(s.idx >= 0 && s.idx < npts, name + ": step index " + s.idx + " out of range (" + npts + " pts)");
    check(typeof s.street == "string" && typeof s.instr == "string", name + ": street, instr not strings");
    check(ii == 0 || s.idx >= steps[ii-1].idx, name + ": steps out of order");
  }
  check(steps[0].turn == "start" && steps[0].idx == 0, name + ": first step not start at 0");
  check(steps[steps.length-1].turn == "arrive", name + ": last step not arrive");
}

function liveFile(f) { try { readFile(f); return f; } catch(e) { return null; } }

// Valhalla fixed case
function vman(type, idx, names, extra) {
  var m = {type: type, begin_shape_index: idx, instruction: "instr " + type};
  if(names) { m.street_names = names; }
  for(var k in extra) { m[k] = extra[k]; }
  return m;
}
const vmans = [
  vman(1, 0, ["Rue A"]), vman(8, 3, ["Rue A"]), vman(10, 5, ["Rue B"]), vman(16, 7, ["Rue C"]),
  vman(24, 9, ["A 4"]), vman(26, 11, ["Place X"], {roundabout_exit_count: 2}), vman(27, 12, ["Rue D"]),
  vman(13, 14, ["Rue D"]), vman(21, 15, null), vman(31, 16, ["Tram"]), vman(4, 18, null, {instruction: ""})
];
const vexpect = [
  [0, "start", "Rue A"], [5, "right", "Rue B"], [7, "slight_left", "Rue C"], [9, "keep_left", "A 4"],
  [11, "roundabout", "Exit 2: Rue D"], [14, "uturn", "Rue D"], [15, "slight_left", ""], [18, "arrive", "destination"]
];
httpResponses = {"valhalla1.openstreetmap.de/route": {trip: {legs: [{shape: "x", elevation: [], summary: {time: 60},
    maneuvers: vmans}]}}};
appCalls = [];
valhallaOsmde("drive", WAYPTS);
runRequests();
var steps = routeSteps();
check(steps.length == vexpect.length, "valhalla: expected " + vexpect.length + " steps, got " + steps.length);
for(var ii = 0; ii < Math.min(steps.length, vexpect.length); ii++) {
  const e = vexpect[ii], s = steps[ii];
  check(s.idx == e[0] && s.turn == e[1] && s.street == e[2],
      "valhalla step " + ii + ": got [" + [s.idx, s.turn, s.street] + "], expected [" + e + "]");
}
check(steps[0].instr == "instr 1", "valhalla: instruction not passed through");
checkSteps("valhalla fixed", steps, 20);

// BRouter fixed case
const bcoords = [];
for(var ii = 0; ii < 20; ii++) { bcoords.push([7.75 + ii*0.001, 48.58, 140]); }
const bhints = [[2, 1, 0, 10, 0], [4, 2, 0, 10, -90], [6, 6, 0, 10, 30], [8, 13, 3, 10, 0], [10, 12, 0, 10, 0],
                [12, 15, 0, 10, 180], [14, 18, 0, 10, 20], [16, 9, 0, 10, 2]];
const bexpect = [[0, "start", ""], [4, "left", ""], [6, "slight_right", ""], [8, "roundabout", "Exit 3"],
                 [12, "uturn", ""], [14, "slight_right", ""], [16, "keep_right", ""], [19, "arrive", "destination"]];
httpResponses = {"brouter.de/brouter": {type: "FeatureCollection", features: [{type: "Feature",
    properties: {voicehints: bhints, times: bcoords.map(function(c, ii) { return ii*10; })},
    geometry: {type: "LineString", coordinates: bcoords}}]}};
appCalls = [];
routeBRouter("bike", WAYPTS);
runRequests();
steps = routeSteps();
const bpts = appCalls.filter(function(c) { return c[0] == "addRoutePoints"; });
check(bpts.length == 1 && bpts[0][1].length == 20 && bpts[0][2].length == 20, "brouter: addRoutePoints not called w/ coords, times");
check(steps.length == bexpect.length, "brouter: expected " + bexpect.length + " steps, got " + steps.length);
for(var ii = 0; ii < Math.min(steps.length, bexpect.length); ii++) {
  const e = bexpect[ii], s = steps[ii];
  check(s.idx == e[0] && s.turn == e[1] && s.street == e[2],
      "brouter step " + ii + ": got [" + [s.idx, s.turn, s.street] + "], expected [" + e + "]");
}
checkSteps("brouter fixed", steps, 20);

// BRouter error (plain text response)
httpResponses = {};  // stub returns "" for unhandled request
appCalls = [];
routeBRouter("drive", WAYPTS);
runRequests();
check(routeSteps().length == 0, "brouter: steps added on error");

// live data; plugins are called even if files are missing so PRINT_REQUESTS=1 (fetch-data.sh) gets the requests
const vlive = liveFile("data/valhalla-strasbourg.json"), blive = liveFile("data/brouter-strasbourg.json");
httpResponses = vlive ? {"valhalla1.openstreetmap.de/route": vlive} : {};
appCalls = [];
valhallaOsmde("drive", WAYPTS);
runRequests();
if(vlive) {
  const leg = JSON.parse(readFile(vlive)).trip.legs[0];
  const maxIdx = Math.max.apply(null, leg.maneuvers.map(function(m) { return m.begin_shape_index; }));
  checkSteps("valhalla live", routeSteps(), maxIdx + 1);
}
httpResponses = blive ? {"brouter.de/brouter": blive} : {};
appCalls = [];
routeBRouter("bike", WAYPTS);
runRequests();
if(blive) {
  const npts = JSON.parse(readFile(blive)).features[0].geometry.coordinates.length;
  checkSteps("brouter live", routeSteps(), npts);
}
if(!(vlive && blive) && !printRequests) {
  print("skipped live data test: data/valhalla-strasbourg.json or data/brouter-strasbourg.json missing (run ./fetch-data.sh)");
}

if(failures) { throw new Error(failures + " FAILURES"); }
print("all passed");
