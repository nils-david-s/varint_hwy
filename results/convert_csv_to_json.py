import argparse
import json
import re
import socket
from pathlib import Path


TIME_UNITS = {
    "ns": 1.0,
    "us": 1e3,
    "ms": 1e6,
    "s": 1e9,
}

PREFIXES = {
    "": 1.0,
    "n": 1e-9,
    "u": 1e-6,
    "m": 1e-3,
    "k": 1e3,
    "M": 1e6,
    "G": 1e9,
    "T": 1e12,
    "Ki": 1024,
    "Mi": 1024**2,
    "Gi": 1024**3,
}


def parse_number(value):
    """Convert Google Benchmark formatted numbers to numeric values."""

    match = re.fullmatch(
        r"([-+]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][-+]?\d+)?)"
        r"(Mi/s|Gi/s|Ki/s|ns|us|ms|s|Ki|Mi|Gi|[numkMGT]?)",
        value,
    )

    if not match:
        raise ValueError(f"Unknown numeric value: {value}")

    number = float(match.group(1))
    suffix = match.group(2)

    if suffix.endswith("/s"):
        prefix = suffix[:-2]
    else:
        prefix = suffix

    return number * PREFIXES[prefix]


def parse_size(value):
    match = re.fullmatch(r"(\d+)\s*(B|KiB|MiB|GiB)", value)
    if not match:
        raise ValueError(f"Unknown cache size: {value}")

    number = int(match.group(1))
    unit = match.group(2)

    multipliers = {
        "B": 1,
        "KiB": 1024,
        "MiB": 1024**2,
        "GiB": 1024**3,
    }

    return number * multipliers[unit]


def parse_metadata(lines, hostname=None):
    context = {
        "host_name": hostname or socket.gethostname(),
        "json_schema_version": 1,
    }

    caches = []

    for line in lines:
        line = line.strip()

        # Date
        if re.match(r"\d{4}-\d{2}-\d{2}T", line):
            context["date"] = line

        # Executable
        if line.startswith("Running "):
            context["executable"] = line[len("Running ") :]

        # CPU information
        match = re.search(r"Run on \((\d+) X (\d+) MHz CPU s\)", line)
        if match:
            context["num_cpus"] = int(match.group(1))
            context["mhz_per_cpu"] = int(match.group(2))

        # CPU scaling warning
        if "CPU scaling is enabled" in line:
            context["cpu_scaling_enabled"] = True

        # Cache information
        match = re.search(
            r"L(\d+) (Instruction|Data|Unified) "
            r"(\d+\s*(?:B|KiB|MiB|GiB)) \(x(\d+)\)",
            line,
        )
        if match:
            caches.append(
                {
                    "type": match.group(2),
                    "level": int(match.group(1)),
                    "size": parse_size(match.group(3)),
                    "num_sharing": int(match.group(4)),
                }
            )

        # Load average
        match = re.search(
            r"Load Average:\s*([\d.]+),\s*([\d.]+),\s*([\d.]+)",
            line,
        )
        if match:
            context["load_avg"] = [float(match.group(i)) for i in range(1, 4)]

    if caches:
        context["caches"] = caches

    if "cpu_scaling_enabled" not in context:
        context["cpu_scaling_enabled"] = False

    return context


def parse_benchmark_line(line):
    line = line.strip()

    match = re.match(
        r"^(BM<.*?/[^ ]+)\s+"
        r"([\d.eE+-]+)\s+(ns|us|ms|s)\s+"
        r"([\d.eE+-]+)\s+(ns|us|ms|s)\s+"
        r"(\d+)(?:\s+(.*))?$",
        line,
    )

    if not match:
        return None

    name = match.group(1)
    real_time = float(match.group(2))
    real_unit = match.group(3)
    cpu_time = float(match.group(4))
    cpu_unit = match.group(5)
    iterations = int(match.group(6))
    counter_string = match.group(7) or ""

    benchmark = {
        "name": name,
        "run_name": name,
        "run_type": "iteration",
        "repetitions": 1,
        "repetition_index": 0,
        "threads": 1,
        "iterations": iterations,
        "real_time": real_time * TIME_UNITS[real_unit],
        "cpu_time": cpu_time * TIME_UNITS[cpu_unit],
        "time_unit": "ns",
    }

    for counter in re.finditer(
        r"([^\s=]+)=([-+]?(?:\d+(?:\.\d*)?|\.\d+)"
        r"(?:[eE][-+]?\d+)?)([a-zA-Z/]+)?",
        counter_string,
    ):
        key = counter.group(1)
        value = float(counter.group(2))
        suffix = counter.group(3) or ""

        prefix = suffix[:-2] if suffix.endswith("/s") else suffix

        if prefix not in PREFIXES:
            print(f"Warning: unknown suffix {suffix!r} for {key}")
            continue

        benchmark[key] = value * PREFIXES[prefix]

    return benchmark


def convert(input_file, output_file, hostname=None):
    lines = Path(input_file).read_text().splitlines()

    context = parse_metadata(lines, hostname)

    benchmarks = []
    family_indices = {}
    instance_indices = {}

    for line in lines:
        try:
            benchmark = parse_benchmark_line(line)
        except ValueError as error:
            print(f"Warning: {error}")
            continue

        if benchmark is None:
            continue

        # Family name excludes the final benchmark argument (/256).
        family_name = benchmark["name"].rsplit("/", 1)[0]

        if family_name not in family_indices:
            family_indices[family_name] = len(family_indices)
            instance_indices[family_name] = 0

        benchmark["family_index"] = family_indices[family_name]
        benchmark["per_family_instance_index"] = instance_indices[family_name]

        instance_indices[family_name] += 1

        # Keep the same field ordering as the target format.
        benchmark = {
            "name": benchmark["name"],
            "family_index": benchmark["family_index"],
            "per_family_instance_index": benchmark["per_family_instance_index"],
            "run_name": benchmark["run_name"],
            "run_type": benchmark["run_type"],
            "repetitions": benchmark["repetitions"],
            "repetition_index": benchmark["repetition_index"],
            "threads": benchmark["threads"],
            "iterations": benchmark["iterations"],
            "real_time": benchmark["real_time"],
            "cpu_time": benchmark["cpu_time"],
            "time_unit": benchmark["time_unit"],
            **{
                k: v
                for k, v in benchmark.items()
                if k
                not in {
                    "name",
                    "family_index",
                    "per_family_instance_index",
                    "run_name",
                    "run_type",
                    "repetitions",
                    "repetition_index",
                    "threads",
                    "iterations",
                    "real_time",
                    "cpu_time",
                    "time_unit",
                }
            },
        }

        benchmarks.append(benchmark)

    result = {
        "context": context,
        "benchmarks": benchmarks,
    }

    Path(output_file).write_text(json.dumps(result, indent=2) + "\n")

    print(f"Converted {len(benchmarks)} benchmarks.")
    print(f"Output: {output_file}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(
        description="Convert Google Benchmark console output to JSON"
    )

    parser.add_argument("input", help="Benchmark output file")
    parser.add_argument(
        "-o",
        "--output",
        default="benchmark.json",
        help="Output JSON file",
    )
    parser.add_argument(
        "--hostname",
        help="Override hostname in JSON context",
    )

    args = parser.parse_args()

    convert(args.input, args.output, args.hostname)
