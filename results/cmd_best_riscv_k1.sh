#!/bin/bash
set -e

python ./plot_benachmark.py \
    2026_11_17_risc_banana3.json \
    -o 2026_11_17_risc_banana3_best \
    -f \
    varint_decode_scalar \
    varint_decode_vecshift \
    call_varint_decode_hwy_portable_wmacclib \
    call_varint_decode_hwy_riscv_mul_add \
    -l 2 \
    --throughput-max 550 \
    --ld-max 0.0014 \
    --be-max 2.7 \
    --bm 0.31

