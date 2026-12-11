#!/bin/bash
# Replays recorded planner inputs through the current planner.c (no phone needed).
#   ./replay.sh                  the committed corpus (tests/replay_cases.txt), compared with the baselines below
#   ./replay.sh --update         the same, and the results become the new baselines
#   ./replay.sh path/bot.jsonl   the snaps of another log (no baseline to compare with)
# Refresh the corpus from a new log: python3 -I tests/snaps.py cases bot.jsonl > tests/replay_cases.txt
# The corpus runs three times: as logged (snaps older than format 57 carry no margins: st[55] = st[56] = 0), with the margins the bot
# always sends now (st[55] 1, st[56] 1: tests/replay_baseline_live.txt) and with the wider slack it sends after a lost frame or while no
# board can be called (st[55] 2: tests/replay_baseline_slack2.txt), so that the live configuration is regression-tested too
set -e
log=; if [ -n "$1" ] && [ "$1" != --update ]; then log=$(realpath "$1"); fi   # before the cd: a relative path is the caller's
cd "$(dirname "$0")"
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
gcc -Wall -O2 -o "$tmp/replay" planner.c replay.c
cases=tests/replay_cases.txt
if [ -n "$log" ]; then
    python3 -I tests/snaps.py cases "$log" > "$tmp/cases.txt"
    "$tmp/replay" < "$tmp/cases.txt" > "$tmp/out.txt"; tail -n 1 "$tmp/out.txt"
    grep -v '^#' "$tmp/out.txt" | awk '$3 != "alive=200"'; exit 0
fi
rc=0
for cfg in "logged::tests/replay_baseline.txt" "live:1 1:tests/replay_baseline_live.txt" "slack2:2 1:tests/replay_baseline_slack2.txt"; do
    name=${cfg%%:*}; rest=${cfg#*:}; args=${rest%%:*}; base=${rest#*:}
    # shellcheck disable=SC2086
    "$tmp/replay" $args < "$cases" > "$tmp/out_$name.txt"
    echo "== $name (st[55] st[56] = ${args:-as logged}): $(tail -n 1 "$tmp/out_$name.txt")"
    if [ "$1" = --update ]; then cp "$tmp/out_$name.txt" "$base"; echo "baseline written: $base"; continue; fi
    [ -f "$base" ] || { echo "no baseline $base (run ./replay.sh --update)"; rc=1; continue; }
    # per case: survival lost or gained, first action changed (the plan text alone may differ: scores move with any cost change)
    python3 -I - "$base" "$tmp/out_$name.txt" <<'EOF' || rc=1
import re, sys
def load(p):
    r = {}
    for l in open(p):
        if l.startswith('#'): continue
        m = re.match(r'(\S+)\s+act=(\S)\s+alive=(\d+)', l); fk = re.search(r' fork=(\d+)', l)
        if m: r[m.group(1)] = (m.group(2), int(m.group(3)), l.rstrip(), int(fk.group(1)) if fk else 0)
    return r
a, b = load(sys.argv[1]), load(sys.argv[2])
worse = better = act = fork = missing = 0
for k in a:
    if k not in b: print('missing', k); missing += 1; continue
    (a0, l0, _, f0), (a1, l1, line, f1) = a[k], b[k]
    if (l1 >= 200) != (l0 >= 200) or (l0 < 200 and l1 != l0):
        tag = 'BETTER' if l1 > l0 else 'WORSE'; better += l1 > l0; worse += l1 < l0
        print('%-6s alive %3d -> %3d  %s' % (tag, l0, l1, line))
    elif a0 != a1: act += 1; print('ACT    %s -> %s            %s' % (a0, a1, line))
    if f0 != f1: fork += 1; print('FORK   %d -> %d            %s' % (f0, f1, line))   # planner.c out[48]: dead-branch roof-end forks on the plan (report R7)
print('# vs baseline: %d worse, %d better, %d first action changed, %d dead-branch fork count changed, %d missing (of %d)' % (worse, better, act, fork, missing, len(a)))
sys.exit(1 if worse or missing or fork else 0)   # replay.sh exits 1: survival lost, a case gone or a fork count changed
EOF
done
exit $rc
