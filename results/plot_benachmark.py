import argparse
import json
from pathlib import Path

import matplotlib.pyplot as plt

plt.rcParams.update(
    {
        "font.size": 20,  # Default font size
        "axes.labelsize": 22,  # X and Y axis labels
        "axes.titlesize": 24,  # Plot title
        "xtick.labelsize": 20,  # X-axis tick labels
        "ytick.labelsize": 20,  # Y-axis tick labels
        "legend.fontsize": 20,  # Legend
    }
)

FUNCTION_ALIASES = {
    "varint_decode_scalar": "scalar",
    "varint_decode_vecshift": "vecshift",
    "call_varint_decode_hwy_portable_wmacclib": "hwy_port_wmacclib",
    "call_varint_decode_hwy_portable_nomask": "hwy_port_nomask",
    "call_varint_decode_hwy_portable": "hwy_port",
    "call_varint_decode_hwy_riscv": "hwy_riscv",
    "call_varint_decode_hwy_riscv_mul_add": "hwy_riscv_mul_add",
    "call_varint_decode_hwy_riscv_nomask": "hwy_riscv_nomask",
    "call_varint_decode_hwy_riscv_wmacclib": "hwy_riscv_wmacclib",
    "varint_decode_arm": "arm",
    "varint_decode_arm_early_branch": "arm_early_branch",
}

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
    metric_name,
    benchmarks,
    output_dir,
    title,
    colors,
    legend,
    throughput_max=None,
    ld_max=None,
    be_max=None,
    bm_max=None,
):
    output_dir.mkdir(parents=True, exist_ok=True)

    fig, ax = plt.subplots(figsize=(10, 6))

    is_throughput = metric_name == "bytes_per_second"
    is_l1d = metric_name == "chachemissl1dn/insn"
    is_be = metric_name == "stallbackendn/insn"
    is_bm = metric_name == "branchmissn/branchn"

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
            label=FUNCTION_ALIASES.get(variant, variant),
            color=colors[i % len(colors)],
        )

    ax.set_xscale("log", base=2)
    ax.set_xlabel("Message Size (bytes)")
    if is_throughput:
        ax.set_ylabel("Throughput (MiB/s)")
        ax.set_ylim(0, throughput_max)
    elif is_l1d:
        ax.set_ylim(0, ld_max)
    elif is_be:
        ax.set_ylim(0, be_max)
    elif is_bm:
        ax.set_ylim(0, bm_max)
    ax.set_title(title)

    ax.grid(True, alpha=0.3)
    ax.legend(ncol=legend)

    fig.tight_layout()

    filename = metric_name.replace("/", "_") + ".pdf"
    output_file = output_dir / filename

    fig.savefig(output_file, format="pdf", bbox_inches="tight")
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
        "-l",
        "--legend",
        type=float,
        default=1,
        help="Number of columns in the legend",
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
        help="Maximum throughput axis value",
    )
    parser.add_argument(
        "--ld-max",
        type=float,
        default=None,
        help="Maximum l1d axis value",
    )
    parser.add_argument(
        "--be-max",
        type=float,
        default=None,
        help="Maximum backend stall axis value",
    )
    parser.add_argument(
        "--bm-max",
        type=float,
        default=None,
        help="Maximum branchmiss axis value",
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
                    f"{metric_name} (Distribution: {', '.join(map(str, distribution))})"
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
                    args.legend,
                    args.throughput_max,
                    args.ld_max,
                    args.be_max,
                    args.bm_max,
                )


if __name__ == "__main__":
    main()
