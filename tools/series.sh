#!/usr/bin/env bash
# usage: series.sh <port> <tag> <budget...>   -> results/<tag>_<n>_b<budget>.json  (n = run order)
port=$1; tag=$2; shift 2; n=0
for b in "$@"; do n=$((n+1)); python3 "$(dirname "$0")/bench.py" "$port" "results/${tag}_${n}_b${b}.json" "$b" 11500 13500 > "results/${tag}_${n}_b${b}.log" 2>&1; done
