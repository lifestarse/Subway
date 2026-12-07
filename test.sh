#!/bin/bash
# Offline planner scenarios (no phone needed).
set -e
cd "$(dirname "$0")"
gcc -Wall -O2 -o /tmp/planner_test planner.c planner_test.c
/tmp/planner_test
