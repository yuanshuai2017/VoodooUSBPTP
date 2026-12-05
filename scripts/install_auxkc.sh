#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build"
KC="/Library/KernelCollections/AuxiliaryKernelExtensions.kc"
KEXTS=(VoodooInput.kext VoodooUSBPTP.kext)

rebuild_auxkc() {
  echo "== Rebuilding Auxiliary Kernel Collection =="
  local KA=(--allow-missing-kdk)
  [ -f /System/Library/Kernels/kernel ] && KA+=(--kernel /System/Library/Kernels/kernel)
  local LOG
  LOG=$(mktemp -t vusbptp_auxkc)
  if sudo kmutil create -n aux --volume-root / "${KA[@]}" \
       -B /System/Library/KernelCollections/BootKernelExtensions.kc \
       -S /System/Library/KernelCollections/SystemKernelExtensions.kc \
       --repository /Library/Extensions -A "$KC.new" -z >"$LOG" 2>&1 \
     && [ -s "$KC.new" ]; then
    sudo mv -f "$KC.new" "$KC"
    echo "  ok    $KC rebuilt (log: $LOG)"
  else
    sudo rm -f "$KC.new"
    echo "  FAIL  kmutil failed; previous AuxKC unchanged. Log: $LOG"
    tail -n 30 "$LOG" || true
    exit 1
  fi
}

if [ "${1:-}" = "--uninstall" ]; then
  echo "== Removing ${KEXTS[*]} from /Library/Extensions =="
  for k in "${KEXTS[@]}"; do
    sudo rm -rf "/Library/Extensions/$k"
  done
  rebuild_auxkc
  echo "Uninstalled OK. Reboot to complete."
  exit 0
fi

for k in "${KEXTS[@]}"; do
  [ -d "$BUILD/$k" ] || { echo "ERROR: missing $BUILD/$k (run python3 build.py first)"; exit 1; }
done

echo "== Installing ${KEXTS[*]} to /Library/Extensions =="
for k in "${KEXTS[@]}"; do
  DST="/Library/Extensions/$k"
  sudo rm -rf "$DST.new"
  sudo ditto "$BUILD/$k" "$DST.new"
  sudo xattr -dr com.apple.quarantine "$DST.new" 2>/dev/null || true
  sudo chown -R root:wheel "$DST.new"
  sudo chmod -R go-w "$DST.new"
  sudo /usr/bin/codesign -f -s - "$DST.new"
  sudo rm -rf "$DST"
  sudo mv "$DST.new" "$DST"
  echo "  installed $DST"
done

rebuild_auxkc

echo ""
echo "Installed VoodooInput.kext + VoodooUSBPTP.kext OK."
echo "  emergency boot-arg: -vusbptpoff (trackpad) / -hidfixoff (IOHIDDevice patch)"
echo "  uninstall command : $0 --uninstall"
echo "Reboot to activate native macOS trackpad."
