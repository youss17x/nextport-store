#!/usr/bin/env bash
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
PC5="/home/neymar/projects/PC5"
B="$PC5/.build"
PW="$B/prospero-win"
FOUNDATION="$PW/.deps/ps5-native-app-boilerplate"
SDK="$FOUNDATION/.deps/native/ps5-payload-sdk"
TOOL=$(ls "$FOUNDATION/build/host/ps5-native-tool-"* | head -n 1)
LAYOUT="$FOUNDATION/tooling/native/ps5-pie.ld"
CRT_OBJ="$PW/build/native/obj/app_crt.o"
FT_INC="$B/freetype-src/include"
FT_LIB="$PW/.deps/wine-ps5/freetype/libfreetype.a"

TITLE_ID="PPSA13099"
OUT_BUILD="$HERE/build"
OUT_APP="$HERE/$TITLE_ID"

mkdir -p "$OUT_BUILD" "$OUT_APP/sce_sys" "$OUT_APP/sce_module" "$OUT_APP/assets"

WORKER_KEY="${NP_WORKER_KEY:-}"
if [ -z "$WORKER_KEY" ] && [ -f "$HERE/.worker_key" ]; then
    WORKER_KEY="$(tr -d '\r\n' < "$HERE/.worker_key")"
fi

python3 - "$WORKER_KEY" "$OUT_BUILD/np_worker_key_gen.h" <<'PYEOF'
import sys
key = sys.argv[1].encode("utf-8")
out_path = sys.argv[2]
enc = [b ^ (0x5A ^ ((i * 0x2D + 0x13) & 0xFF)) for i, b in enumerate(key)]
with open(out_path, "w", encoding="utf-8") as f:
    f.write("#ifndef NP_WORKER_KEY_GEN_H\n#define NP_WORKER_KEY_GEN_H\n")
    f.write("#include <stddef.h>\n#include <stdint.h>\n")
    if enc:
        arr = ", ".join(f"0x{x:02x}" for x in enc)
        f.write(f"static const uint8_t k_np_wkey_enc[{len(enc)}] = {{ {arr} }};\n")
        f.write(f"static const size_t k_np_wkey_len = {len(enc)};\n")
    else:
        f.write("static const uint8_t k_np_wkey_enc[1] = { 0 };\n")
        f.write("static const size_t k_np_wkey_len = 0;\n")
    f.write("#endif\n")
PYEOF

CC=(env PS5_PAYLOAD_SDK="$SDK" sh "$FOUNDATION/tooling/prospero-clang18")
CFLAGS=(
    -std=c11 -O2 -Wall -Wextra
    -ffunction-sections -fdata-sections
    -I"$HERE/src"
    -I"$OUT_BUILD"
    -I"$FT_INC"
)

SRCS=(main.c np_gfx.c np_pad.c np_net.c np_ime.c np_audio.c)
OBJS=()

for s in "${SRCS[@]}"; do
    obj="$OUT_BUILD/${s%.c}.o"
    echo "==> Compiling $s"
    "${CC[@]}" "${CFLAGS[@]}" -c "$HERE/src/$s" -o "$obj"
    OBJS+=("$obj")
done

echo "==> Linking NextPort Store llvm-pie.elf"
"$SDK/bin/prospero-lld" -T "$LAYOUT" --eh-frame-hdr -e _start \
    --gc-sections \
    -o "$OUT_BUILD/llvm-pie.elf" \
    "$CRT_OBJ" "${OBJS[@]}" "$FT_LIB" \
    --as-needed \
    "$SDK/target/lib/libkernel.so" \
    "$SDK/target/lib/libSceLibcInternal.so" \
    "$SDK/target/lib/libSceVideoOut.so" \
    "$SDK/target/lib/libSceAudioOut.so" \
    "$SDK/target/lib/libScePad.so" \
    "$SDK/target/lib/libSceUserService.so" \
    "$SDK/target/lib/libSceSystemService.so" \
    "$SDK/target/lib/libSceSysmodule.so" \
    "$SDK/target/lib/libSceNet.so" \
    "$SDK/target/lib/libSceSsl.so" \
    "$SDK/target/lib/libSceHttp2.so" \
    "$SDK/target/lib/libSceAppInstUtil.so"

echo "==> Converting to eboot.elf and signing eboot.bin (Prospero 0xEEF51454)"
"$TOOL" link --in "$OUT_BUILD/llvm-pie.elf" --out "$OUT_BUILD/eboot.elf" \
    --stub-dir "$SDK/target/lib" --module-sdk 0x02000009 \
    --companion-sdk 0x08050001 --file-name eboot.elf

"$TOOL" self --sign --in "$OUT_BUILD/eboot.elf" --out "$OUT_APP/eboot.bin" \
    --magic 0xEEF51454
chmod 755 "$OUT_APP/eboot.bin"

echo "==> Building NextPort BGFT Helper payload (np_bgft_helper.elf) with ps5-payload-sdk (up to FW 14.42) + mbedTLS 3.6.7"
SDK_HELPER="/home/neymar/ps5-payload-sdk-1442/ps5-payload-sdk"
[ -d "$SDK_HELPER" ] || SDK_HELPER="/home/neymar/ps5-payload-sdk-v0.50/ps5-payload-sdk"
[ -d "$SDK_HELPER" ] || SDK_HELPER="$SDK"
MBED_INC="/home/neymar/projects/PC5/.build/mbedtls-3.6.7/include"
MBED_CFG="/home/neymar/projects/PC5/title/pc5_mbedtls_config.h"
MBED_LIB="/home/neymar/projects/PC5/.build/mbedtls-ps5/libmbedtls-pc5.a"
env PS5_PAYLOAD_SDK="$SDK_HELPER" "$SDK_HELPER/bin/prospero-clang" \
    -std=c11 -O2 -Wall -Wextra \
    -DMBEDTLS_USER_CONFIG_FILE="\"$MBED_CFG\"" \
    -I"$HERE/src" \
    -I"$MBED_INC" \
    "$HERE/src/np_bgft_helper.c" \
    "$MBED_LIB" \
    -o "$OUT_APP/assets/np_bgft_helper.elf"
chmod 755 "$OUT_APP/assets/np_bgft_helper.elf"

echo "==> Done: $OUT_APP/eboot.bin ($(stat -c%s "$OUT_APP/eboot.bin") bytes), np_bgft_helper.elf ($(stat -c%s "$OUT_APP/assets/np_bgft_helper.elf") bytes)"
