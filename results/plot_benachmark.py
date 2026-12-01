import argparse
import json
from pathlib import Path

import matplotlib.pyplot as plt

NON_METRIC_FIELDS = {
    "name",
    "family_index",
    "per_family_instance_index",
    "run_name",
    "run_type",
    "repetitions",
    "repetition_index",
    "threads",
    "iterations",
    "time_unit",
}


def parse_run_name(run_name):
    benchmark, x = run_name.rsplit("/", 1)

    contents = benchmark.removeprefix("BM<").removesuffix(">")
    parts = contents.split(", ")

    variant = parts[0]
    counter_group = parts[-1].removeprefix("CounterGroup::")
    distribution = tuple(int(v) for v in parts[1:-1])

    return distribution, counter_group, variant, int(x)


def load_benchmarks(filename):
    with open(filename, "r") as f:
        data = json.load(f)
    return data["benchmarks"]


def collect_metrics(data, selected_functions=None):
    metrics = {}

    for entry in data:
        distribution, group, variant, x = parse_run_name(entry["run_name"])

        if selected_functions and variant not in selected_functions:
            continue

        for key, value in entry.items():
            if key in NON_METRIC_FIELDS:
                continue

            if not isinstance(value, (int, float)):
                continue

            metrics.setdefault(group, {})
            metrics[group].setdefault(key, {})
            metrics[group][key].setdefault(distribution, {})
            metrics[group][key][distribution].setdefault(variant, [])

            metrics[group][key][distribution][variant].append((x, value))

    # Sort each variant by x-axis value.
    for group in metrics.values():
        for metric in group.values():
            for distribution in metric.values():
                for variant in distribution:
                    distribution[variant].sort(key=lambda point: point[0])

    return metrics


def plot_metric(
    metric_name, benchmarks, output_dir, title, colors, throughput_max=None
):
    output_dir.mkdir(parents=True, exist_ok=True)

    fig, ax = plt.subplots(figsize=(10, 6))

    is_throughput = metric_name == "bytes_per_second"

    for i, (variant, points) in enumerate(benchmarks.items()):
        x = [point[0] for point in points]

        if is_throughput:
            y = [point[1] / (1024**2) for point in points]
        else:
            y = [point[1] for point in points]

        ax.plot(
            x,
            y,
            marker="o",
            label=variant,
            color=colors[i % len(colors)],
        )

    ax.set_xscale("log", base=2)
    ax.set_xlabel("Message Size (bytes)")
    if is_throughput:
        ax.set_ylabel("Throughput (100 MiB/s)")
        ax.set_ylim(0, throughput_max)
    else:
        ax.set_ylabel(metric_name)
    ax.set_title(title)

    ax.grid(True, alpha=0.3)
    ax.legend()

    fig.tight_layout()

    filename = metric_name.replace("/", "_") + ".png"
    output_file = output_dir / filename

    fig.savefig(output_file, dpi=150)
    plt.close(fig)

    print(f"Created {output_file}")


def main():
    parser = argparse.ArgumentParser(description="Plot Google Benchmark JSON data.")
    parser.add_argument(
        "input",
        type=Path,
        help="Google Benchmark JSON file",
    )
    parser.add_argument(
        "-o",
        "--output",
        type=Path,
        default=Path("plots"),
        help="Output directory (default: plots)",
    )
    parser.add_argument(
        "-f",
        "--functions",
        nargs="+",
        default=None,
        help="Only plot the specified benchmark functions",
    )
    parser.add_argument(
        "--throughput-max",
        type=float,
        default=None,
        help="Maximum throughput axis value in units of 100 MiB/s",
    )

    args = parser.parse_args()

    data = load_benchmarks(args.input)
    metrics = collect_metrics(data, args.functions)

    for group, group_data in metrics.items():
        for metric_name, distributions in group_data.items():
            for distribution, benchmarks in distributions.items():
                distribution_name = "_".join(map(str, distribution))

                output_dir = args.output / distribution_name / group

                title = (
                    f"{metric_name} "
                    f"(Distribution: {', '.join(map(str, distribution))}, "
                    f"Counter group: {group})"
                )

                colors = plt.get_cmap("tab10").colors
                if args.functions:
                    if len(args.functions) > 10:
                        colors = plt.get_cmap("tab20").colors

                plot_metric(
                    metric_name,
                    benchmarks,
                    output_dir,
                    title,
                    colors,
                    args.throughput_max,
                )


if __name__ == "__main__":
    main()
