#!/bin/bash
# The large runs behind the report. usage: run_all.sh <build_tree> <results_dir>
# Needs: simx_fuzz built (make BUILD_DIR=...), and the RTL TBs built in
# <build_tree>/hw/unittest/{dcr_fuzz,dcr_fuzz_e4,dcr_fuzz_d9}: copies of
# hw/unittest/dcr_fuzz/Makefile with ENTRIES=0, ENTRIES=4, DEFAULT_PERMS=5
# (and SRC_DIR pointing at hw/unittest/dcr_fuzz).
set -u
B=$1; R=$2; F=$B/tests/fuzz/dcr; U=$B/hw/unittest
mkdir -p $R/simx $R/rtl
S=$R/simx/simx.csv; T=$R/rtl/rtl.csv
echo "seed,sequences,writes,probes,disagreements,first_fail,mut,entries,default_perms,secs" | tee $S > $T
# SimX: design point 10 x 100k; D9 default perms R|X; small stores; heavy hostile mix.
for s in $(seq 1 10); do nice -n 19 $F/simx_fuzz --seed $s --n 100000 --csv $S --cov $R/simx/cov_dp_$s.csv --min-out $R/simx/min.txt --quiet > $R/simx/dp_$s.txt; done
for s in 11 12; do nice -n 19 $F/simx_fuzz --seed $s --n 100000 --default-perms 5 --csv $S --cov $R/simx/cov_d9_$s.csv --min-out $R/simx/min.txt --quiet > $R/simx/d9_$s.txt; done
for e in 4 16; do nice -n 19 $F/simx_fuzz --seed 2$e --n 100000 --entries $e --csv $S --cov $R/simx/cov_e$e.csv --min-out $R/simx/min.txt --quiet > $R/simx/e$e.txt; done
for s in 31 32; do nice -n 19 $F/simx_fuzz --seed $s --n 100000 --via-cp --csv $S --cov $R/simx/cov_cp_$s.csv --min-out $R/simx/min.txt --quiet > $R/simx/cp_$s.txt; done
nice -n 19 $F/simx_fuzz --seed 33 --n 2000 --cp-issuer0 --max-fail 1 --quiet > $R/simx/cp_control_issuer0.txt   # must disagree
nice -n 19 $F/simx_fuzz --seed 30 --n 100000 --hostile 0.6 --csv $S --cov $R/simx/cov_h60.csv --min-out $R/simx/min.txt --quiet > $R/simx/h60.txt
# RTL: known deviations R2-R5 reproduced by the model (0x3c), so the runs look past them.
for s in 1 2 3 4 5; do (cd $U/dcr_fuzz && nice -n 19 ./dcr_fuzz --seed $s --n 20000 --rtl-compat 0x3c --csv $T --cov $R/rtl/cov_dp_$s.csv --min-out $R/rtl/min.txt | grep -v ^CHECKER > $R/rtl/dp_$s.txt); done
(cd $U/dcr_fuzz_e4 && nice -n 19 ./dcr_fuzz --seed 24 --n 20000 --entries 4 --rtl-compat 0x3c --csv $T --cov $R/rtl/cov_e4.csv --min-out $R/rtl/min.txt | grep -v ^CHECKER > $R/rtl/e4.txt)
(cd $U/dcr_fuzz_d9 && nice -n 19 ./dcr_fuzz --seed 60 --n 20000 --rtl-compat 0x3c --csv $T --cov $R/rtl/cov_d9.csv --min-out $R/rtl/min.txt | grep -v ^CHECKER > $R/rtl/d9.txt)
(cd $U/dcr_fuzz && nice -n 19 ./dcr_fuzz --seed 40 --n 20000 --hostile 0.6 --rtl-compat 0x3c --csv $T --cov $R/rtl/cov_h60.csv --min-out $R/rtl/min.txt | grep -v ^CHECKER > $R/rtl/h60.txt)
# RTL without the compat switches: how often each deviation shows (first 5 minimised).
(cd $U/dcr_fuzz && nice -n 19 ./dcr_fuzz --seed 50 --n 10000 --max-fail 100000 --min-out $R/rtl/nocompat_min.txt | grep -v ^CHECKER > $R/rtl/nocompat.txt)
# Attribution: all four switches -> 0; each one dropped -> only its finding.
for c in 0x3c 0x38 0x34 0x2c 0x1c; do
  echo "compat=$c: $(cd $U/dcr_fuzz && nice -n 19 ./dcr_fuzz --seed 50 --n 10000 --max-fail 100000 --rtl-compat $c 2>&1 | grep '^DISAGREE' | grep -o '\[[^]]*\]' | sort | uniq -c | tr '\n' ' ')"
done > $R/rtl/attribution.txt
# Mutation controls.
rm -f $R/mutants_minimised.txt
$(dirname $0)/run_mutants.sh $F/simx_fuzz $R/mutants.csv 20 100000 $R/mutants_minimised.txt
grep -h RESULT $R/simx/*.txt $R/rtl/*.txt
