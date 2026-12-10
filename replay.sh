#!/bin/bash
# Replays recorded planner inputs through the current planner.c (no phone needed).
#   ./replay.sh                  the committed corpus (tests/replay_cases.txt), compared with tests/replay_baseline.txt
#   ./replay.sh --update         the same, and the result becomes the new baseline
#   ./replay.sh path/bot.jsonl   the snaps of another log (no baseline to compare with)
# Refresh the corpus from a new log: python3 -I tests/snaps.py cases bot.jsonl > tests/replay_cases.txt
set -e
cd "$(dirname "$0")"
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
gcc -Wall -O2 -o "$tmp/replay" planner.c replay.c
cases=tests/replay_cases.txt; base=tests/replay_baseline.txt
if [ -n "$1" ] && [ "$1" != --update ]; then python3 -I tests/snaps.py cases "$1" > "$tmp/cases.txt"; cases="$tmp/cases.txt"; base=; fi
"$tmp/replay" < "$cases" > "$tmp/out.txt"
tail -n 1 "$tmp/out.txt"
if [ "$1" = --update ]; then cp "$tmp/out.txt" "$base"; echo "baseline written: $base"; exit 0; fi
[ -z "$base" ] && { grep -v '^#' "$tmp/out.txt" | awk '$3 != "alive=200"'; exit 0; }
# per case: survival lost or gained, first action changed (the plan text alone may differ: scores move with any cost change)
python3 -I - "$base" "$tmp/out.txt" <<'EOF'
import re, sys
def load(p):
    r = {}
    for l in open(p):
        if l.startswith('#'): continue
        m = re.match(r'(\S+)\s+act=(\S)\s+alive=(\d+)', l)
        if m: r[m.group(1)] = (m.group(2), int(m.group(3)), l.rstrip())
    return r
a, b = load(sys.argv[1]), load(sys.argv[2])
worse = better = act = 0
for k in a:
    if k not in b: print('missing', k); continue
    (a0, l0, _), (a1, l1, line) = a[k], b[k]
    if (l1 >= 200) != (l0 >= 200) or (l0 < 200 and l1 != l0):
        tag = 'BETTER' if l1 > l0 else 'WORSE'; better += l1 > l0; worse += l1 < l0
        print('%-6s alive %3d -> %3d  %s' % (tag, l0, l1, line))
    elif a0 != a1: act += 1; print('ACT    %s -> %s            %s' % (a0, a1, line))
print('# vs baseline: %d worse, %d better, %d first action changed (of %d)' % (worse, better, act, len(a)))
EOF
