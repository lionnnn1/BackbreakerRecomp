#!/bin/bash
# Downloads Microsoft's Visual C++ runtime redistributable DLLs (Microsoft.VC143.CRT, x64) for the Windows
# package, from the same Visual Studio package list xwin uses (run xwin first, see docs/building.md; you
# accepted Microsoft's licence there). Result: toolchains/vcredist/Contents/VC/Redist/MSVC/<ver>/x64/.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CACHE="$ROOT/toolchains/xwin-cache/dl"
URL=$(python3 - "$CACHE" <<'EOF'
import glob, json, sys
best = None
for f in glob.glob(sys.argv[1] + '/*.vsman'):
    try:
        d = json.load(open(f))
    except Exception:
        continue
    for p in d.get('packages', []):
        i = p.get('id', '')
        if i.startswith('Microsoft.VC.') and i.endswith('.CRT.Redist.X64.base'):
            v = tuple(int(x) for x in p['version'].split('.'))
            if best is None or v > best[0]:
                best = (v, p['payloads'][0]['url'])
print(best[1] if best else '')
EOF
)
[ -n "$URL" ] || { echo "no VC++ redist package found in $CACHE (run xwin splat first)"; exit 1; }
mkdir -p "$ROOT/toolchains/vcredist"
cd "$ROOT/toolchains/vcredist"
curl -fsSL -o redist.vsix "$URL"
bsdtar -xf redist.vsix
ls -d Contents/VC/Redist/MSVC/*/x64/Microsoft.VC143.CRT
