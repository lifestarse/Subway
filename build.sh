#!/bin/bash
# Builds the planner (freestanding .so), embeds it into planner_bin.ts and compiles the Frida agent to bot.js.
set -e
cd "$(dirname "$0")"
gcc -O2 -shared -fPIC -nostdlib -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns \
    -Wl,--hash-style=both -o planner.so planner.c
# the world-reading layer (sense.c), same flags: no libc, no static data, no relocations
gcc -O2 -shared -fPIC -nostdlib -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns \
    -Wl,--hash-style=both -o sense.so sense.c
base64 -w0 planner.so > planner.b64
base64 -w0 sense.so > sense.b64
python3 - <<'EOF'
import json
so = open("planner.b64").read().strip()
c = open("planner.c").read()
sense = open("sense.b64").read().strip()
open("planner_bin.ts", "w").write("// generated\nexport const PLANNER_SO = %s;\nexport const PLANNER_C = %s;\nexport const SENSE_SO = %s;\n" % (json.dumps(so), json.dumps(c), json.dumps(sense)))
EOF
npx frida-compile bot.ts -o bot.js.new
mv bot.js.new bot.js
echo "built bot.js"
