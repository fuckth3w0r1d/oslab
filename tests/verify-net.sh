#!/usr/bin/env bash
# Run from the xv6 root. Keep evidence outside the tree: make grade cleans *.pcap.
set -euo pipefail
export LC_ALL=C.UTF-8
d=$(mktemp -d "$HOME/lab11-validation-XXXXXXXX")
echo "Evidence: $d"
exec > >(tee "$d/progress.log") 2>&1
trap 'echo "Failed at line $LINENO. See $d for logs."' ERR
git rev-parse HEAD > "$d/commit.txt"
git status --short >> "$d/commit.txt"
for cpu in 3 1; do
  echo "make CPUS=$cpu grade"
  status=0
  make CPUS="$cpu" grade > "$d/grade$cpu.log" 2>&1 || status=$?
  echo "exit=$status" >> "$d/grade$cpu.log"
  tail -4 "$d/grade$cpu.log"
  cp packets.pcap "$d/grade$cpu.pcap"
  cp xv6.out "$d/grade$cpu.xv6"
  test "$status" = 0
  grep -q 'Score: 171/171' "$d/grade$cpu.log"
done
bash tests/host.sh > "$d/host.log" 2>&1
grep '7 passed' "$d/host.log"
for cpu in 3 1; do
  for kind in tcp tcp_link check layer2; do
    echo "python3 tests/$kind.py $cpu"
    timeout 135 python3 -u "tests/$kind.py" "$cpu" > "$d/$kind$cpu.log" 2>&1
    grep 'PASS' "$d/$kind$cpu.log"
    case "$kind" in
      tcp_link) cap=tcp-link$cpu.pcap ;;
      layer2) cap=l2-$cpu.pcap ;;
      *) cap=packets.pcap ;;
    esac
    cp "$cap" "$d/$kind$cpu.pcap"
  done
done
echo "ALL PASS"
