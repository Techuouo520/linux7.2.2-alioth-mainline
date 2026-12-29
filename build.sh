#!/usr/bin/env bash
set -euo pipefail

SRC_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${BUILD_DIR:-$SRC_DIR/build}"
KERNEL_OUT="$BUILD_DIR/kernel"
MODULES_OUT="$BUILD_DIR/modules"
BOOT_OUT="${BOOT_OUT:-$BUILD_DIR/boot/boot.img}"

JOBS="${JOBS:-$(nproc)}"
DEFCONFIG="${DEFCONFIG:-alioth_defconfig}"
DTB_TARGET="qcom/sm8250-xiaomi-alioth.dtb"
IMAGE_PATH="$KERNEL_OUT/arch/arm64/boot/Image.gz"
DTB_PATH="$KERNEL_OUT/arch/arm64/boot/dts/$DTB_TARGET"

# Xiaomi alioth (SM8250) stock ABL Android boot image header v2 parameters
BOOT_HEADER_VERSION="${BOOT_HEADER_VERSION:-2}"
BOOT_PAGESIZE="${BOOT_PAGESIZE:-4096}"
BOOT_BASE="${BOOT_BASE:-0x00000000}"
BOOT_KERNEL_OFFSET="${BOOT_KERNEL_OFFSET:-0x00008000}"
BOOT_RAMDISK_OFFSET="${BOOT_RAMDISK_OFFSET:-0x01000000}"
BOOT_TAGS_OFFSET="${BOOT_TAGS_OFFSET:-0x00000100}"
BOOT_DTB_OFFSET="${BOOT_DTB_OFFSET:-0x01f00000}"
BOOT_OS_VERSION="${BOOT_OS_VERSION:-11.0.0}"
BOOT_OS_PATCH_LEVEL="${BOOT_OS_PATCH_LEVEL:-2021-12}"
CMDLINE="${CMDLINE:-root=PARTLABEL=userdata rootwait rw console=tty0 loglevel=7 fw_devlink.sync_state=timeout}"

kmake() {
    make --no-silent \
        -C "$SRC_DIR" \
        O="$KERNEL_OUT" \
        ARCH=arm64 \
        LLVM=1 \
        LOCALVERSION= \
        "$@"
}

require_cmd() {
    local cmd="$1"
    local hint="${2:-}"
    if ! command -v "$cmd" >/dev/null 2>&1; then
        echo "Error: required command '$cmd' not found.${hint:+ $hint}" >&2
        exit 1
    fi
}

check_kernel_tools() {
    require_cmd make "Install build tools (make, clang, lld, llvm, bc, bison, flex, dtc)."
    require_cmd clang "Install clang/llvm/lld."
    require_cmd ld.lld "Install lld."
}

cmd_defconfig() {
    check_kernel_tools
    mkdir -p "$KERNEL_OUT"
    kmake "$DEFCONFIG"
}

ensure_config() {
    local defconfig_file="$SRC_DIR/arch/arm64/configs/$DEFCONFIG"
    if [[ ! -f "$KERNEL_OUT/.config" || "$defconfig_file" -nt "$KERNEL_OUT/.config" ]]; then
        cmd_defconfig
    else
        kmake olddefconfig
    fi
}

cmd_menuconfig() {
    check_kernel_tools
    mkdir -p "$KERNEL_OUT"
    if [[ ! -f "$KERNEL_OUT/.config" ]]; then
        cmd_defconfig
    fi
    kmake menuconfig
}

cmd_savedefconfig() {
    check_kernel_tools
    if [[ ! -f "$KERNEL_OUT/.config" ]]; then
        echo "Error: $KERNEL_OUT/.config does not exist. Run '$0 defconfig' or '$0 menuconfig' first." >&2
        exit 1
    fi
    kmake savedefconfig
    cp "$KERNEL_OUT/defconfig" "$SRC_DIR/arch/arm64/configs/$DEFCONFIG"
    echo "Updated arch/arm64/configs/$DEFCONFIG ($(wc -l < "$SRC_DIR/arch/arm64/configs/$DEFCONFIG") lines)"
}

cmd_kernel() {
    local force_defconfig=0
    while [[ $# -gt 0 ]]; do
        case "$1" in
            --reconfig)
                force_defconfig=1
                shift
                ;;
            -j|--jobs)
                JOBS="$2"
                shift 2
                ;;
            *)
                echo "Error: unknown option for kernel: $1" >&2
                exit 1
                ;;
        esac
    done

    check_kernel_tools
    mkdir -p "$KERNEL_OUT"
    if [[ "$force_defconfig" -eq 1 ]]; then
        cmd_defconfig
    else
        ensure_config
    fi

    kmake -j"$JOBS" Image.gz modules "$DTB_TARGET"

    local krel
    krel="$(kmake -s kernelrelease)"
    echo ""
    echo "Kernel build complete ($krel):"
    echo "  Image.gz : $IMAGE_PATH"
    echo "  DTB      : $DTB_PATH"
}

cmd_modules() {
    check_kernel_tools
    if [[ ! -f "$IMAGE_PATH" ]]; then
        cmd_kernel
    fi
    rm -rf "$MODULES_OUT"
    mkdir -p "$MODULES_OUT"
    kmake INSTALL_MOD_PATH="$MODULES_OUT" INSTALL_MOD_STRIP=1 modules_install

    local krel
    krel="$(kmake -s kernelrelease)"
    echo ""
    echo "Modules installed to: $MODULES_OUT/lib/modules/$krel"
}

