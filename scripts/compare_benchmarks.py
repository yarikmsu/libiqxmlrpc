#!/usr/bin/env python3
"""
Compare benchmark results against baseline and detect regressions.

Usage:
    python compare_benchmarks.py <baseline_file> <current_file> [--threshold=20]

Tiered thresholds:
    Some benchmarks (e.g., multi-threaded latency) have inherent variance on CI.
    Use --relaxed-threshold and --relaxed-benchmarks to apply a higher threshold
    to specific benchmarks while keeping strict thresholds for others.

    Example:
        --threshold=20 --relaxed-threshold=50 \\
        --relaxed-benchmarks=perf_lockfree_queue_p90_latency,perf_lockfree_queue_p95_latency

Exit codes:
    0 - No regressions detected
    1 - Regressions exceed threshold
    2 - Error (missing files, parse errors)

Requires Python 3.6+
"""

import argparse
import sys
from pathlib import Path
from typing import Dict, List, Optional, Set, Tuple

from benchmark_utils import parse_benchmark_file, format_ns


def error_exit(msg: str, github_actions: bool = False) -> None:
    """Print error message and exit with code 2."""
    if github_actions:
        print(f"::error::{msg}")
    print(f"Error: {msg}", file=sys.stderr)
    sys.exit(2)


def compare_benchmarks(baseline: Dict[str, float],
                       current: Dict[str, float],
                       threshold: float,
                       relaxed_threshold: Optional[float] = None,
                       relaxed_benchmarks: Optional[Set[str]] = None,
                       relaxed_threshold_2: Optional[float] = None,
                       relaxed_benchmarks_2: Optional[Set[str]] = None) -> Tuple[List, List, List, List, List]:
    """
    Compare current results against baseline.

    Args:
        baseline: Dict of benchmark_name -> ns_per_op for baseline
        current: Dict of benchmark_name -> ns_per_op for current
        threshold: Default regression threshold percentage
        relaxed_threshold: Higher threshold for high-variance benchmarks (tier 1)
        relaxed_benchmarks: Set of benchmark names that use relaxed_threshold (tier 1)
        relaxed_threshold_2: Even higher threshold for very high-variance benchmarks (tier 2)
        relaxed_benchmarks_2: Set of benchmark names that use relaxed_threshold_2 (tier 2)

    Returns:
        (regressions, improvements, unchanged, new_benchmarks, missing_benchmarks)
        regressions/improvements/unchanged: list of (name, baseline_ns, current_ns, delta_percent, threshold_used)
        new_benchmarks: list of benchmark names in current but not baseline
        missing_benchmarks: list of benchmark names in baseline but not current
    """
    regressions = []
    improvements = []
    unchanged = []

    # Default to empty set if not provided
    if relaxed_benchmarks is None:
        relaxed_benchmarks = set()
    if relaxed_benchmarks_2 is None:
        relaxed_benchmarks_2 = set()

    # Detect new benchmarks (in current but not in baseline)
    new_benchmarks = [name for name in current if name not in baseline]

    # Detect missing benchmarks (in baseline but not in current)
    missing_benchmarks = [name for name in baseline if name not in current]

    for name, current_ns in current.items():
        if name not in baseline:
            # New benchmark, skip comparison
            continue

        baseline_ns = baseline[name]
        # Skip invalid values (zero or negative would cause division issues or indicate bad data)
        if baseline_ns <= 0 or current_ns <= 0:
            continue

        # Positive delta = regression (slower), negative = improvement (faster)
        delta_percent = ((current_ns - baseline_ns) / baseline_ns) * 100

        # Use appropriate threshold: tier 2 > tier 1 > default
        effective_threshold = threshold
        if relaxed_threshold_2 is not None and name in relaxed_benchmarks_2:
            effective_threshold = relaxed_threshold_2
        elif relaxed_threshold is not None and name in relaxed_benchmarks:
            effective_threshold = relaxed_threshold

        entry = (name, baseline_ns, current_ns, delta_percent, effective_threshold)

        if delta_percent > effective_threshold:
            regressions.append(entry)
        elif delta_percent < -effective_threshold:
            improvements.append(entry)
        else:
            unchanged.append(entry)

    return regressions, improvements, unchanged, new_benchmarks, missing_benchmarks


