#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
OUT="$ROOT/firmware/common/test/build"
mkdir -p "$OUT"

gcc -std=c11 -Wall -Wextra -Werror \
    -I"$ROOT/firmware/common/Inc" \
    -I"$ROOT/firmware/gateway_f407/App/Inc" \
    "$ROOT/firmware/common/test/test_w2.c" \
    "$ROOT/firmware/common/Src/crc16.c" \
    "$ROOT/firmware/common/Src/can_proto.c" \
    "$ROOT/firmware/common/Src/app_node_proto.c" \
    "$ROOT/firmware/gateway_f407/App/Src/app_gateway.c" \
    "$ROOT/firmware/common/Src/log.c" \
    -o "$OUT/test_w2.exe"

"$OUT/test_w2.exe"

gcc -std=c11 -Wall -Wextra -Werror \
    -I"$ROOT/firmware/common/Inc" \
    -I"$ROOT/firmware/node_boot_f103/App/Inc" \
    "$ROOT/firmware/common/test/test_w3.c" \
    "$ROOT/firmware/node_boot_f103/App/Src/boot_meta.c" \
    "$ROOT/firmware/common/Src/crc16.c" \
    -o "$OUT/test_w3.exe"

"$OUT/test_w3.exe"

gcc -std=c11 -Wall -Wextra -Werror \
    -I"$ROOT/firmware/common/Inc" \
    "$ROOT/firmware/common/test/test_w4.c" \
    "$ROOT/firmware/common/Src/ota_proto.c" \
    "$ROOT/firmware/common/Src/crc16.c" \
    -o "$OUT/test_w4.exe"

"$OUT/test_w4.exe"

gcc -std=c11 -Wall -Wextra -Werror \
    -I"$ROOT/firmware/common/Inc" \
    -I"$ROOT/firmware/node_a_app_f103/App/Inc" \
    "$ROOT/firmware/common/test/test_w4_node.c" \
    "$ROOT/firmware/common/Src/app_update.c" \
    "$ROOT/firmware/common/Src/ota_proto.c" \
    "$ROOT/firmware/common/Src/crc16.c" \
    -o "$OUT/test_w4_node.exe"

"$OUT/test_w4_node.exe"

gcc -std=c11 -Wall -Wextra -Werror \
    -I"$ROOT/firmware/common/Inc" \
    -I"$ROOT/firmware/node_a_app_f103/App/Inc" \
    -I"$ROOT/firmware/node_boot_f103/App/Inc" \
    "$ROOT/firmware/common/test/test_w4_flash.c" \
    "$ROOT/firmware/common/Src/app_flash.c" \
    "$ROOT/firmware/node_boot_f103/App/Src/boot_meta.c" \
    "$ROOT/firmware/common/Src/crc16.c" \
    -o "$OUT/test_w4_flash.exe"

"$OUT/test_w4_flash.exe"

gcc -std=c11 -Wall -Wextra -Werror \
    -I"$ROOT/firmware/common/Inc" \
    -I"$ROOT/firmware/node_boot_f103/App/Inc" \
    "$ROOT/firmware/common/test/test_w4_boot.c" \
    "$ROOT/firmware/node_boot_f103/App/Src/boot_update.c" \
    "$ROOT/firmware/node_boot_f103/App/Src/boot_meta.c" \
    "$ROOT/firmware/common/Src/ota_proto.c" \
    "$ROOT/firmware/common/Src/crc16.c" \
    -o "$OUT/test_w4_boot.exe"

"$OUT/test_w4_boot.exe"

