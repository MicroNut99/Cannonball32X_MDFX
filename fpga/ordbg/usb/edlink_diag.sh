#!/bin/bash
# edlink_diag.sh - why the Mega EverDrive PRO's USB link does not answer on Linux, step by step.
#   ./edlink_diag.sh          look only: changes nothing on this PC
#   sudo ./edlink_diag.sh fix  the usual fixes: the port's rights (udev rule), ModemManager kept off it, cdc_acm loaded
# Console ON, at the EverDrive's file list (its menu), USB cable straight into the PC (no hub). Writes
# edlink_diag_<date>.txt beside this script: send that file to Claude.
cd "$(dirname "$0")"
OUT="edlink_diag_$(date +%Y%m%d_%H%M%S).txt"
exec > >(tee "$OUT") 2>&1
ok()   { echo "  OK    $*"; }
bad()  { echo "  FAIL  $*"; FAILS=$((FAILS+1)); }
note() { echo "  ..    $*"; }
FAILS=0
echo "==== edlink diag $(date)   $(uname -sr)   $(. /etc/os-release 2>/dev/null; echo "$PRETTY_NAME")"
[ "$(id -u)" = 0 ] && note "running as root"

if [ "$1" = fix ]; then
  [ "$(id -u)" = 0 ] || { echo "fix needs root: sudo ./edlink_diag.sh fix"; exit 1; }
  echo "== fix"
  cat > /etc/udev/rules.d/99-everdrive.rules <<'R'
# Mega EverDrive PRO (krikzz, STM32 virtual COM port): anyone may open it, ModemManager leaves it alone
SUBSYSTEM=="tty", ATTRS{idVendor}=="0483", ATTRS{idProduct}=="5740", MODE="0666", ENV{ID_MM_DEVICE_IGNORE}="1"
SUBSYSTEM=="usb", ATTRS{idVendor}=="0483", ATTRS{idProduct}=="5740", MODE="0666", ENV{ID_MM_DEVICE_IGNORE}="1"
R
  ok "wrote /etc/udev/rules.d/99-everdrive.rules"
  udevadm control --reload-rules && udevadm trigger && ok "udev rules reloaded"
  modprobe cdc_acm && ok "cdc_acm loaded"
  if systemctl is-active --quiet ModemManager 2>/dev/null; then
    systemctl stop ModemManager && ok "ModemManager stopped (it probes new serial ports and can lock the EverDrive)"
    note "to keep it off for good: sudo systemctl disable ModemManager"
  fi
  [ -n "$SUDO_USER" ] && usermod -aG dialout "$SUDO_USER" && ok "$SUDO_USER added to dialout (log out and in once)"
  echo "== now unplug the USB cable, plug it in again, and run ./edlink_diag.sh (without fix)"
  exit 0
fi

echo "== 1. the programs"
command -v mono > /dev/null && ok "mono $(mono --version | head -1 | sed 's/.*version \([^ ]*\).*/\1/')" \
  || bad "mono missing: sudo apt install mono-runtime   (edlink.exe is a .NET program)"
[ -f edlink.exe ] && ok "edlink.exe $(md5sum edlink.exe | cut -c1-32)" || bad "edlink.exe is not beside this script"

echo "== 2. the cable: does Linux see the EverDrive?"
if command -v lsusb > /dev/null; then
  L=$(lsusb | grep -i -E "0483:5740|krikzz|everdrive|STMicro")
  [ -n "$L" ] && ok "lsusb: $L" || { bad "lsusb shows no EverDrive (STM 0483:5740): cable, port, console off, or a charge-only cable"; lsusb | sed 's/^/        /'; }
else note "lsusb missing (sudo apt install usbutils)"; fi
note "the kernel's last USB lines:"
(dmesg 2>/dev/null || journalctl -k -n 400 --no-pager 2>/dev/null) | grep -i -E "usb|cdc_acm|ttyACM" | tail -15 | sed 's/^/        /'
[ -z "$(dmesg 2>/dev/null | head -1)" ] && note "(dmesg needs root here: sudo ./edlink_diag.sh shows more)"

echo "== 3. the port"
lsmod | grep -q "^cdc_acm" && ok "cdc_acm loaded" || note "cdc_acm not listed (built in, or missing: sudo modprobe cdc_acm)"
PORTS=$(ls /dev/ttyACM* /dev/ttyUSB* 2>/dev/null)
[ -n "$PORTS" ] && ok "serial ports: $PORTS" || bad "no /dev/ttyACM*: the EverDrive's port did not appear"
ls -l /dev/serial/by-id/ 2>/dev/null | sed 's/^/        /'
for P in $PORTS; do
  ls -l "$P" | sed 's/^/        /'
  [ -r "$P" ] && [ -w "$P" ] && ok "$P: this user may open it" \
    || bad "$P: no right to open it (sudo chmod a+rw $P for now; sudo ./edlink_diag.sh fix for good)"
  U=$(command -v fuser > /dev/null && fuser "$P" 2>/dev/null)
  [ -n "$U" ] && { bad "$P is held open by process(es):$U"; ps -o pid,comm,args -p $U 2>/dev/null | sed 's/^/        /'; } || ok "$P: no other program holds it"
done
id -nG | grep -qw dialout && ok "$(id -un) is in dialout" || note "$(id -un) is not in dialout (fine if the port is a+rw)"
if systemctl is-active --quiet ModemManager 2>/dev/null; then
  bad "ModemManager is running: it opens new serial ports and sends modem commands - the EverDrive may hang or not answer (fix: sudo ./edlink_diag.sh fix)"
else ok "ModemManager not running"; fi
command -v brltty > /dev/null && systemctl is-active --quiet brltty 2>/dev/null && bad "brltty is running: it grabs USB serial ports (sudo apt remove brltty)"

echo "== 4. edlink"
if command -v mono > /dev/null && [ -f edlink.exe ]; then
  for P in $PORTS; do
    note "edlink .link --port $P devinf   (10 s at most)"
    timeout 10 mono edlink.exe .link --port "$P" devinf 2>&1 | sed 's/^/        /'
    R=${PIPESTATUS[0]}
    [ "$R" = 0 ] && ok "devinf answered on $P" || bad "devinf on $P: exit $R ($([ "$R" = 124 ] && echo 'no answer in 10 s: the menu not running, or the port taken' || echo 'see above'))"
  done
  note "edlink devinf with its own port scan (10 s at most)"
  timeout 10 mono edlink.exe devinf 2>&1 | sed 's/^/        /'
  R=${PIPESTATUS[0]}
  [ "$R" = 0 ] && { ok "devinf answered"; note "speed test (20 s at most):"; timeout 20 mono edlink.exe usbspd 2>&1 | tail -5 | sed 's/^/        /'; } \
    || bad "devinf (scan): exit $R"
fi

echo "== $FAILS problem(s). Send $OUT to Claude."
[ $FAILS = 0 ] && echo "   The link answers: ./or_usb.sh in the USB kit should work again."
