#!/bin/bash
# sweep.sh <script.py> <tag-prefix> <cfg>...   -- one interactive controller run per CFG dict, a summary line each
s=$1; p=$2; shift 2; i=0
for cfg in "$@"; do
  i=$((i+1))
  out=$(TAG=$p$i CFG="$cfg" python3 -u $s 2>&1)
  res=$(echo "$out" | grep -E "^WIN at|LOST at|FAIL" | tr '\n' ' ')
  as=$(echo "$out" | grep -m1 "assault at" | sed 's/  assault at //')
  mf=$(echo "$out" | grep -oE "foes=[0-9]+" | cut -d= -f2 | sort -n | head -1)
  echo "$p$i: $res | assault: $as | min foes $mf | $cfg"
done
