# Formal model of the memory checker's rules

`model.py` is an executable model of the checker's access, taint, setup
(claim, leave, epoch) and launch rules, and an exhaustive check, over a
finite instance, of the unwinding conditions that give noninterference for
one protected tenant H against colluding co-tenants M and X.

```bash
python3 model.py           # both theorems, then every mutant (about a minute)
python3 model.py --quick   # theorems only
```

Each mutant removes or weakens one rule and must produce a counterexample;
`results.txt` is the output at `rtl-freeze-2026-12-10`: both theorems hold
over 8,531,748 step pairs, and all 17 mutants give a counterexample.

When a rule of the RTL or SimX checker changes, change the model with it and
rerun. A new hardware safeguard gets a mutant here and, where it can be
shown, a regression whose control reproduces the counterexample (for
example `per_core_taint` and `tests/regression/xcore`, `blind_upload` and
`tests/regression/squat`).
