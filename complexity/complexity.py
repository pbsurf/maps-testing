#!/usr/bin/env python3
"""Rough code complexity summary for a fixed set of source files (default: tangram tile loading).

Reports, for comparing a refactor before/after:
- per file set: NLOC, functions, summed and max cyclomatic complexity (CCN), functions w/ CCN > 10, max nesting
- top functions by CCN
- state: per class/struct, fields (non-static data members), flags (bool / atomic<bool> fields), containers
  (fields of container type) and shared refs (shared_ptr / weak_ptr fields)

Needs lizard (`pip install lizard`). Run from the explore root, or pass --root.
  complexity.py [--root DIR] [--json OUT] [--top N] [files/globs ...]
  complexity.py compare A.json B.json
"""

import argparse, glob, json, os, re, sys

# fixed file set (globs, so new files in these directories are counted)
DEFAULT_GLOBS = [
  "tangram-es/core/src/tile/*.cpp", "tangram-es/core/src/tile/*.h",
  "tangram-es/core/src/data/*.cpp", "tangram-es/core/src/data/*.h",
  "tangram-es/core/include/tangram/tile/*.h", "tangram-es/core/include/tangram/data/*.h",
]

CONTAINER_RE = re.compile(r"\b(vector|map|set|deque|list|unordered_\w+|array|fastmap|multimap|multiset|queue)\s*<")
FLAG_RE = re.compile(r"^(mutable\s+)?(std::)?(atomic\s*<\s*bool\s*>|bool)(?!\w)")
SHARED_RE = re.compile(r"\b(shared_ptr|weak_ptr)\s*<")


def strip_code(src):
  """remove comments, string/char literals and preprocessor lines"""
  src = re.sub(r"//[^\n]*|/\*.*?\*/", " ", src, flags=re.S)
  src = re.sub(r'R"(\w*)\(.*?\)\1"', '""', src, flags=re.S)
  src = re.sub(r'"(\\.|[^"\\])*"', '""', src)
  src = re.sub(r"'(\\.|[^'\\])*'", "''", src)
  return re.sub(r"^\s*#.*$", " ", src, flags=re.M)


def strip_templates(s):
  """remove <...> template argument lists (nested)"""
  prev = None
  while prev != s:
    prev = s
    s = re.sub(r"<[^<>;{}()]*>", "", s)
  return s


def class_bodies(src):
  """yield (name, body) for each class/struct definition, incl. nested ones"""
  for m in re.finditer(r"\b(class|struct)\s+(\w+(?:::\w+)*)\s*(final\s*)?(:[^;{]*)?\{", src):
    start = m.end()
    depth, ii = 1, start
    while ii < len(src) and depth > 0:
      depth += {"{": 1, "}": -1}.get(src[ii], 0)
      ii += 1
    yield m.group(2), src[start:ii-1]


def member_decls(body):
  """top level statements of class body w/ nested blocks removed"""
  out, depth, cur = [], 0, []
  for ch in body:
    if ch == "{":
      depth += 1
    elif ch == "}":
      depth -= 1
      if depth == 0:
        cur.append("{}")  # nested block (function body, nested class, brace init)
        text = "".join(cur)
        if "(" in text.split("=")[0] and "=" not in text:  # function definition: no trailing ';'
          out.append(text.strip())
          cur = []
    elif depth == 0:
      if ch == ";":
        out.append("".join(cur).strip())
        cur = []
      else:
        cur.append(ch)
  return out


def fields(body):
  res = []
  for decl in member_decls(body):
    decl = re.sub(r"\b(public|protected|private)\s*:", " ", decl).strip()
    decl = re.sub(r"\s+", " ", decl)
    if not decl or re.match(r"((const|constexpr|inline)\s+)*(using|typedef|friend|enum|static|template|class|struct|union)\b", decl):
      continue
    if re.search(r"\boperator\b", decl): continue
    head = strip_templates(re.split(r"=|\{\}", decl)[0])
    if "(" in head and not re.search(r"\(\s*\*", head):  # method (but not function pointer)
      continue
    if decl.endswith("{}") and "(" in decl and "=" not in decl: continue  # inline method
    res.append(decl)
  return res


def analyze_state(paths):
  classes = {}
  for path in paths:
    src = strip_code(open(path, errors="replace").read())
    for name, body in class_bodies(src):
      flds = fields(body)
      if not flds: continue
      key = name
      if key in classes: key = f"{name} ({os.path.basename(path)})"
      flags = [f for f in flds if FLAG_RE.match(f)]
      conts = [f for f in flds if CONTAINER_RE.search(f)]
      shared = [f for f in flds if SHARED_RE.search(f) and not CONTAINER_RE.search(f)]
      classes[key] = {"file": os.path.basename(path), "fields": len(flds), "flags": len(flags),
                      "containers": len(conts), "shared": len(shared)}
  return classes


