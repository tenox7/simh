#!/bin/sh
# build.sh OUTDIR [SIM] - build a SIMH simulator for web browsers with emscripten
# (in the Docker image emscripten/emsdk), as OUTDIR/simh.js and OUTDIR/simh.wasm.
# SIM is vax780 (the only one so far). web/README.md says how a page uses it.
set -e
[ $# -ge 1 ] || { echo "usage: $0 OUTDIR [vax780]" >&2; exit 1; }
SRC=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$1"; OUT=$(cd "$1" && pwd)
SIM=${2:-vax780}
ID=$(git -C "$SRC" log -1 --pretty=%H); TIME=$(git -C "$SRC" log -1 --pretty=%cI)
[ -z "$(git -C "$SRC" status --porcelain -- '*.c' '*.h' web)" ] || ID="$ID+uncommitted-changes"

CORE="scp.c sim_console.c sim_fio.c sim_timer.c sim_sock.c sim_tmxr.c sim_ether.c sim_tape.c
  sim_disk.c sim_serial.c sim_video.c sim_imd.c sim_card.c"
case $SIM in
vax780)
  FILES="VAX/vax_cpu.c VAX/vax_cpu1.c VAX/vax_fpa.c VAX/vax_cis.c VAX/vax_octa.c VAX/vax_cmode.c
    VAX/vax_mmu.c VAX/vax_sys.c VAX/vax_syscm.c VAX/vax780_stddev.c VAX/vax780_sbi.c
    VAX/vax780_mem.c VAX/vax780_uba.c VAX/vax7x0_mba.c VAX/vax780_fload.c VAX/vax_uw.c
    VAX/vax780_syslist.c PDP11/pdp11_rl.c PDP11/pdp11_rq.c PDP11/pdp11_ts.c PDP11/pdp11_dz.c
    PDP11/pdp11_lp.c PDP11/pdp11_tq.c PDP11/pdp11_xu.c PDP11/pdp11_ry.c PDP11/pdp11_cr.c
    PDP11/pdp11_rp.c PDP11/pdp11_tu.c PDP11/pdp11_hk.c PDP11/pdp11_vh.c PDP11/pdp11_dmc.c
    PDP11/pdp11_dup.c PDP11/pdp11_td.c PDP11/pdp11_tc.c PDP11/pdp11_rk.c PDP11/pdp11_io_lib.c
    PDP11/pdp11_ch.c"
  OPT="-DVM_VAX -DVAX_780 -DUSE_INT64 -DUSE_ADDR64 -IVAX -IPDP11";;
*) echo "$0: unknown simulator $SIM" >&2; exit 1;;
esac

# ASYNCIFY lets the simulator sleep and give the browser its turn (emscripten_sleep).
docker run --rm -v "$SRC":/src -v "$OUT":/out -w /src -e FILES="$CORE $FILES" \
    -e CFLAGS="-O3 -I. $OPT -DSIM_GIT_COMMIT_ID=$ID -DSIM_GIT_COMMIT_TIME=$TIME -Wno-everything" \
    emscripten/emsdk:latest sh -c '
set -e
mkdir -p /tmp/o
for f in $FILES; do echo "$f"; done | xargs -P 8 -I{} sh -c "emcc \$CFLAGS -c {} -o /tmp/o/\$(echo {} | tr / _).o"
emcc -O3 /tmp/o/*.o -o /out/simh.js -lm \
    -sASYNCIFY -sASYNCIFY_STACK_SIZE=1048576 -sSTACK_SIZE=8388608 \
    -sINITIAL_MEMORY=134217728 -sALLOW_MEMORY_GROWTH=1 \
    -sMODULARIZE=1 -sEXPORT_NAME=SIMH -sENVIRONMENT=web -sEXIT_RUNTIME=1 \
    -sFORCE_FILESYSTEM=1 -sEXPORTED_RUNTIME_METHODS=FS --pre-js web/pre.js
emcc --version | head -1
'
ls -l "$OUT/simh.js" "$OUT/simh.wasm"
