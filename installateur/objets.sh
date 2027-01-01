#!/bin/bash
# objets.sh : compile le portage SANS le code du jeu (rien de traduit ici), pour les pieces de l'installateur
[ "$MSYSTEM" = MINGW64 ] && command -v ninja >/dev/null && command -v g++ >/dev/null || { M=${MSYS2:-/d/msys64}; [ -d "$M" ] || M=/c/msys64; MSYSTEM=MINGW64 exec "$M/usr/bin/bash.exe" -lc "'$(cd "$(dirname "$0")" && pwd)/objets.sh'"; }
cd "$(dirname "$0")/.."; R=$PWD; D=$PWD/deps; [ -d "$D" ] || D=$PWD/build/steepslopesliders/_deps; [ -d "$D/libchdr" ] && S= || S=-src; mkdir -p work/installateur/gen
python3 - <<'P'
L=["// Generated from game.cfg by satrecomp/tools/gamecfg.py","#pragma once",""]
for l in open('installateur/jeu/steepslopesliders/game.cfg'):
    l=l.strip()
    if l and l[0]!='#' and '=' in l:
        k,v=l.split('=',1); L.append('#define GAME_%s "%s"'%(k.strip().upper(),v.strip()))
open('work/installateur/gen/game_info.h','w',newline='\n').write('\n'.join(L)+'\n')
P
cmake -S satrecomp -B build/public -G Ninja -DCMAKE_BUILD_TYPE=Release -DGAME=steepslopesliders -DGAME_DIR=$R/installateur/jeu/steepslopesliders -DWORK_DIR=$R/work/installateur -DSATRECOMP_REFERENCE=OFF -DCMAKE_CXX_FLAGS="-ffile-prefix-map=$R=." -DCMAKE_C_FLAGS="-ffile-prefix-map=$R=." -DFETCHCONTENT_SOURCE_DIR_SWITCHRES=$D/switchres$S -DFETCHCONTENT_SOURCE_DIR_LIBCHDR=$D/libchdr$S | grep -E "satrecomp:|Error|error"
nice ninja -j5 -C build/public steepslopesliders 2>&1 | tail -3