def analyze(paths, top):
  import lizard
  an = lizard.FileAnalyzer(lizard.get_extensions(["ns"]))
  funcs, nloc = [], 0
  for path in paths:
    res = an(path)
    nloc += res.nloc
    for f in res.function_list:
      funcs.append({"name": f.name, "file": os.path.basename(path), "line": f.start_line, "nloc": f.nloc,
                    "ccn": f.cyclomatic_complexity, "nesting": f.max_nested_structures})
  funcs.sort(key=lambda f: -f["ccn"])
  state = analyze_state(paths)
  summary = {
    "files": len(paths), "nloc": nloc, "functions": len(funcs),
    "ccn_sum": sum(f["ccn"] for f in funcs), "ccn_max": funcs[0]["ccn"] if funcs else 0,
    "ccn_gt10": sum(1 for f in funcs if f["ccn"] > 10),
    "nesting_max": max((f["nesting"] for f in funcs), default=0),
    "classes": len(state),
    "fields": sum(c["fields"] for c in state.values()), "flags": sum(c["flags"] for c in state.values()),
    "containers": sum(c["containers"] for c in state.values()),
    "shared": sum(c["shared"] for c in state.values()),
  }
  return {"summary": summary, "top": funcs[:top], "classes": state, "paths": paths}


def report(r):
  s = r["summary"]
  print("files %(files)d  NLOC %(nloc)d  functions %(functions)d  CCN sum %(ccn_sum)d  max %(ccn_max)d  "
        ">10: %(ccn_gt10)d  max nesting %(nesting_max)d" % s)
  print("state: %(classes)d classes w/ fields; fields %(fields)d  flags %(flags)d  containers %(containers)d  "
        "shared refs %(shared)d" % s)
  print("\n  CCN  NLOC  nest  function")
  for f in r["top"]:
    print("%5d %5d %5d  %s (%s:%d)" % (f["ccn"], f["nloc"], f["nesting"], f["name"], f["file"], f["line"]))
  print("\nfields flags cont shared  class")
  for name, c in sorted(r["classes"].items(), key=lambda kv: -kv[1]["fields"]):
    print("%6d %5d %4d %6d  %s (%s)" % (c["fields"], c["flags"], c["containers"], c["shared"], name, c["file"]))


def compare(a, b):
  sa, sb = a["summary"], b["summary"]
  print("%-12s %8s %8s %8s" % ("", "A", "B", "B-A"))
  for k in sa:
    print("%-12s %8d %8d %+8d" % (k, sa[k], sb.get(k, 0), sb.get(k, 0) - sa[k]))
  print("\nclasses (fields/flags/containers/shared refs):")
  for name in sorted(set(a["classes"]) | set(b["classes"])):
    ca, cb = a["classes"].get(name), b["classes"].get(name)
    fmt = lambda c: "-" if not c else "%d/%d/%d/%d" % (c["fields"], c["flags"], c["containers"], c["shared"])
    if fmt(ca) != fmt(cb): print("  %-40s %12s -> %s" % (name, fmt(ca), fmt(cb)))
  fa = {f["name"]: f["ccn"] for f in a["top"]}
  fb = {f["name"]: f["ccn"] for f in b["top"]}
  print("\ntop functions by CCN (A -> B):")
  for name in sorted(set(fa) | set(fb), key=lambda n: -max(fa.get(n, 0), fb.get(n, 0))):
    print("  %-60s %4s -> %s" % (name, fa.get(name, "?"), fb.get(name, "?")))


def main():
  if len(sys.argv) > 1 and sys.argv[1] == "compare":
    a, b = (json.load(open(p)) for p in sys.argv[2:4])
    compare(a, b)
    return
  ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
  ap.add_argument("files", nargs="*", help="files or globs (default: tangram tile loading code)")
  ap.add_argument("--root", default=".", help="directory globs are relative to (default: cwd)")
  ap.add_argument("--json", help="also write results to this file (for compare)")
  ap.add_argument("--top", type=int, default=12, help="number of top functions by CCN to list")
  args = ap.parse_args()
  paths = []
  for g in args.files or DEFAULT_GLOBS:
    paths.extend(sorted(glob.glob(os.path.join(args.root, g))))
  if not paths: sys.exit("no files found - run from explore root or pass --root")
  r = analyze(paths, args.top)
  report(r)
  if args.json:
    with open(args.json, "w") as f: json.dump(r, f, indent=1)


if __name__ == "__main__":
  main()
