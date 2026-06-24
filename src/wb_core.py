"""
wavefront-bucketing core library.

Uploaded as a Kaggle dataset by `pipeline.py upload-src`. All notebooks
import this module after locating it under /kaggle/input/.

Locally, this module orchestrates C compilation, benchmark execution,
and result parsing.
"""

import json
import os
import subprocess
import sys
from pathlib import Path

SRC_DIR = Path(__file__).parent


def format_result(key, value, comment=None):
    """Print a greppable [RESULT] line and return the formatted string."""
    line = f"[RESULT] {key} = {value}"
    if comment:
        line += f" # {comment}"
    print(line)
    return line


def save_results(data: dict, path):
    """Write a results dict as JSON. Use /kaggle/working/<phase>_results.json locally."""
    p = Path(path)
    p.parent.mkdir(parents=True, exist_ok=True)
    with open(p, "w") as f:
        json.dump(data, f, indent=2, default=str)
    print(f"Saved: {p}")


def compile_bench():
    """Compile the C benchmark binary. Returns path to the binary."""
    makefile = SRC_DIR / "Makefile"
    if not makefile.exists():
        raise FileNotFoundError(f"No Makefile found in {SRC_DIR}")

    result = subprocess.run(
        ["make", "-C", str(SRC_DIR), "clean", "all"],
        capture_output=True, text=True
    )
    if result.returncode != 0:
        print(f"STDOUT:\n{result.stdout}")
        print(f"STDERR:\n{result.stderr}")
        raise RuntimeError("C compilation failed")

    binary = SRC_DIR / "bench"
    if not binary.exists():
        raise FileNotFoundError("bench binary not found after compilation")

    print(f"Compiled: {binary}")
    return binary


def run_benchmark(array_sizes=None, w_values=None, n_queries=100_000, binary=None):
    """Run the C benchmark and return parsed results.

    Args:
        array_sizes: List of array sizes (number of int64 elements).
        w_values: List of w values to test.
        n_queries: Number of random queries per variant.
        binary: Path to pre-compiled binary (compiles if None).

    Returns:
        dict with keys: 'array_sizes', 'w_values', 'results' (list of dicts)
    """
    if array_sizes is None:
        array_sizes = [16 * 1024 * 1024]  # 16M elements
    if w_values is None:
        w_values = [2, 4, 8, 16, 32, 64]

    if binary is None:
        binary = compile_bench()

    all_results = []
    for n in array_sizes:
        w_str = ",".join(str(w) for w in w_values)
        cmd = [str(binary), str(n), str(n_queries), w_str]
        print(f"\nRunning: {' '.join(cmd)}")
        result = subprocess.run(cmd, capture_output=True, text=True, timeout=600)
        if result.returncode != 0:
            print(f"STDERR:\n{result.stderr}")
            raise RuntimeError(f"Benchmark failed for n={n}")

        # Parse JSON from stdout
        try:
            data = json.loads(result.stdout)
        except json.JSONDecodeError as e:
            print(f"Failed to parse JSON: {e}")
            print(f"STDOUT:\n{result.stdout[:500]}")
            raise

        # Print stderr (progress info)
        if result.stderr:
            print(result.stderr.strip())

        all_results.append(data)

    return {
        "array_sizes": array_sizes,
        "w_values": w_values,
        "n_queries": n_queries,
        "results": all_results,
    }


def run_perf_stat(binary, n=16 * 1024 * 1024, n_queries=100_000, w_values=None):
    """Run perf stat alongside the benchmark for hardware counter data."""
    if w_values is None:
        w_values = [2, 4, 8, 16]

    perf_events = "cache-misses,cache-references,cycles,instructions,branches,branch-misses"
    w_str = ",".join(str(w) for w in w_values)
    cmd = [
        "perf", "stat", "-e", perf_events,
        "--", str(binary), str(n), str(n_queries), w_str
    ]
    print(f"Running: {' '.join(cmd)}")
    result = subprocess.run(cmd, capture_output=True, text=True, timeout=600)
    print(f"PERF OUTPUT:\n{result.stderr}")
    return result.stderr


def analyze_results(data):
    """Analyze benchmark results and compute speedups."""
    baseline = None
    analysis = {"baseline": None, "variants": []}

    for variant in data["results"][0]["variants"]:
        if variant["w"] == 0:
            baseline = variant
            analysis["baseline"] = {
                "median_ns": variant["median_ns"],
                "p99_ns": variant["p99_ns"],
            }
            break

    if baseline is None:
        raise ValueError("No baseline result found")

    for variant in data["results"][0]["variants"]:
        if variant["w"] == 0:
            continue
        speedup_pct = (baseline["median_ns"] - variant["median_ns"]) / baseline["median_ns"] * 100
        p99_speedup = (baseline["p99_ns"] - variant["p99_ns"]) / baseline["p99_ns"] * 100
        analysis["variants"].append({
            "w": variant["w"],
            "median_ns": variant["median_ns"],
            "p99_ns": variant["p99_ns"],
            "mean_ns": variant["mean_ns"],
            "median_speedup_pct": round(speedup_pct, 2),
            "p99_speedup_pct": round(p99_speedup, 2),
            "correct": variant["correct"],
        })

    return analysis


# ---------------------------------------------------------------------------
# Kaggle-specific helpers (for when running on Kaggle)
# ---------------------------------------------------------------------------

def find_core_on_kaggle():
    """Find the core module on Kaggle's mounted filesystem."""
    for dirpath, _, filenames in os.walk("/kaggle/input"):
        if "wb_core.py" in filenames:
            return dirpath
    return None
