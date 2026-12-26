#!/bin/sh
# Monta o zip do release, SEM dados do jogo (roda no WSL, depois de sh tools/oot-build.sh):
#   sh tools/oot-release.sh 1.0.0
#
# 1. copia o executavel do build ARM, tira a depuracao e marca como "release" (port/romdata.c)
# 2. faz um cartucho (oot.cart) com a ROM americana 1.1 e o mapa de conversao deste build, como o jogo faz no aparelho
# 3. tools/oot-romdata.c: acha no executavel os dados que vem da ROM (regioes do mapa da ligacao,
#    tools/oot-romdata-regioes.py), zera e escreve a receita oot_dados.rcp (de onde vem cada pedaco no cartucho);
#    confere refazendo tudo
# 4. pasta do cartao SD (tools/oot-package.sh) com a receita, idiomas/pt.oot, texturas_hd.pak so com a logo e a
#    imagem do atalho; zip na Area de Trabalho, com o relatorio
#
# Precisa: ~/fallout-miyoo/oot-arm (build com oot_headless.map), a ROM americana 1.1 (em ~/fallout-miyoo/oot-i386 ou o
# .zip na Area de Trabalho), ~/fallout-miyoo/oot-arm/texturas_hd.pak (copiado do aparelho) e
# a imagem do atalho em dist/ (dist/Zelda - Ocarina of Time.png, no repositorio).
VER=$1
[ -n "$VER" ] || { echo "uso: sh tools/oot-release.sh VERSAO (ex.: 1.0.0)"; exit 1; }
ROOT=${ROOT:-$HOME/fallout-miyoo}
OUT=${OUT:-$ROOT/oot-arm}
PORT="$(cd "$(dirname "$0")/.." && pwd)"
TC=${TC:-$ROOT/miyoomini-toolchain/bin/arm-linux-gnueabihf}
DESK=${DESK:-/mnt/c/Users/Régis/Desktop}
W=$OUT/release
rm -rf "$W" && mkdir -p "$W" || exit 1

[ "$(cat "$OUT/link.status" 2>/dev/null)" = 0 ] || { echo "ERRO: compile antes (sh tools/oot-build.sh)"; exit 1; }
[ -f "$OUT/oot_headless.map" ] || { echo "ERRO: falta $OUT/oot_headless.map (compile de novo com o oot-build.sh novo)"; exit 1; }
[ -f "$OUT/texturas_hd.pak" ] || { echo "ERRO: falta $OUT/texturas_hd.pak (copie do aparelho)"; exit 1; }
IMG="$PORT/dist/Zelda - Ocarina of Time.png"
[ -f "$IMG" ] || { echo "ERRO: falta $IMG"; exit 1; }

# passos 1 a 3 para uma versao: fazer PASTA_DO_BUILD ROM SUFIXO REVISAO ("" 1 = USA 1.1 -> oot, oot_dados.rcp; "12" 2 =
# USA 1.2 -> oot12, oot12_dados.rcp)
fazer() {
    B=$1
    ROMV=$2
    S=$3
    REV=$4
    echo "[1/5] executavel${S:+ (USA 1.$REV)}"
    "$TC-objcopy" --strip-debug "$B/oot_headless" "$W/oot${S}_full" || return 1
    python3 - "$W/oot${S}_full" <<'PY' || return 1
import sys
p = sys.argv[1]
d = bytearray(open(p, "rb").read())
n = d.count(b"OOTDEV1\0")
if n != 1:
    sys.exit("ERRO: marca OOTDEV1 achada %d vezes" % n)
i = d.find(b"OOTDEV1\0")
d[i:i + 8] = b"OOTREL1\0"
open(p, "wb").write(d)
PY
    echo "[2/5] cartucho de referencia${S:+ (USA 1.$REV)}"
    DS=$("$TC-nm" "$B/oot_headless" | awk '$3=="_dmadataSegmentRomStart"{print $1}')
    DE=$("$TC-nm" "$B/oot_headless" | awk '$3=="_dmadataSegmentRomEnd"{print $1}')
    gcc -O2 -no-pie -DPORT_OOT_REV=$REV -I"$PORT/port" "$PORT/tools/mkcart_main.c" "$PORT/port/cart_build.c" \
        "$PORT/port/swapmap.c" "$PORT/port/inflate.c" -Wl,--defsym,_dmadataSegmentRomStart=0x$DS \
        -Wl,--defsym,_dmadataSegmentRomEnd=0x$DE -o "$W/mkcart$S" || return 1
    "$W/mkcart$S" "$ROMV" "$W/oot$S.cart" "$B/oot_swapmap.bin" 2> "$W/mkcart$S.log" || { tail -3 "$W/mkcart$S.log"; return 1; }
    echo "[3/5] dados do jogo -> receita${S:+ (USA 1.$REV)}"
    python3 "$PORT/tools/oot-romdata-regioes.py" "$B/oot_headless.map" "$W/oot${S}_full" > "$W/regioes$S.txt" || return 1
    gcc -O2 -o "$W/oot-romdata" "$PORT/tools/oot-romdata.c" || return 1
    "$W/oot-romdata" make "$W/oot$S.cart" "$W/oot${S}_full" "$W/regioes$S.txt" "$W/oot${S}_dados.rcp" "$W/oot$S" \
        "$W/relatorio$S.txt" || return 1
}

