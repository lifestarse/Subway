#!/bin/bash
# Replays recorded planner inputs through the current planner.c (no phone needed).
#   ./replay.sh                  the committed corpora, each compared with its baselines below
#   ./replay.sh --update         the same, and the results become the new baselines
#   ./replay.sh path/bot.jsonl   the snaps of another log (no baseline to compare with)
# The corpora: tests/replay_cases.txt (the run of 2026-12-09: python3 -I tests/snaps.py cases logs/bot-20261209.jsonl),
# tests/replay_cases_live1.txt (the first live run, logs/bot-20261211-live1.jsonl; its baselines are tests/replay_baseline_live1*.txt) and
# tests/replay_cases_rails.txt (ramp side rails and coming onto a ramp from the side, the long run of 2026-12-11: the snaps of f471451 and
# synthetic scenes for the stumbles f84690 and f642371, which logged no snap; baselines tests/replay_baseline_rails*.txt).
# Another log's snaps become a corpus the same way: add it to the list below and run --update
# Each corpus runs three times: as logged (snaps older than format 57 carry no margins: st[55] = st[56] = 0), with the margins the bot
# always sends now (st[55] 1, st[56] 1: tests/replay_baseline[_live1]_live.txt) and with the wider slack it sends after a lost frame or while no
# board can be called (st[55] 2: tests/replay_baseline[_live1]_slack2.txt), so that the live configuration is regression-tested too.
# Exit 1 if any corpus in any configuration has a WORSE, a missing case or a changed fork count; in a strict corpus (rails: built for the
# stumbles it holds) also a changed first action, or a changed stumble count (stum=, planner.c out[47]) on a case that lives either way.
# STUM lines are printed for every corpus
set -e
log=; if [ -n "$1" ] && [ "$1" != --update ]; then log=$(realpath "$1"); fi   # before the cd: a relative path is the caller's
cd "$(dirname "$0")"
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
gcc -Wall -O2 -DPLANNER_CHECK -o "$tmp/replay" planner.c replay.c   # PLANNER_CHECK: the prefilter is checked against the filters (exit 3 if out of step)
if [ -n "$log" ]; then
    python3 -I tests/snaps.py cases "$log" > "$tmp/cases.txt"
    "$tmp/replay" < "$tmp/cases.txt" > "$tmp/out.txt"; tail -n 1 "$tmp/out.txt"
    grep -v '^#' "$tmp/out.txt" | awk '$3 != "alive=200"'; exit 0
fi
rc=0
for corpus in "main:tests/replay_cases.txt:tests/replay_baseline:" "live1:tests/replay_cases_live1.txt:tests/replay_baseline_live1:" "rails:tests/replay_cases_rails.txt:tests/replay_baseline_rails:strict"; do
IFS=: read -r cname cases bpre strict <<< "$corpus"
echo "# corpus $cname ($cases)"
for cfg in "logged::" "live:1 1:_live" "slack2:2 1:_slack2"; do
    name=${cfg%%:*}; rest=${cfg#*:}; args=${rest%%:*}; base=$bpre${rest#*:}.txt
    # shellcheck disable=SC2086
    "$tmp/replay" $args < "$cases" > "$tmp/out_${cname}_$name.txt"
    echo "== $cname $name (st[55] st[56] = ${args:-as logged}): $(tail -n 1 "$tmp/out_${cname}_$name.txt")"
    if [ "$1" = --update ]; then cp "$tmp/out_${cname}_$name.txt" "$base"; echo "baseline written: $base"; continue; fi
    [ -f "$base" ] || { echo "no baseline $base (run ./replay.sh --update)"; rc=1; continue; }
    # per case: survival lost or gained, first action changed (the plan text alone may differ: scores move with any cost change)
    python3 -I - "$base" "$tmp/out_${cname}_$name.txt" "$strict" <<'EOF' || rc=1
import re, sys
def load(p):
    r = {}
    for l in open(p):
        if l.startswith('#'): continue
        m = re.match(r'(\S+)\s+act=(\S)\s+alive=(\d+)', l); fk = re.search(r' fork=(\d+)', l); sm = re.search(r' stum=(\d+)', l)
        if m: r[m.group(1)] = (m.group(2), int(m.group(3)), l.rstrip(), int(fk.group(1)) if fk else 0, int(sm.group(1)) if sm else 0)
    return r
a, b = load(sys.argv[1]), load(sys.argv[2]); strict = len(sys.argv) > 3 and sys.argv[3] == 'strict'
worse = better = act = fork = missing = stm = 0
for k in a:
    if k not in b: print('missing', k); missing += 1; continue
    (a0, l0, _, f0, s0), (a1, l1, line, f1, s1) = a[k], b[k]
    if (l1 >= 200) != (l0 >= 200) or (l0 < 200 and l1 != l0):
        tag = 'BETTER' if l1 > l0 else 'WORSE'; better += l1 > l0; worse += l1 < l0
        print('%-6s alive %3d -> %3d  %s' % (tag, l0, l1, line))
    elif a0 != a1: act += 1; print('ACT    %s -> %s            %s' % (a0, a1, line))
    if f0 != f1: fork += 1; print('FORK   %d -> %d            %s' % (f0, f1, line))   # planner.c out[48]: dead-branch roof-end forks on the plan (report R7)
    if l0 >= 200 and l1 >= 200 and s0 != s1: stm += 1; print('STUM   %d -> %d            %s' % (s0, s1, line))   # a stumble gained or lost on a plan that lives
print('# vs baseline: %d worse, %d better, %d first action changed, %d dead-branch fork count changed, %d stumble count changed, %d missing (of %d)%s' % (worse, better, act, fork, stm, missing, len(a), ' [strict]' if strict else ''))
sys.exit(1 if worse or missing or fork or (strict and (act or stm)) else 0)   # replay.sh exits 1: survival lost, a case gone or a fork count changed; strict: also a first action or a stumble count
EOF
done
done
exit $rc
