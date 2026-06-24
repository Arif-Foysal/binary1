# wavefront-bucketing Pipeline — Operating Guide

## Project
Wavefront Bucketing: exploiting memory-level parallelism to break binary search's latency bound via simultaneous non-adaptive probes + fallback binary search inside a smaller bucket. C microbenchmarking project targeting empirical falsification/confirmation.

## Architecture
- `src/search.h` — shared header with search function signatures
- `src/baseline.c` — standard iterative binary search
- `src/wavefront.c` — wavefront bucketing with `__builtin_prefetch`
- `src/bench.c` — benchmark driver: allocates array, runs queries, outputs JSON
- `src/Makefile` — builds the `bench` binary with `-O2 -march=native`
- `src/wb_core.py` — Python bridge: compiles C, runs benchmarks, parses results
- `pipeline.py` — CLI for push/status/fetch/upload-src/upload-results
- `config.yaml` — username, datasets, phases, success criteria
- `templates/` — pristine notebook templates (checked in)
- `notebooks/` — working copies you edit (gitignored)
- `results/` — downloaded Kaggle outputs (gitignored)

## Environment
The Kaggle API token lives in `.env` (gitignored) and is loaded automatically by `pipeline.py`. Just activate
the venv:
source .venv/bin/activate
python pipeline.py push notebooks/.py # token loads from .env
If `.env` is missing, create it with `KAGGLE_API_TOKEN=KGAT_...` from kaggle.com/settings.

## Running an experiment locally
1. `cd src && make clean all && cd ..` — compile the C benchmark
2. `python templates/phase1a.py` — run smoke test
3. Or run the C binary directly: `./src/bench 16777216 1000000 2,4,8,16,32,64`
4. For perf counters: `perf stat -e cache-misses,cycles,instructions ./src/bench 16777216 100000`

## Running an experiment via pipeline
1. `cp templates/<phase>.py notebooks/<phase>.py` (or `python pipeline.py generate <phase>`)
2. Edit `notebooks/<phase>.py` if needed
3. `python pipeline.py push notebooks/<phase>.py`
4. `python pipeline.py wait <phase>` — single blocking call
5. `python pipeline.py fetch <phase>`
6. Read `results/<slug>/*.json` and grep `[RESULT]` lines

## Iteration protocol
When results don't meet expectations:
- C compilation error → edit `src/*.c` or `src/Makefile`, recompile
- Incorrect results → check correctness in `bench.c` verification logic
- Performance doesn't match hypothesis → sweep more w values, try different array sizes
- After 5 retries → stop and ask the human

## Output conventions (do not break)
- `core.format_result(key, value)` — emits a greppable `[RESULT]` line
- `core.save_results(dict, path)` — writes JSON to `/kaggle/working/`
- C benchmark outputs JSON to stdout, parsed by `wb_core.py`

## Token-cost discipline
- Use `wait`, not a polling loop for Kaggle kernels
- Keep `pipeline.py`, `src/`, `templates/` stable across iterations
- Edit notebooks, not the CLI

## When to stop and ask
- Phase boundary transitions (gate decisions)
- 5 retries exhausted
- Borderline / ambiguous results
- Anything that needs scientific judgement
- Before destructive actions

## Gotchas
- Array sizes beyond available RAM will cause OOM or heavy swapping. Check `free -h` first.
- `perf stat` may need `sudo sysctl kernel.perf_event_paranoid=-1`
- CPU frequency scaling can add noise. Consider `sudo cpupower frequency-set -g performance`
- `__builtin_prefetch` is a hint — the CPU may ignore it or prefetch further ahead
- The Ryzen 5 3500U has L3=4MiB. Arrays >4MiB * 8 = 32MiB = 256M elements will stress DRAM