cmd_bootimg() {
    local ramdisk="${INITRD:-${RAMDISK:-}}"
    local no_ramdisk=0
    local no_build=0
    local out_path="$BOOT_OUT"
    local cmdline="$CMDLINE"
    local copy_to="${FLASH_DIR:-}"

    while [[ $# -gt 0 ]]; do
        case "$1" in
            --ramdisk|--initrd)
                ramdisk="$2"
                shift 2
                ;;
            --no-ramdisk)
                no_ramdisk=1
                shift
                ;;
            --cmdline)
                cmdline="$2"
                shift 2
                ;;
            -o|--out)
                out_path="$2"
                shift 2
                ;;
            --copy-to)
                copy_to="$2"
                shift 2
                ;;
            --no-build)
                no_build=1
                shift
                ;;
            *)
                echo "Error: unknown option for bootimg: $1" >&2
                exit 1
                ;;
        esac
    done

    require_cmd mkbootimg "Install 'mkbootimg' package."

    if [[ "$no_ramdisk" -eq 0 ]]; then
        if [[ -z "$ramdisk" ]]; then
            echo "Error: --ramdisk <initrd.img> (or INITRD env var) is required." >&2
            echo "       This repository maintains the kernel only; pass an external initramfs," >&2
            echo "       or pass --no-ramdisk explicitly to pack a kernel+DTB image without ramdisk." >&2
            exit 1
        fi
        if [[ ! -f "$ramdisk" ]]; then
            echo "Error: ramdisk file not found: $ramdisk" >&2
            exit 1
        fi
    fi

    if [[ ! -f "$IMAGE_PATH" || ! -f "$DTB_PATH" ]]; then
        if [[ "$no_build" -eq 1 ]]; then
            echo "Error: kernel artifacts missing. Run '$0 kernel' first." >&2
            exit 1
        fi
        cmd_kernel
    fi

    mkdir -p "$(dirname -- "$out_path")"

    local mkargs=(
        --header_version "$BOOT_HEADER_VERSION"
        --pagesize "$BOOT_PAGESIZE"
        --base "$BOOT_BASE"
        --kernel_offset "$BOOT_KERNEL_OFFSET"
        --ramdisk_offset "$BOOT_RAMDISK_OFFSET"
        --tags_offset "$BOOT_TAGS_OFFSET"
        --dtb_offset "$BOOT_DTB_OFFSET"
        --os_version "$BOOT_OS_VERSION"
        --os_patch_level "$BOOT_OS_PATCH_LEVEL"
        --kernel "$IMAGE_PATH"
        --dtb "$DTB_PATH"
        --cmdline "$cmdline"
        -o "$out_path"
    )

    if [[ "$no_ramdisk" -eq 0 ]]; then
        mkargs+=(--ramdisk "$ramdisk")
    fi

    mkbootimg "${mkargs[@]}"

    if [[ -n "$copy_to" ]]; then
        mkdir -p "$copy_to"
        cp "$out_path" "$copy_to/$(basename -- "$out_path")"
    fi

    echo ""
    echo "boot.img created:"
    echo "  Output  : $out_path ($(du -h "$out_path" | cut -f1))"
    echo "  SHA-256 : $(sha256sum "$out_path" | awk '{print $1}')"
    if [[ -n "$copy_to" ]]; then
        echo "  Copied  : $copy_to/$(basename -- "$out_path")"
    fi
}

cmd_clean() {
    rm -rf "$BUILD_DIR"
    echo "Removed $BUILD_DIR"
}

usage() {
    cat <<EOF
Usage: $(basename -- "$0") <command> [options]

Standardized Kbuild + Android boot.img helper for Xiaomi alioth (SM8250).

Commands:
  kernel [--reconfig] [-j N]   Build Image.gz, modules, and sm8250-xiaomi-alioth.dtb (default)
  modules                      Stage stripped modules into \$BUILD_DIR/modules
  bootimg [options]            Package Android boot.img (ABL header v2)
      --ramdisk <file>         Path to external initramfs / initrd.img (or set INITRD)
      --no-ramdisk             Pack without a ramdisk
      --cmdline <string>       Override embedded kernel command line
      -o, --out <file>         Output boot.img path (default: \$BUILD_DIR/boot/boot.img)
      --copy-to <dir>          Optional destination directory to copy boot.img (or set FLASH_DIR)
      --no-build               Fail instead of invoking kernel build if artifacts are missing
  defconfig                    Apply arch/arm64/configs/$DEFCONFIG
  menuconfig                   Open interactive kernel configuration menu
  savedefconfig                Save minimal defconfig back to arch/arm64/configs/$DEFCONFIG
  clean                        Remove \$BUILD_DIR ($BUILD_DIR)
  help                         Show this help message

Environment variables:
  BUILD_DIR   Out-of-tree build directory (default: ./build)
  JOBS        Parallel make jobs (default: nproc = $JOBS)
  INITRD      Default ramdisk path for 'bootimg'
  CMDLINE     Default kernel command line for 'bootimg'
  FLASH_DIR   Optional copy destination directory for 'bootimg'
EOF
}

main() {
    local cmd="${1:-kernel}"
    if [[ $# -gt 0 ]]; then
        shift
    fi

    case "$cmd" in
        kernel)        cmd_kernel "$@" ;;
        modules)       cmd_modules "$@" ;;
        bootimg)       cmd_bootimg "$@" ;;
        defconfig)     cmd_defconfig "$@" ;;
        menuconfig)    cmd_menuconfig "$@" ;;
        savedefconfig) cmd_savedefconfig "$@" ;;
        clean)         cmd_clean "$@" ;;
        help|-h|--help) usage ;;
        *)
            echo "Error: unknown command '$cmd'" >&2
            echo "" >&2
            usage >&2
            exit 1
            ;;
    esac
}

main "$@"