# Fewest runs per side for the separation check below to mean anything.
# With 3 runs a side, chance alone separates them 1 time in 20; with 6, 1 in 924.
MIN_RUNS_FOR_CONFIRMATION = 3


def confirm_regressions(regressions: List,
                        baseline_runs: List[Dict[str, float]],
                        current_runs: List[Dict[str, float]]) -> Tuple[List, List]:
    """
    Keep only the regressions that every run shows.

    The comparison above uses each side's fastest run. With 75 benchmarks,
    one of them crossing 15% by chance in a CI run is common, so a regression
    counts only if every current run is slower than every baseline run (the
    two sets of runs do not overlap). A real slowdown moves all runs; noise
    in one run does not.

    Args:
        regressions: entries from compare_benchmarks()
        baseline_runs: one dict per baseline run, benchmark_name -> ns_per_op
        current_runs: one dict per current run, benchmark_name -> ns_per_op

    Returns:
        (confirmed, unconfirmed). If either side has fewer than
        MIN_RUNS_FOR_CONFIRMATION runs with the benchmark, it stays confirmed.
    """
    confirmed = []
    unconfirmed = []
    for entry in regressions:
        name = entry[0]
        base = [run[name] for run in baseline_runs if run.get(name, 0) > 0]
        cur = [run[name] for run in current_runs if run.get(name, 0) > 0]
        if len(base) < MIN_RUNS_FOR_CONFIRMATION or len(cur) < MIN_RUNS_FOR_CONFIRMATION:
            confirmed.append(entry)
        elif min(cur) > max(base):
            confirmed.append(entry)
        else:
            unconfirmed.append(entry)
    return confirmed, unconfirmed


def print_unconfirmed(unconfirmed: List, github_actions: bool = False) -> None:
    """Report regressions that the separate runs do not all show."""
    if not unconfirmed:
        return
    print(f"{'-'*70}")
    print("NOT CONFIRMED (the runs of the two sides overlap; not failing)")
    print(f"{'-'*70}")
    print(f"{'Benchmark':<40} {'Baseline':>12} {'Current':>12} {'Delta':>10}")
    print("-" * 76)
    for name, baseline_ns, current_ns, delta, thresh_used in sorted(unconfirmed, key=lambda x: -x[3]):
        print(f"{name:<40} {format_ns(baseline_ns):>12} {format_ns(current_ns):>12} {delta:>+9.1f}%")
        if github_actions:
            print(f"::warning::{name} was {delta:.1f}% slower at best, "
                  f"but its runs overlap the baseline's (threshold: {thresh_used}%)")
    print()


