#!/bin/bash
set -e

python ./convert_csv_to_json.py \
    k3-results.txt \
    -o 2026_12_11_k3.json
