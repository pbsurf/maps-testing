#!/usr/bin/env python3
# generates YAML-ish inputs for gamlfuzz, separated by \x01: fuzzgen.py <seed> <count>
# three styles, in rotation: lines of whole items at varied indents, token soup, lines of 0-3 tokens
import random, sys

random.seed(int(sys.argv[1]))
items = ["a:", "b: c", "x", "'q': 1", "[1, 2]", "{a: b}", "|", ">-", "  text", "# c", "---", "k: v # c", "\"s\"",
         "c: [x,\n  y]", "1.5", "true", ""]
soup = ["a", "b", ":", " ", " ", "\n", "\n", "- ", "  ", "  ", " #c", "#c", "[", "]", "{", "}", ",", "'x'", "\"y\"",
        "|", ">", "---", "1", ": ", ": ", "\n  ", "\n- ", "\n  - ", "-", "?", "\r\n", "\t"]
toks = ["a", "b: ", "c:", "- ", "-", "- - ", "x", "|", "|-", ">", "# c", "[1, 2]", "{p: q}", "\"s\"", "'t'", ":", ",",
        "---", "k: v", "-1", " ", "  ", "   ", "~", "[", "]", "{", "}", "d: |"]

def lines():
    return "\n".join(" " * random.choice([0, 0, 1, 2, 2, 4, 6]) + "- " * random.choice([0, 0, 1, 1, 2])
                     + random.choice(items) for _ in range(random.randint(1, 7)))

def tokenlines():
    return "\n".join(" " * random.choice([0, 0, 0, 1, 2, 2, 4])
                     + "".join(random.choice(toks) for _ in range(random.randint(0, 3)))
                     for _ in range(random.randint(1, 6)))

out = []
for ii in range(int(sys.argv[2])):
    style = ii % 3
    if style == 0: s = lines()
    elif style == 1: s = "".join(random.choice(soup) for _ in range(random.randint(1, 14)))
    else: s = tokenlines()
    out.append(s + (random.choice(["", "\n"]) if style != 1 else ""))
sys.stdout.write("\x01".join(out))