def print_report(regressions: List, improvements: List, unchanged: List,
                 new_benchmarks: List, missing_benchmarks: List,
                 threshold: float, relaxed_threshold: Optional[float] = None,
                 relaxed_benchmarks: Optional[Set[str]] = None,
                 relaxed_threshold_2: Optional[float] = None,
                 relaxed_benchmarks_2: Optional[Set[str]] = None,
                 github_actions: bool = False):
    """Print a formatted comparison report."""

    # Summary
    total = len(regressions) + len(improvements) + len(unchanged)
    print(f"\n{'='*70}")
    has_tier1 = relaxed_threshold and relaxed_benchmarks
    has_tier2 = relaxed_threshold_2 and relaxed_benchmarks_2
    if has_tier1 or has_tier2:
        print(f"BENCHMARK COMPARISON REPORT")
        print(f"  Default threshold: {threshold}%")
        if has_tier1:
            print(f"  Relaxed threshold: {relaxed_threshold}% for {len(relaxed_benchmarks)} benchmark(s)")
        if has_tier2:
            print(f"  Relaxed threshold 2: {relaxed_threshold_2}% for {len(relaxed_benchmarks_2)} benchmark(s)")
    else:
        print(f"BENCHMARK COMPARISON REPORT (threshold: {threshold}%)")
    print(f"{'='*70}")
    print(f"Total benchmarks compared: {total}")
    print(f"  Regressions:  {len(regressions)}")
    print(f"  Improvements: {len(improvements)}")
    print(f"  Unchanged:    {len(unchanged)}")
    if new_benchmarks:
        print(f"  New:          {len(new_benchmarks)}")
    if missing_benchmarks:
        print(f"  Missing:      {len(missing_benchmarks)}")
    print()

    # Regressions (always show)
    if regressions:
        print(f"{'!'*70}")
        print("REGRESSIONS DETECTED (performance got worse)")
        print(f"{'!'*70}")
        print(f"{'Benchmark':<40} {'Baseline':>12} {'Current':>12} {'Delta':>10}")
        print("-" * 76)
        for name, baseline_ns, current_ns, delta, thresh_used in sorted(regressions, key=lambda x: -x[3]):
            thresh_note = f" [>{thresh_used}%]" if thresh_used != threshold else ""
            print(f"{name:<40} {format_ns(baseline_ns):>12} {format_ns(current_ns):>12} {delta:>+9.1f}%{thresh_note}")
            if github_actions:
                print(f"::error::{name} regressed by {delta:.1f}% (threshold: {thresh_used}%)")
        print()

    # Improvements (show if any)
    if improvements:
        print(f"{'-'*70}")
        print("IMPROVEMENTS (performance got better)")
        print(f"{'-'*70}")
        print(f"{'Benchmark':<40} {'Baseline':>12} {'Current':>12} {'Delta':>10}")
        print("-" * 76)
        for name, baseline_ns, current_ns, delta, _ in sorted(improvements, key=lambda x: x[3]):
            print(f"{name:<40} {format_ns(baseline_ns):>12} {format_ns(current_ns):>12} {delta:>+9.1f}%")
        print()

    # New benchmarks
    if new_benchmarks:
        print(f"{'-'*70}")
        print("NEW BENCHMARKS (no baseline for comparison)")
        print(f"{'-'*70}")
        for name in sorted(new_benchmarks):
            print(f"  {name}")
            if github_actions:
                print(f"::notice::New benchmark '{name}' - no baseline for comparison")
        print()

    # Missing benchmarks
    if missing_benchmarks:
        print(f"{'-'*70}")
        print("MISSING BENCHMARKS (in baseline but not in current)")
        print(f"{'-'*70}")
        for name in sorted(missing_benchmarks):
            print(f"  {name}")
            if github_actions:
                print(f"::warning::Benchmark '{name}' missing from current results")
        print()

    # Summary line for GitHub Actions
    if github_actions:
        if regressions:
            print(f"::error::{len(regressions)} benchmark(s) regressed beyond {threshold}% threshold")
        elif improvements:
            print(f"::notice::{len(improvements)} benchmark(s) improved beyond {threshold}%")


