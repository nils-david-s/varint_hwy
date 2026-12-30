#!/bin/bash
set -e

python ./plot_benachmark.py \
    2026_12_23_arm_sve_c7g-metal_evict.json \
    -o 2026_12_23_arm_c7g-metal_evict \
    -f \
    varint_decode_scalar \
    call_varint_decode_hwy_portable_wmacclib \
    varint_decode_arm_early_branch \
    -l 1 \
    --throughput-max 2200

