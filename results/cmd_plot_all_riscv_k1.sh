#!/bin/bash
set -e

python ./plot_benachmark.py \
    2026_11_17_risc_banana3.json \
    -o 2026_11_17_risc_banana3_all \
    -f \
    varint_decode_scalar \
    varint_decode_vecshift \
    call_varint_decode_hwy_portable_wmacclib \
    call_varint_decode_hwy_portable_nomask \
    call_varint_decode_hwy_portable \
    call_varint_decode_hwy_riscv_mul_add \
    call_varint_decode_hwy_riscv \
    call_varint_decode_hwy_riscv_nomask \
    call_varint_decode_hwy_riscv_mul_add \
    call_varint_decode_hwy_riscv_wmacclib \
    --throughput-max 600