gcc -std=c11 -Wall -Wextra -Werror \
    -I"$ROOT/firmware/common/Inc" \
    -I"$ROOT/firmware/gateway_f407/App/Inc" \
    "$ROOT/firmware/common/test/test_w4_gateway.c" \
    "$ROOT/firmware/gateway_f407/App/Src/app_ota_rx.c" \
    "$ROOT/firmware/gateway_f407/App/Src/app_ota_tx.c" \
    "$ROOT/firmware/gateway_f407/App/Src/app_ota_sched.c" \
    "$ROOT/firmware/common/Src/ota_proto.c" \
    "$ROOT/firmware/common/Src/crc16.c" \
    -o "$OUT/test_w4_gateway.exe"

"$OUT/test_w4_gateway.exe"

gcc -std=c11 -Wall -Wextra -Werror \
    -I"$ROOT/firmware/common/Inc" \
    -I"$ROOT/firmware/gateway_f407/App/Inc" \
    "$ROOT/firmware/common/test/test_w5_dual.c" \
    "$ROOT/firmware/gateway_f407/App/Src/app_ota_rx.c" \
    "$ROOT/firmware/gateway_f407/App/Src/app_ota_tx.c" \
    "$ROOT/firmware/gateway_f407/App/Src/app_ota_sched.c" \
    "$ROOT/firmware/common/Src/app_update.c" \
    "$ROOT/firmware/common/Src/ota_proto.c" \
    "$ROOT/firmware/common/Src/crc16.c" \
    -o "$OUT/test_w5_dual.exe"

"$OUT/test_w5_dual.exe"

gcc -std=c11 -Wall -Wextra -Werror \
    -I"$ROOT/firmware/common/Inc" \
    -I"$ROOT/firmware/gateway_f407/App/Inc" \
    "$ROOT/firmware/common/test/test_w5_resume.c" \
    "$ROOT/firmware/gateway_f407/App/Src/app_ota_tx.c" \
    "$ROOT/firmware/common/Src/app_update.c" \
    "$ROOT/firmware/common/Src/ota_proto.c" \
    "$ROOT/firmware/common/Src/crc16.c" \
    -o "$OUT/test_w5_resume.exe"

"$OUT/test_w5_resume.exe"

gcc -std=c11 -Wall -Wextra -Werror \
    -I"$ROOT/firmware/common/Inc" \
    -I"$ROOT/firmware/node_a_app_f103/App/Inc" \
    -I"$ROOT/firmware/node_boot_f103/App/Inc" \
    "$ROOT/firmware/common/test/test_w4_e2e.c" \
    "$ROOT/firmware/common/Src/app_update.c" \
    "$ROOT/firmware/common/Src/app_flash.c" \
    "$ROOT/firmware/node_boot_f103/App/Src/boot_update.c" \
    "$ROOT/firmware/node_boot_f103/App/Src/boot_meta.c" \
    "$ROOT/firmware/common/Src/ota_proto.c" \
    "$ROOT/firmware/common/Src/crc16.c" \
    -o "$OUT/test_w4_e2e.exe"

"$OUT/test_w4_e2e.exe"

gcc -std=c11 -Wall -Wextra -Werror     -I"$ROOT/firmware/common/Inc"     -I"$ROOT/firmware/node_a_app_f103/App/Inc"     -I"$ROOT/firmware/node_boot_f103/App/Inc"     "$ROOT/firmware/common/test/test_w6_rollback.c"     "$ROOT/firmware/common/Src/app_flash.c"     "$ROOT/firmware/node_boot_f103/App/Src/boot_update.c"     "$ROOT/firmware/node_boot_f103/App/Src/boot_meta.c"     "$ROOT/firmware/common/Src/crc16.c"     -o "$OUT/test_w6_rollback.exe"

"$OUT/test_w6_rollback.exe"

gcc -std=c11 -Wall -Wextra -Werror \
    -I"$ROOT/firmware/common/Inc" \
    "$ROOT/firmware/common/test/test_w7_progress.c" \
    "$ROOT/firmware/common/Src/ota_proto.c" \
    "$ROOT/firmware/common/Src/crc16.c" \
    -o "$OUT/test_w7_progress.exe"

"$OUT/test_w7_progress.exe"
