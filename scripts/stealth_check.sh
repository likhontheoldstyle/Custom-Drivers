#!/system/bin/sh
# RT-Dev on-device verifier. 0 = all checks pass.
PASS=0; FAIL=0
ck() { # ck <desc> <expected-empty-or-value> <actual>
  if [ "$2" = "$3" ]; then echo "  PASS  $1"; PASS=$((PASS+1));
  else echo "  FAIL  $1 (want='$2' got='$3')"; FAIL=$((FAIL+1)); fi
}
NODE="$(cat /data/local/tmp/rtdev_node 2>/dev/null)"
[ -n "$NODE" ] || { echo "no /data/local/tmp/rtdev_node — load first"; exit 1; }

echo "== module visibility =="
ck "/proc/modules clean"      "" "$(grep -c rtdev /proc/modules 2>/dev/null)"
ck "lsmod clean"              "" "$(lsmod 2>/dev/null | grep -c rtdev)"
ck "/sys/module clean"        "" "$(ls -d /sys/module/rtdev 2>/dev/null | wc -l | tr -d ' ')"
ck "/proc/kallsyms clean"     "0" "$(grep -c ' rtdev_' /proc/kallsyms 2>/dev/null)"
ck "kptr_restrict"            "2" "$(cat /proc/sys/kernel/kptr_restrict)"
ck "dmesg_restrict"           "1" "$(cat /proc/sys/kernel/dmesg_restrict)"
ck "last_unloaded cleared"    "" "$(grep -o '\[last unloaded:.*\]' /proc/modules)"

echo "== taint =="
T="$(cat /proc/sys/kernel/tainted)"
ck "no OOT bit (12)"  "0" "$(( (T >> 12) & 1 ))"
ck "no unsigned bit (13)" "0" "$(( (T >> 13) & 1 ))"

echo "== dmesg =="
ck "dmesg has no rtdev" "0" "$(dmesg 2>/dev/null | grep -c -i rtdev)"

echo "== node =="
ck "node exists"      "1" "$([ -e "/dev/$NODE" ] && echo 1 || echo 0)"
ck "name shape"       "1" "$(echo "$NODE" | grep -cE '^[a-z0-9]{6}$')"
ck "mode 0600"        "600" "$(stat -c %a "/dev/$NODE" 2>/dev/null)"
ck "owner 0:0"        "0:0" "$(stat -c %u:%g "/dev/$NODE" 2>/dev/null)"
ck "char device"      "c" "$(stat -c %F "/dev/$NODE" 2>/dev/null | cut -c1)"

echo "== ioctl =="
: < "/dev/$NODE" 2>/dev/null; ck "node openable" "0" "$?"

echo
echo "passed=$PASS failed=$FAIL"
[ "$FAIL" -eq 0 ]