def main():
    parser = argparse.ArgumentParser(
        description="Compare benchmark results against baseline",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
Examples:
  # Simple comparison with 20% threshold
  %(prog)s baseline.txt current.txt --threshold=20

  # Tiered thresholds: 20% default, 50% for high-variance benchmarks
  %(prog)s baseline.txt current.txt --threshold=20 --relaxed-threshold=50 \\
      --relaxed-benchmarks=perf_lockfree_queue_p90_latency,perf_lockfree_queue_p95_latency
        """
    )
    parser.add_argument("baseline", type=Path, help="Baseline results file")
    parser.add_argument("current", type=Path, help="Current results file")
    parser.add_argument("--threshold", type=float, default=20.0,
                        help="Default regression threshold percentage (default: 20)")
    parser.add_argument("--relaxed-threshold", type=float, default=None,
                        help="Higher threshold for high-variance benchmarks (tier 1)")
    parser.add_argument("--relaxed-benchmarks", type=str, default=None,
                        help="Comma-separated list of benchmarks using relaxed threshold (tier 1)")
    parser.add_argument("--relaxed-threshold-2", type=float, default=None,
                        help="Even higher threshold for very high-variance benchmarks (tier 2)")
    parser.add_argument("--relaxed-benchmarks-2", type=str, default=None,
                        help="Comma-separated list of benchmarks using relaxed threshold 2 (tier 2)")
    parser.add_argument("--baseline-runs", type=Path, nargs='+', default=None,
                        help="Per-run baseline files; with --current-runs, a regression "
                             "counts only if every current run is slower than every baseline run")
    parser.add_argument("--current-runs", type=Path, nargs='+', default=None,
                        help="Per-run current files (see --baseline-runs)")
    parser.add_argument("--github-actions", action="store_true",
                        help="Output GitHub Actions annotations")

    args = parser.parse_args()

    # Validate threshold
    if args.threshold <= 0:
        error_exit("Threshold must be positive", args.github_actions)

    if args.relaxed_threshold is not None and args.relaxed_threshold <= 0:
        error_exit("Relaxed threshold must be positive", args.github_actions)

    if args.relaxed_threshold_2 is not None and args.relaxed_threshold_2 <= 0:
        error_exit("Relaxed threshold 2 must be positive", args.github_actions)

    # Parse relaxed benchmarks lists
    relaxed_benchmarks = None
    if args.relaxed_benchmarks:
        relaxed_benchmarks = set(b.strip() for b in args.relaxed_benchmarks.split(',') if b.strip())

    relaxed_benchmarks_2 = None
    if args.relaxed_benchmarks_2:
        relaxed_benchmarks_2 = set(b.strip() for b in args.relaxed_benchmarks_2.split(',') if b.strip())

    # Warn about misconfigured tiered thresholds
    if relaxed_benchmarks and args.relaxed_threshold is None:
        print("Warning: --relaxed-benchmarks specified without --relaxed-threshold; "
              "relaxed benchmarks will use default threshold", file=sys.stderr)
    if args.relaxed_threshold is not None and not relaxed_benchmarks:
        print("Warning: --relaxed-threshold specified without --relaxed-benchmarks; "
              "relaxed threshold will not be applied to any benchmarks", file=sys.stderr)
    if relaxed_benchmarks_2 and args.relaxed_threshold_2 is None:
        print("Warning: --relaxed-benchmarks-2 specified without --relaxed-threshold-2; "
              "tier 2 benchmarks will use default threshold", file=sys.stderr)
    if args.relaxed_threshold_2 is not None and not relaxed_benchmarks_2:
        print("Warning: --relaxed-threshold-2 specified without --relaxed-benchmarks-2; "
              "tier 2 threshold will not be applied to any benchmarks", file=sys.stderr)

    # Parse both files using shared utility
    baseline = parse_benchmark_file(args.baseline, github_actions=args.github_actions)
    current = parse_benchmark_file(args.current, github_actions=args.github_actions)

    if not baseline:
        error_exit("Baseline file is empty or contains no valid data", args.github_actions)

    if not current:
        error_exit("Current results file is empty or contains no valid data", args.github_actions)

    # Compare
    regressions, improvements, unchanged, new_benchmarks, missing_benchmarks = compare_benchmarks(
        baseline, current, args.threshold,
        relaxed_threshold=args.relaxed_threshold,
        relaxed_benchmarks=relaxed_benchmarks,
        relaxed_threshold_2=args.relaxed_threshold_2,
        relaxed_benchmarks_2=relaxed_benchmarks_2
    )

    # Confirm the regressions against the separate runs, if given
    unconfirmed = []
    if (args.baseline_runs is None) != (args.current_runs is None):
        error_exit("--baseline-runs and --current-runs must be given together", args.github_actions)
    if args.baseline_runs and regressions:
        baseline_runs = [parse_benchmark_file(p, github_actions=args.github_actions)
                         for p in args.baseline_runs]
        current_runs = [parse_benchmark_file(p, github_actions=args.github_actions)
                        for p in args.current_runs]
        regressions, unconfirmed = confirm_regressions(regressions, baseline_runs, current_runs)
        unchanged = unchanged + unconfirmed

    # Report
    print_report(regressions, improvements, unchanged, new_benchmarks, missing_benchmarks,
                 args.threshold, relaxed_threshold=args.relaxed_threshold,
                 relaxed_benchmarks=relaxed_benchmarks,
                 relaxed_threshold_2=args.relaxed_threshold_2,
                 relaxed_benchmarks_2=relaxed_benchmarks_2,
                 github_actions=args.github_actions)
    print_unconfirmed(unconfirmed, github_actions=args.github_actions)

    # Exit with error if regressions found
    if regressions:
        print(f"\nFAILED: {len(regressions)} regression(s) exceed threshold")
        sys.exit(1)
    else:
        print(f"\nPASSED: No regressions beyond threshold")
        sys.exit(0)


if __name__ == "__main__":
    main()
