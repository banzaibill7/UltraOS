#!/bin/sh
# UltraOS 0.6 - Empacotador do Modo 1 (100% microSD)
#
# Gera:
#   out/sd-p1/boot.scr
#   out/sd-p1/ultraos/initrd.uimg
#   out/sd-p1/ultraos/rootfs.squashfs
#   out/sd-p1/SHA256SUMS
#
# Requer: python3 (+ PIL + fontes DejaVu), aarch64-linux-gnu-gcc, mksquashfs,
#         cpio, gzip, sha256sum e busybox aarch64 (ou Docker).

set -eu

REPO_ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
OUT="$REPO_ROOT/out"
SD_P1="$OUT/sd-p1"
INITRD_ROOT="$OUT/initrd-root"
ROOTFS_ROOT="$OUT/rootfs-root"

CC_ARM64="${CROSS_COMPILE:-aarch64-linux-gnu-}gcc"
VERSION="$(tr -d ' \t\r\n' < "$REPO_ROOT/VERSION")"

require_cmd() {
	if ! command -v "$1" >/dev/null 2>&1; then
		echo "[ERRO] ferramenta ausente: $1" >&2
		exit 1
	fi
}

require_cmd python3
require_cmd "$CC_ARM64"
require_cmd mksquashfs
require_cmd cpio
require_cmd gzip
require_cmd sha256sum

# Localiza ou extrai busybox estatico aarch64
BB_BIN="${BUSYBOX_AARCH64:-}"
if [ -z "$BB_BIN" ]; then
	if command -v docker >/dev/null 2>&1; then
		BB_BIN="$OUT/busybox-aarch64"
		if [ ! -x "$BB_BIN" ]; then
			echo "[*] Extraindo busybox aarch64 de busybox:1.36.1-musl via Docker..."
			mkdir -p "$OUT"
			cid="$(docker create --platform linux/arm64 busybox:1.36.1-musl)"
			trap 'docker rm -f "$cid" >/dev/null 2>&1 || true' EXIT
			docker cp "$cid:/bin/busybox" "$BB_BIN"
			docker rm -f "$cid" >/dev/null 2>&1 || true
			trap - EXIT
			chmod +x "$BB_BIN"
		fi
	else
		echo "[ERRO] Defina BUSYBOX_AARCH64=/caminho/para/busybox-aarch64 (ou instale Docker)." >&2
		exit 1
	fi
fi

if [ ! -f "$BB_BIN" ]; then
	echo "[ERRO] busybox aarch64 nao encontrado em: $BB_BIN" >&2
	exit 1
fi

echo "[*] Limpando area de staging em $OUT..."
rm -rf "$SD_P1" "$INITRD_ROOT" "$ROOTFS_ROOT" "$OUT/initrd.cpio.gz" "$OUT/ultraos-xmb" "$OUT/ultraos-bringup" "$OUT/ultraos_font.h" "$OUT/ultraos_ui_assets.h" "$OUT/ultraos_ui_assets.bin"
mkdir -p "$SD_P1/ultraos" "$INITRD_ROOT/ultraos" "$ROOTFS_ROOT"

# 1. boot.scr
echo "[*] Gerando boot.scr..."
python3 "$REPO_ROOT/tools/build/mkboot.py" script \
	"$REPO_ROOT/boot/boot.cmd" "$SD_P1/boot.scr" \
	--name "UltraOS $VERSION boot"
python3 "$REPO_ROOT/tools/build/mkboot.py" verify "$SD_P1/boot.scr"

# 2. Atlas de fontes anti-aliased PT-BR e sprites anodizados
echo "[*] Gerando atlas de fontes out/ultraos_font.h..."
python3 "$REPO_ROOT/tools/build/gen-font-header.py" "$OUT/ultraos_font.h"
echo "[*] Gerando sprites anodizados out/ultraos_ui_assets.{h,bin}..."
python3 "$REPO_ROOT/tools/build/gen-ui-assets.py" "$OUT/ultraos_ui_assets.h" "$OUT/ultraos_ui_assets.bin"

