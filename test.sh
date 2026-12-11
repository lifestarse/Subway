#!/bin/bash
# Offline planner scenarios (no phone needed).
set -e
cd "$(dirname "$0")"
gcc -Wall -O2 -DPLANNER_CHECK -o /tmp/planner_test planner.c planner_test.c
/tmp/planner_test
# The world-reading layer (sense.c): logic and table-overflow checks against a fake game, then bot.ts's own code
# (tests/sense_ref.js) on the same 2000-frame world, compared frame by frame with sense.c
d=$(mktemp -d); trap 'rm -rf "$d"' EXIT
gcc -Wall -O2 -o "$d/sense_test" tests/sense_test.c -lm
gcc -Wall -O2 -DSN_SMALL -o "$d/sense_test_small" tests/sense_test.c -lm
rc=0
"$d/sense_test" "$d/world.json" "$d/c_out.jsonl" || rc=1
"$d/sense_test_small" || rc=1
if [ -s "$d/c_out.jsonl" ]; then node tests/sense_ref.js "$d/world.json" "$d/c_out.jsonl" || rc=1; else echo "sense_ref: no C output"; rc=1; fi
exit $rc
