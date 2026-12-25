#!/bin/sh
# packaging/goranks.sh GORANKS_SRC: the GoRanks review tools Gifu's Deep report runs, built from a checkout of
# https://github.com/JJLDonley/GoRanks (the commit named in packaging/goranks.ref) and put in goranks/ beside this
# folder: goranks/bin (the programs), goranks/models/grader.txt and goranks/models/<the grader>/ (its model files; not
# its source, not its notes). Gifu starts goranks/bin/game_review; the grader is the model named in GoRanks'
# models/grader.txt: its name, then the programs it runs.
#
# The tools are then checked: GoRanks' sample game, from its saved analysis, must come out as the very same review
# file, byte for byte, as on every other machine (GORANKS_SRC/tests/sample/review.json).
#
# Windows: an MSYS2 UCRT64 shell (gcc, make, zlib, xz, libiconv, diffutils). Linux: gcc, make, zlib and liblzma with
# their static libraries. The programs are linked statically: no library of the machine they run on is used.
set -eu
SRC=$(cd "${1:?usage: packaging/goranks.sh GORANKS_SRC}" && pwd)
GIFU=$(cd "$(dirname "$0")/.." && pwd)
case "$(uname -s)" in
    MINGW*|MSYS*) EXE=.exe ;;
    Linux)        EXE= ;;
    *)            echo "goranks.sh: the programs are not built on $(uname -s)" >&2; exit 1 ;;
esac
MODEL=$(sed -n 1p "$SRC/models/grader.txt" | tr -d ' \r')
OWN=$(sed -n 2p "$SRC/models/grader.txt" | tr -d '\r')
TOOLS="game_review analyse ai_scores report engine_rank volatility phase_quality viewer_export rank_moves $OWN"
BIN=build/gifu
for t in $TOOLS; do
    make -C "$SRC" BIN="$BIN" "$BIN/$t$EXE"
done

OUT="$GIFU/goranks"
rm -rf "$OUT/bin" "$OUT/models"
mkdir -p "$OUT/bin" "$OUT/models/$MODEL"
for t in $TOOLS; do
    cp "$SRC/$BIN/$t$EXE" "$OUT/bin/"
done
cp "$SRC/models/grader.txt" "$OUT/models/"
for f in "$SRC/models/$MODEL"/*; do
    case "$f" in *.c|*.h|*.md|*.js|*/contract.json) ;; *) cp "$f" "$OUT/models/$MODEL/" ;; esac
done
echo "packaged into $OUT:"; ls "$OUT/bin" "$OUT/models" "$OUT/models/$MODEL"

CHECK="$SRC/build/gifu-check"
rm -rf "$CHECK"
mkdir -p "$CHECK"
cp "$SRC/tests/sample/game.sgf" "$SRC/tests/sample/raw.jsonl.gz" "$CHECK/"   # the tools write beside the analysis
"$OUT/bin/game_review$EXE" "$CHECK/out" "$CHECK/game.sgf" --visits 1000 --raw "$CHECK/raw.jsonl.gz" > /dev/null
if cmp "$CHECK/out/review.json" "$SRC/tests/sample/review.json"; then
    echo "checked: the sample game is graded as on every other machine ($MODEL)"
else
    echo "goranks.sh: the sample game is graded differently on this machine" >&2
    exit 1
fi
rm -rf "$CHECK"