# 3. ultraos-xmb (binario estatico aarch64 com ALSA + SFX PS5 + decodificador Hi-Fi + imagens + sprites anodizados)
echo "[*] Compilando src/ui/ultraos-xmb.c + ultraos_audio.c + ultraos_music_dec.c + ultraos_img.c + ultraos_ui_blob.S (static aarch64)..."
"$CC_ARM64" -O2 -Wall -Wextra -Werror -static \
	-I"$OUT" -I"$REPO_ROOT/src/libs" -I"$REPO_ROOT/src/third_party" -Wa,-I"$OUT" \
	"$REPO_ROOT/src/ui/ultraos-xmb.c" \
	"$REPO_ROOT/src/libs/ultraos_audio.c" \
	"$REPO_ROOT/src/libs/ultraos_music_dec.c" \
	"$REPO_ROOT/src/libs/ultraos_img.c" \
	"$REPO_ROOT/src/ui/ultraos_ui_blob.S" \
	-o "$OUT/ultraos-xmb" -pthread -lm

# 4. initrd.uimg
echo "[*] Montando initrd.uimg..."
cp "$BB_BIN" "$INITRD_ROOT/ultraos/busybox"
chmod 755 "$INITRD_ROOT/ultraos/busybox"
cp "$REPO_ROOT/boot/initrd/init" "$INITRD_ROOT/ultraos/init"
chmod 755 "$INITRD_ROOT/ultraos/init"

(
	cd "$INITRD_ROOT"
	find . | sort | cpio -o -H newc --quiet | gzip -9 > "$OUT/initrd.cpio.gz"
)
python3 "$REPO_ROOT/tools/build/mkboot.py" ramdisk \
	"$OUT/initrd.cpio.gz" "$SD_P1/ultraos/initrd.uimg" \
	--name "UltraOS $VERSION initrd"
python3 "$REPO_ROOT/tools/build/mkboot.py" verify "$SD_P1/ultraos/initrd.uimg"

# 5. rootfs.squashfs
echo "[*] Montando rootfs.squashfs..."
mkdir -p \
	"$ROOTFS_ROOT/bin" \
	"$ROOTFS_ROOT/sbin" \
	"$ROOTFS_ROOT/usr/bin" \
	"$ROOTFS_ROOT/usr/sbin" \
	"$ROOTFS_ROOT/etc/init.d" \
	"$ROOTFS_ROOT/proc" \
	"$ROOTFS_ROOT/sys" \
	"$ROOTFS_ROOT/dev" \
	"$ROOTFS_ROOT/tmp" \
	"$ROOTFS_ROOT/run" \
	"$ROOTFS_ROOT/var/log" \
	"$ROOTFS_ROOT/boot" \
	"$ROOTFS_ROOT/emmc-flash" \
	"$ROOTFS_ROOT/stock" \
	"$ROOTFS_ROOT/data" \
	"$ROOTFS_ROOT/mnt/sd" \
	"$ROOTFS_ROOT/vendor/etc"

cp "$BB_BIN" "$ROOTFS_ROOT/bin/busybox"
chmod 755 "$ROOTFS_ROOT/bin/busybox"

# Symlinks relativos do BusyBox (evita resolver contra o initramfs antes do switch_root)
for app in sh ash ls cat cp mv rm mkdir rmdir ln mount umount grep sed awk tr \
           echo printf sleep usleep hostname mkswap swapon swapoff sync reboot \
           poweroff halt dmesg ps kill uname free df clear id vi find head tail cut sort \
           basename dirname env chmod date wc touch stat readlink tee test "[" \
           insmod rmmod lsmod ifconfig route udhcpc unzip sha256sum ntpd \
           killall pidof timeout mktemp ping wget hexdump; do
	ln -sf busybox "$ROOTFS_ROOT/bin/$app"
done
for app in init switch_root; do
	ln -sf ../bin/busybox "$ROOTFS_ROOT/sbin/$app"
done

