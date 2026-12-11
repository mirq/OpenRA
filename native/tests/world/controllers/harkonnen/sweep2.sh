#!/bin/bash
# sweep2.sh <script.py> <tag-prefix> <cfg>... -- like sweep.sh, plus the 'threat' lines at 10000/20000/30000 ticks
s=$1; p=$2; shift 2; i=0
for cfg in "$@"; do
  i=$((i+1))
  out=$(THREAT=1 TAG=$p$i CFG="$cfg" python3 -u $s 2>&1)
  res=$(echo "$out" | grep -E "^WIN at|LOST at|FAIL" | tr '\n' ' ')
  th=$(echo "$out" | grep -E "threat t=(10|20|30|40)088|threat t=(10|20|30|40)030" | sed 's/.*; mine/mine/' | cut -c1-30 | tr '\n' '|')
  echo "$p$i: $res | $th | ${cfg:0:200}"
done
