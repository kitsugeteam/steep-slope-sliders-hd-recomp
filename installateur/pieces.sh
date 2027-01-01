#!/bin/bash
# pieces.sh : fabrique.exe, la liste d'adresses et les différences des fonds (rien du disque n'y entre)
[ "$MSYSTEM" = MINGW64 ] && command -v g++ >/dev/null || { M=${MSYS2:-/d/msys64}; [ -d "$M" ] || M=/c/msys64; MSYSTEM=MINGW64 exec "$M/usr/bin/bash.exe" -lc "'$(cd "$(dirname "$0")" && pwd)/pieces.sh' $*"; }
cd "$(dirname "$0")/.."; D=$PWD/deps; [ -d "$D" ] || D=$PWD/build/steepslopesliders/_deps; [ -d "$D/libchdr" ] && S= || S=-src; T=work/installateur; K=$T/kit; mkdir -p $K $T/dif; L=$D/libchdr$S; B=build/public/_deps/libchdr-build
printf '1 24 "installateur/ressources/utf8.manifest"\n' | windres -O coff -o $T/utf8.o
compile() { sed "s/@SOMME@/$1/; s/@PISTES@/11/" installateur/outils/fabrique.cpp > $T/fabrique.cpp; g++ -O2 -std=gnu++20 -Isatrecomp/port -Isatrecomp -Isatrecomp/runtime -I$L/include -I$L/deps/lzma-26.02/include $T/fabrique.cpp satrecomp/port/disc_files.cpp satrecomp/port/disc_image.cpp satrecomp/port/bios_sounds.cpp satrecomp/sound/{chip,m68k,state}.cpp $T/utf8.o $B/libchdr-static.a $B/deps/lzma-26.02/libchdr-lzma.a $B/deps/zstd-1.5.7/libzstd.a -lbcrypt -static -lz -s -o $K/fabrique.exe || exit 1; }
compile x; S=$($K/fabrique.exe disque disc/SteepSlopeSliders.cue | tee /dev/stderr | tail -1 | cut -d' ' -f1); compile $S; $K/fabrique.exe disque disc/SteepSlopeSliders.cue; echo "verdict $?"
# (la liste des adresses vient d'une analyse du disque ; sans elle, celle du depot)
if [ -f installateur/adresses.txt ]; then cp installateur/adresses.txt $K/; else awk '$1!~/#/{print $1, length($2)/2}' work/steepslopesliders/blocks.txt | tr -d '\r' > $K/adresses.txt; fi
$K/fabrique.exe code disc/SteepSlopeSliders.cue $K/adresses.txt $T/blocks.txt; echo "code $?"; [ ! -f work/steepslopesliders/blocks.txt ] || tr -d '\r' < work/steepslopesliders/blocks.txt | cmp - $T/blocks.txt && echo "blocs identiques"