# Camada hibrida RO sobre /stock (zero escritas no eMMC, sem distribuir blobs)
ln -sf stock/lib "$ROOTFS_ROOT/lib"
ln -sf ../stock/usr/lib "$ROOTFS_ROOT/usr/lib"
ln -sf ../stock/usr/lib32 "$ROOTFS_ROOT/usr/lib32"
ln -sf ../stock/usr/share "$ROOTFS_ROOT/usr/share"
ln -sf ../stock/etc/fonts "$ROOTFS_ROOT/etc/fonts"
ln -sf ../stock/etc/ssl "$ROOTFS_ROOT/etc/ssl"
ln -sf ../run/resolv.conf "$ROOTFS_ROOT/etc/resolv.conf"
ln -sf ../stock/etc/protocols "$ROOTFS_ROOT/etc/protocols"
ln -sf ../stock/etc/services "$ROOTFS_ROOT/etc/services"
ln -sf ../stock/etc/pki "$ROOTFS_ROOT/etc/pki"
ln -sf ../run/kernel-overlays/firmware "$ROOTFS_ROOT/etc/firmware"
ln -sf ../../run/kernel-overlays/firmware "$ROOTFS_ROOT/vendor/etc/firmware"

cp -a "$REPO_ROOT/rootfs/overlay/etc/." "$ROOTFS_ROOT/etc/"
chmod 755 "$ROOTFS_ROOT/etc/init.d/rcS" "$ROOTFS_ROOT/etc/init.d/rcK"
cp "$OUT/ultraos-xmb" "$ROOTFS_ROOT/usr/bin/ultraos-xmb"
chmod 755 "$ROOTFS_ROOT/usr/bin/ultraos-xmb"
cp "$REPO_ROOT/rootfs/overlay/usr/bin/ultraos-launch" "$ROOTFS_ROOT/usr/bin/ultraos-launch"
chmod 755 "$ROOTFS_ROOT/usr/bin/ultraos-launch"
cp "$REPO_ROOT/rootfs/overlay/usr/bin/ultraos-wifi" "$ROOTFS_ROOT/usr/bin/ultraos-wifi"
chmod 755 "$ROOTFS_ROOT/usr/bin/ultraos-wifi"
cp "$REPO_ROOT/rootfs/overlay/usr/bin/ultraos-udhcpc.script" "$ROOTFS_ROOT/usr/bin/ultraos-udhcpc.script"
chmod 755 "$ROOTFS_ROOT/usr/bin/ultraos-udhcpc.script"
cp "$REPO_ROOT/rootfs/overlay/usr/bin/ultraos-ota" "$ROOTFS_ROOT/usr/bin/ultraos-ota"
chmod 755 "$ROOTFS_ROOT/usr/bin/ultraos-ota"
cp "$REPO_ROOT/rootfs/overlay/usr/bin/ultraos-ra" "$ROOTFS_ROOT/usr/bin/ultraos-ra"
chmod 755 "$ROOTFS_ROOT/usr/bin/ultraos-ra"
cp "$REPO_ROOT/rootfs/overlay/usr/bin/ultraos-music" "$ROOTFS_ROOT/usr/bin/ultraos-music"
chmod 755 "$ROOTFS_ROOT/usr/bin/ultraos-music"
cp "$REPO_ROOT/rootfs/overlay/usr/bin/ultraos-scraper" "$ROOTFS_ROOT/usr/bin/ultraos-scraper"
chmod 755 "$ROOTFS_ROOT/usr/bin/ultraos-scraper"

mksquashfs "$ROOTFS_ROOT" "$SD_P1/ultraos/rootfs.squashfs" \
	-comp xz -b 131072 -all-root -noappend -no-progress

# 6. Checksums
echo "[*] Gerando SHA256SUMS..."
(
	cd "$SD_P1"
	sha256sum boot.scr ultraos/initrd.uimg ultraos/rootfs.squashfs > SHA256SUMS
)

echo "[OK] Pacote $VERSION pronto em $SD_P1:"
ls -lh "$SD_P1" "$SD_P1/ultraos"
