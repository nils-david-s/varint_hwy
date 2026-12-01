#!/bin/bash
set -e

python ./plot_benachmark.py \
    2026_11_17_x86_64_sse2.json \
    -o 2026_11_17_x86_64_sse2_all \
    -f \
    varint_decode_scalar \
    call_varint_decode_hwy_portable_wmacclib \
    call_varint_decode_hwy_portable_nomask \
    call_varint_decode_hwy_portable \
    --throughput-max 2200

