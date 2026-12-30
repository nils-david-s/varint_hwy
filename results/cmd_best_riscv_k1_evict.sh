#!/bin/bash
set -e

python ./plot_benachmark.py \
    2026_12_17_riscv_k1_evict.json \
    -o 2026_12_17_risc_k1_evict \
    -f \
    varint_decode_scalar \
    varint_decode_vecshift \
    call_varint_decode_hwy_portable_wmacclib \
    call_varint_decode_hwy_riscv_mul_add \
    -l 1 \
    --throughput-max 550 
