#!/usr/bin/env bash
set -euo pipefail

REPO_WIN="/mnt/c/Users/robbie/src/dm5-project"
QEMU_SRC="/home/robbie/src/dm5-qemu"

cp "$REPO_WIN/emulator/qemu/hw/arm/olympus_dm5.c" "$QEMU_SRC/hw/arm/olympus_dm5.c"

if ! grep -q "olympus_dm5.c" "$QEMU_SRC/hw/arm/meson.build"; then
    python3 - <<'PY'
p = "/home/robbie/src/dm5-qemu/hw/arm/meson.build"
s = open(p).read()
needle = "hw_arch += {'arm': arm_ss}"
assert needle in s, "meson.build anchor not found"
s = s.replace(needle, "arm_ss.add(when: 'CONFIG_OLYMPUS_DM5', if_true: files('olympus_dm5.c'))\n\n" + needle, 1)
open(p, "w").write(s)
PY
fi

if ! grep -q "config OLYMPUS_DM5" "$QEMU_SRC/hw/arm/Kconfig"; then
    cat >> "$QEMU_SRC/hw/arm/Kconfig" <<'EOF'

config OLYMPUS_DM5
    bool
    default y
    depends on TCG && ARM
EOF
fi

if ! grep -q "CONFIG_OLYMPUS_DM5=y" "$QEMU_SRC/configs/devices/arm-softmmu/default.mak"; then
    echo "CONFIG_OLYMPUS_DM5=y" >> "$QEMU_SRC/configs/devices/arm-softmmu/default.mak"
fi

cd "$QEMU_SRC/build"
ninja qemu-system-arm
echo "DM5_QEMU_BUILD_OK"