ROM=$(ls "$ROOT"/oot-i386/*.n64 "$ROOT"/oot-i386/*.z64 "$ROOT"/oot-i386/*.v64 2>/dev/null | head -1)
if [ -z "$ROM" ]; then
    ZIP="$DESK/Legend of Zelda, The - Ocarina of Time (USA) (Rev A).zip"
    [ -f "$ZIP" ] || { echo "ERRO: nao achei a ROM americana 1.1"; exit 1; }
    python3 - "$ZIP" "$W/rom.n64" <<'PY' || exit 1
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
n = [i for i in z.namelist() if i.lower().endswith((".n64", ".z64", ".v64"))][0]
open(sys.argv[2], "wb").write(z.read(n))
PY
    ROM="$W/rom.n64"
fi
fazer "$OUT" "$ROM" "" 1 || exit 1

# USA 1.2 (se compilada: VERSION=ntsc-1.2 sh tools/oot-build.sh); a ROM e a que o decomp usou
OUT12=${OUT12:-$ROOT/oot-arm-12}
ROM12=${ROM12:-$ROOT/oot/baseroms/ntsc-1.2/baserom.z64}
EXTRA12=""
if [ "$(cat "$OUT12/link.status" 2>/dev/null)" = 0 ] && [ -f "$OUT12/oot_headless.map" ]; then
    [ -f "$ROM12" ] || { echo "ERRO: falta a ROM americana 1.2 ($ROM12)"; exit 1; }
    fazer "$OUT12" "$ROM12" 12 2 || exit 1
    EXTRA12=1
else
    echo "AVISO: sem a versao USA 1.2 no release (compile com VERSION=ntsc-1.2 sh tools/oot-build.sh)"
fi

echo "[4/5] texturas da logo"
python3 "$PORT/tools/hd/oot-hd-so-logo.py" "$OUT/texturas_hd.pak" "$W/texturas_hd.pak" || exit 1

echo "[5/5] pasta do cartao e zip"
VERSION="$VER" P="$W/pacote" EXE="$W/oot" RCP="$W/oot_dados.rcp" PAK="$W/texturas_hd.pak" IMG="$IMG" OUT="$OUT" ROOT="$ROOT" \
    OUT12="$OUT12" EXE12="${EXTRA12:+$W/oot12}" RCP12="${EXTRA12:+$W/oot12_dados.rcp}" \
    sh "$PORT/tools/oot-package.sh" > "$W/pacote.log" || { cat "$W/pacote.log"; exit 1; }
ZIPOUT="$DESK/ZeldaOoT-miyoomini-v$VER.zip"
rm -f "$ZIPOUT"
(cd "$W/pacote" && python3 - "$ZIPOUT" <<'PY') || exit 1
import os, sys, zipfile
z = zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED, compresslevel=9)
for base, dirs, files in os.walk("."):
    dirs.sort()
    for f in sorted(files):
        path = os.path.join(base, f)
        info = zipfile.ZipInfo.from_file(path, os.path.normpath(path))
        info.compress_type = zipfile.ZIP_DEFLATED
        z.writestr(info, open(path, "rb").read())
    if not files and not dirs:
        z.writestr(os.path.normpath(base) + "/", "")
z.close()
PY
cat "$W/relatorio.txt" ${EXTRA12:+"$W/relatorio12.txt"} > "$DESK/ZeldaOoT-miyoomini-v$VER-relatorio.txt"
echo "zip: $ZIPOUT"
ls -l "$ZIPOUT"
