#!/bin/bash
# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
# all.sh: the ends of the test kernel, one Bochs start each
mkdir -p /w/log
for e in double cf9 kbd hlt loop; do
  bash /w/test/run.sh tk-$e tk 28 2 end=$e "hold=0" > /w/log/out-$e.txt 2>&1
  echo "== $e"; sed -n '/TK last step/,$p' /w/log/run-tk-$e.txt | cut -c1-190 | grep -v "^.\?\[hv [0-9.]*\]   [EFGLS]" | head -${LINES_:-14}
done
# the log over a warm reset: the machine resets 2 s after the triple fault, the second start saves it
bash /w/test/run.sh tk-reset tk 40 2 end=triple "hold=2" > /w/log/out-reset.txt 2>&1
echo "== reset"; grep -n "log of the last run\|resets in\|TRIPLE" /w/log/run-tk-reset.txt | cut -c1-200; ls -la /w/log/run-tk-reset*
