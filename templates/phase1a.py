"""
wavefront-bucketing phase1a — smoke test.

Validates the full pipeline: C compilation, baseline timing, wavefront timing,
result JSON output. Replace the body with a real experiment once verified.

Outputs to /kaggle/working/:
- phase1a_results.json
"""

import os
import sys

# Locate the core library inside Kaggle's input mount (or local src/)
def _find_core(name):
    # Try local src/ first (for local runs)
    local_src = os.path.join(os.path.dirname(__file__), "..", "src")
    if os.path.exists(os.path.join(local_src, f"{name}.py")):
        return local_src
    # Fall back to Kaggle mount
    for dirpath, _, filenames in os.walk("/kaggle/input"):
        if f"{name}.py" in filenames:
            return dirpath
    return None

_core_path = _find_core("wb_core")
if _core_path is None:
    print("ERROR: wb_core.py not found")
    sys.exit(1)
sys.path.insert(0, _core_path)

import wb_core as core

# ---------------------------------------------------------------------------
# Smoke test: small array, quick run
# ---------------------------------------------------------------------------
print("=" * 60)
print("PHASE 1A: smoke test")
print("=" * 60)

results = core.run_benchmark(
    array_sizes=[2**24],     # 16M elements = 128MB
    w_values=[2, 4, 8, 16],
    n_queries=100_000,
)

analysis = core.analyze_results(results)
print("\n--- Analysis ---")
core.format_result("experiment_complete", True)
core.format_result("baseline_median_ns", f"{analysis['baseline']['median_ns']:.1f}")

for v in analysis["variants"]:
    core.format_result(f"w{v['w']}_median_ns", f"{v['median_ns']:.1f}")
    core.format_result(f"w{v['w']}_speedup_pct", f"{v['median_speedup_pct']:.2f}")
    core.format_result(f"w{v['w']}_correct", v["correct"])

core.save_results(results, "/kaggle/working/phase1a_results.json")

print("\nDone.")
