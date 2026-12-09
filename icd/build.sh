#!/bin/bash
set -euo pipefail

HB="$(cd "$(dirname "$0")" && pwd)"
D="${MUSTANG_WORK_DIR:-$(cd "$HB/.." && pwd)}"
LH="${LIBHYBRIS_DIR:-$D/libhybris/hybris}"
AH="${ANDROID_HEADERS_DIR:-$D/android-headers}"
SR="${ARM64_SYSROOT:-$D/arm64_sysroot}"
OUT="${OUT_DIR:-$HB/out}"
rm -rf "$OUT"
mkdir -p "$OUT/obj_common" "$OUT/obj_q" "$OUT/lib/libhybris/linker" "$OUT/icd"

CC="clang --target=aarch64-linux-gnu --sysroot=$SR -fuse-ld=lld"
CXX="clang++ --target=aarch64-linux-gnu --sysroot=$SR -fuse-ld=lld"
GCC_DIR="$SR/usr/lib/gcc/aarch64-linux-gnu/14"
CXX_INC="-isystem $SR/usr/include/c++/14 -isystem $SR/usr/include/aarch64-linux-gnu/c++/14 -isystem $SR/usr/include/c++/14/backward"
LD_PATHS="-B$GCC_DIR -L$GCC_DIR -L$SR/usr/lib/aarch64-linux-gnu"

COMMON_INC="-I$HB -I$LH/include -I$LH/common -I$AH"

echo "=== [1/3] Building libhybris-common.so.1 ==="
COMMON_C=(
    "$LH/common/hooks.c"
    "$LH/common/hooks_shm.c"
    "$LH/common/strlcpy.c"
    "$LH/common/strlcat.c"
    "$LH/common/logging.c"
    "$LH/common/native_handle.c"
    "$LH/common/sysconf.c"
    "$LH/common/legacy_properties/properties.c"
    "$LH/common/legacy_properties/cache.c"
)
OBJS_C=()
for src in "${COMMON_C[@]}"; do
    obj="$OUT/obj_common/$(basename "$src").o"
    $CC -fPIC -O2 -D_GNU_SOURCE -D_FORTIFY_SOURCE=2 -Wno-deprecated-declarations -DNO_RUNTIME_PROPERTY_CACHE $COMMON_INC -c "$src" -o "$obj"
    OBJS_C+=("$obj")
done
$CXX -fPIC -O2 -std=gnu++11 $CXX_INC $COMMON_INC -c "$LH/common/dso_handle_counters.cpp" -o "$OUT/obj_common/dso_handle_counters.cpp.o"
OBJS_C+=("$OUT/obj_common/dso_handle_counters.cpp.o")

$CXX -shared -Wl,-soname,libhybris-common.so.1 $LD_PATHS \
    -o "$OUT/lib/libhybris-common.so.1" "${OBJS_C[@]}" -ldl -lpthread -lrt -lm
ln -sfn libhybris-common.so.1 "$OUT/lib/libhybris-common.so"

echo "=== [2/3] Building q.so (Android Q/11+ Bionic linker) ==="
QDIR="$LH/common/q"
Q_INC="-I$HB -I$QDIR -I$LH/include -I$LH/common -I$QDIR/bionic/libc -I$QDIR/bionic/libc/include -I$AH"
Q_DEFS="-D_USING_LIBCXX -DHAS_ANDROID_11_0_0 -DDEFAULT_HYBRIS_LD_LIBRARY_PATH=\"/opt/mustang-android/vendor/lib64/hw:/opt/mustang-android/vendor/lib64/egl:/opt/mustang-android/vendor/lib64:/opt/mustang-android/system/lib64:/opt/mustang-android/apex/com.android.runtime/lib64/bionic\""

Q_CPP=(
    "$QDIR/hybris_compat.cpp"
    "$QDIR/bionic/libc/bionic/bionic_call_ifunc_resolver.cpp"
    "$QDIR/dlfcn.cpp"
    "$QDIR/linker_allocator.cpp"
    "$QDIR/linker_block_allocator.cpp"
    "$QDIR/linker.cpp"
    "$QDIR/linker_cfi.cpp"
    "$QDIR/linker_config.cpp"
    "$QDIR/linker_dlwarning.cpp"
    "$QDIR/linker_gdb_support.cpp"
    "$QDIR/linker_globals.cpp"
    "$QDIR/linker_logger.cpp"
    "$QDIR/linker_main.cpp"
    "$QDIR/linker_mapped_file_fragment.cpp"
    "$QDIR/linker_memory.cpp"
    "$QDIR/linker_namespaces.cpp"
    "$QDIR/linker_phdr.cpp"
    "$QDIR/linker_sdk_versions.cpp"
    "$QDIR/linker_soinfo.cpp"
    "$QDIR/linker_tls.cpp"
    "$QDIR/linker_utils.cpp"
    "$QDIR/rt.cpp"
    "$QDIR/bionic/libc/bionic/bionic_elf_tls.cpp"
    "$QDIR/bionic/libc/bionic/bionic_allocator.cpp"
)
OBJS_Q=()
for src in "${Q_CPP[@]}"; do
    obj="$OUT/obj_q/$(basename "$src").o"
    $CXX -fPIC -O2 -std=gnu++11 -fno-stack-protector $CXX_INC $Q_INC $Q_DEFS -c "$src" -o "$obj"
    OBJS_Q+=("$obj")
done
for src in "$LH/common/strlcpy.c" "$LH/common/strlcat.c"; do
    obj="$OUT/obj_q/$(basename "$src").o"
    $CC -fPIC -O2 -std=gnu99 -fno-stack-protector $Q_INC $Q_DEFS -c "$src" -o "$obj"
    OBJS_Q+=("$obj")
done
$CC -fPIC -O2 -fno-stack-protector $Q_INC $Q_DEFS -c "$QDIR/tlsdesc_resolver.S" -o "$OUT/obj_q/tlsdesc_resolver.S.o"
OBJS_Q+=("$OUT/obj_q/tlsdesc_resolver.S.o")

$CXX -shared $LD_PATHS -o "$OUT/lib/libhybris/linker/q.so" "${OBJS_Q[@]}" -lpthread -ldl -lsupc++

echo "=== [3/3] Building libvulkan_mustang_pvr.so (Khronos Vulkan ICD + Wayland/X11 WSI + BC1-BC7 SW decode) ==="
$CC -fPIC -O3 -shared -I"$HB/stub_inc" $LD_PATHS \
    -Wl,-z,nodelete -Wl,-rpath,/opt/mustang-android/hybris/lib \
    "$HB/vulkan_mustang_pvr.c" "$HB/wayland_wsi.c" "$HB/bcn_emu.c" \
    -L"$OUT/lib" -lhybris-common -lpthread -ldl \
    -o "$OUT/icd/libvulkan_mustang_pvr.so"

ls -lh "$OUT/lib/libhybris-common.so.1" "$OUT/lib/libhybris/linker/q.so" "$OUT/icd/libvulkan_mustang_pvr.so"
echo "BUILD_ALL_OK"
