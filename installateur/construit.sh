#!/bin/bash
# construit.sh [empreinte] : Essai.exe, et avec l'empreinte du jeu construit, l'installateur à distribuer
cd "$(dirname "$0")"; CSC=$(ls -d "/c/Program Files/dotnet/sdk/"*/Roslyn/bincore/csc.dll | sort -V | tail -1); F='C:\Windows\Microsoft.NET\Framework64\v4.0.30319'; W='..\work\installateur\res'; mkdir -p ../work/installateur/sortie sortie
sed "s/@EMPREINTE@/${1:-x}/" src/Jeu.cs > ../work/installateur/Jeu.cs
RS=""; for n in pieces.lzma fonds.bin fabrique.exe licences.txt; do RS="$RS /res:$W\\$n,$n"; done; for n in jaquette.jpg equipe.png icone.ico; do RS="$RS /res:ressources\\$n,$n"; done
for n in curseur valider ecran_ouvre menu_apparait question sortie_enregistre annuler; do RS="$RS /res:ressources\\menu_sounds\\$n.wav,$n.wav"; done
c() { MSYS2_ARG_CONV_EXCL='*' dotnet "$(cygpath -m "$CSC")" /nologo /noconfig /nostdlib /optimize /deterministic /langversion:7.3 /platform:x64 "/lib:$F" /r:mscorlib.dll /r:System.dll /r:System.Core.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll /win32icon:ressources\\icone.ico $RS "$@" ../work/installateur/Jeu.cs src/Lzma.cs src/Outils.cs src/Moteur.cs src/Fenetre.cs; }
[ -n "$PORTABLE" ] || c /define:ESSAI /t:exe '/out:..\work\installateur\sortie\Essai.exe' src/Essai.cs || exit 1
# PORTABLE=1 : la version portable seulement (un zip, pour RecompLauncher), sans refaire l'installateur
if [ -n "$PORTABLE" ]; then mkdir -p ../work/installateur/portable; c /t:winexe '/out:..\work\installateur\portable\SteepSlopeSlidersHD.exe' src/Portable.cs; exit; fi
[ -n "$1" ] && c /t:winexe '/out:sortie\SteepSlopeSlidersHD-Setup.exe' src/Programme.cs; ls -la ../work/installateur/sortie sortie | grep exe
