import argparse
import json
from collections import defaultdict
from pathlib import Path


def parse_run_name(run_name):
    benchmark, x = run_name.rsplit("/", 1)

    contents = benchmark.removeprefix("BM<").removesuffix(">")
    parts = contents.split(", ")

    variant = parts[0]
    counter_group = parts[-1].removeprefix("CounterGroup::")
    distribution = tuple(int(v) for v in parts[1:-1])

    return distribution, counter_group, variant, int(x)


def load_data(filename, scalar):
    with open(filename) as f:
        data = json.load(f)["benchmarks"]

    results = defaultdict(dict)

    for entry in data:
        distribution, group, variant, size = parse_run_name(entry["run_name"])

        if group != "Core":
            continue

        if "bytes_per_second" not in entry:
            continue

        results[distribution][(size, variant)] = {
            "bytes_per_second": entry["bytes_per_second"],
        }

    return results


def print_results(results, scalar):
    MIN_SIZE = 64 * 1024
    MAX_SIZE = 4 * 1024 * 1024

    for distribution in sorted(results):
        print()
        print("=" * 90)
        print(f"Distribution: {'-'.join(map(str, distribution))}")
        print("=" * 90)

        entries = results[distribution]

        sizes = sorted({size for size, _ in entries if MIN_SIZE <= size <= MAX_SIZE})

        if not sizes:
            print("No input sizes in the selected range.")
            continue

        functions = sorted({variant for size, variant in entries if variant != scalar})

        functions = [scalar] + functions

        print(f"Input sizes: {len(sizes)} ({sizes[0]} - {sizes[-1]} bytes)")
        print()
        print(f"{'Function':<42}  {'Mean speedup':>14}  {'Mean insn/byte':>16}")
        print("-" * 90)

        for function in functions:
            speedups = []
            instructions = []

            for size in sizes:
                result = entries.get((size, function))
                baseline = entries.get((size, scalar))

                if result is None or baseline is None:
                    continue

                speedups.append(
                    result["bytes_per_second"] / baseline["bytes_per_second"]
                )

            if not speedups:
                continue

            mean_speedup = sum(speedups) / len(speedups)

            print(f"{function:<42}  {mean_speedup:>13.2f}x")

        print()


def main():
    parser = argparse.ArgumentParser(
        description="Compare benchmark implementations against scalar."
    )

    parser.add_argument(
        "input",
        type=Path,
        help="Google Benchmark JSON file",
    )

    parser.add_argument(
        "--scalar",
        default="varint_decode_scalar",
        help="Scalar baseline function name",
    )

    args = parser.parse_args()

    results = load_data(args.input, args.scalar)
    print_results(results, args.scalar)


if __name__ == "__main__":
    main()
