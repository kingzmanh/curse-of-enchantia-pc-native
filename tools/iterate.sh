#!/bin/bash
# run hidden; while it reports missing code, add the address to extra_mz.txt, recompile, rebuild
cd "$(dirname "$0")/.."
F=${1:-600}; shift
for i in $(seq 1 30); do
  rm -f misses.txt
  timeout 120 ./enchantia.exe --hidden $F "$@" > /dev/null 2>&1
  if [ -s misses.txt ]; then
    cat misses.txt >> tools/extra_mz.txt; echo "iter $i: added $(tr '\n' ' ' < misses.txt)"
    python tools/recompmz.py game/CURSE.EXE src/gen | head -1
    mingw32-make -j8 2>&1 | grep -E " error" | head -3
  else
    echo "iter $i: $(tail -2 enchantia.log | tr '\n' ' ')"; break
  fi
done
