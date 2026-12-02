#!/bin/bash
# Mutation controls (brief §3.D): each mutant over SEEDS seeds, comparing
# everything and verdicts only. Prints a CSV: mutant,seed,mode,first_fail
# (0 = not caught within N sequences). Minimised catches go to MIN_OUT.
# usage: run_mutants.sh <simx_fuzz> <out.csv> [seeds=20] [n=100000] [min_out]
set -u
BIN=$1; OUT=$2; SEEDS=${3:-20}; N=${4:-100000}; MIN=${5:-/dev/null}
declare -A NAME=([0x1]="drop D2 (foreign owner accepted)" [0x2]="drop S1 (claim over a claimed granule)"
  [0x4]="non-sole owner may grant" [0x8]="epoch non-monotonic" [0x10]="non-owner leave accepted"
  [0x20]="partial install (not all-or-nothing)" [0x40]="leave removes another tenant"
  [0x80]="REVOKE_OWNER honoured (anyone revokes)" [0x100]="grant serves any non-owner"
  [0x200]="one shared staging set (no D3)")
echo "mutant,name,seed,mode,first_fail" > $OUT
for m in 0x1 0x2 0x4 0x8 0x10 0x20 0x40 0x80 0x100 0x200; do
  for s in $(seq 1 $SEEDS); do
    for mode in all verdicts; do
      flag=""; [ $mode = verdicts ] && flag=--no-counters
      mo=/dev/null; [ $s = 1 ] && mo=$MIN
      ff=$($BIN --seed $s --n $N --mut $m --quiet $flag --max-fail 1 --min-out $mo | sed -n 's/.*first_fail=\([0-9]*\).*/\1/p')
      echo "$m,\"${NAME[$m]}\",$s,$mode,$ff" >> $OUT
    done
  done
done
