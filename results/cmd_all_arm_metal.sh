#!/bin/bash
set -e

python ./plot_benachmark.py \
    2026_12_01_arm_c7g-metal.json \
    -o 2026_12_01_arm_c7g-metal \
    -f \
    varint_decode_scalar \
    call_varint_decode_hwy_portable_wmacclib \
    varint_decode_arm \
    varint_decode_arm_early_branch \
    -l 1 \
    --ld-max 0.00085 \
    --bm 0.154 \
    --throughput-max 2200

