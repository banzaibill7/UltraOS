.PHONY: help check-env lint-scripts build-boot gen-font gen-ui-assets test-bringup-host test-xmb-host build-bringup package-bringup clean

VERSION := $(strip $(shell cat VERSION))
REQUIRED_TOOLS := git make gcc aarch64-linux-gnu-gcc mkimage mksquashfs dtc docker python3 zstd ssh cpio

help:
	@echo "UltraOS $(VERSION) - GKD 350H Ultra (Rockchip RK3576S)"
	@echo ""
	@echo "Alvos disponíveis:"
	@echo "  make help               Exibe esta ajuda (padrão)"
	@echo "  make check-env          Diagnostica ferramentas instaladas no host"
	@echo "  make lint-scripts       Valida sintaxe POSIX (sh -n) dos scripts shell"
	@echo "  make build-boot         Gera e verifica out/boot.scr via mkboot.py"
	@echo "  make gen-font           Gera out/ultraos_font.h (atlas anti-aliased PT-BR)"
	@echo "  make gen-ui-assets      Gera out/ultraos_ui_assets.{h,bin} (placas e ícones 3D)"
	@echo "  make test-bringup-host  Compila ultraos-bringup (a0.1) e gera preview PPM"
	@echo "  make test-xmb-host      Compila ultraos-xmb (0.6) e gera previews PPM"
	@echo "  make build-bringup      Empacota out/sd-p1/ (aarch64 estático + initrd + squashfs)"
	@echo "  make package-bringup    Gera out/ultraos-$(VERSION)-sd-p1.zip pronto para o microSD"
	@echo "  make clean              Remove o diretório de saída out/"

check-env:
	@echo "Verificando ferramentas do ambiente de build..."
	@for cmd in $(REQUIRED_TOOLS); do \
		if command -v "$$cmd" >/dev/null 2>&1; then \
			printf "  [OK]      %-24s %s\n" "$$cmd" "$$(command -v "$$cmd")"; \
		else \
			printf "  [MISSING] %s\n" "$$cmd"; \
		fi; \
	done
	@echo "Diagnóstico concluído (código de saída 0)."

lint-scripts:
	@echo "Validando sintaxe POSIX dos scripts shell..."
	@for f in $$(find tools -type f -name '*.sh' | sort) boot/initrd/init rootfs/overlay/etc/init.d/rcS rootfs/overlay/etc/init.d/rcK rootfs/overlay/usr/bin/ultraos-launch rootfs/overlay/usr/bin/ultraos-wifi rootfs/overlay/usr/bin/ultraos-udhcpc.script rootfs/overlay/usr/bin/ultraos-ota rootfs/overlay/usr/bin/ultraos-ra rootfs/overlay/usr/bin/ultraos-music rootfs/overlay/usr/bin/ultraos-scraper; do \
		if [ -f "$$f" ]; then \
			printf "  [sh -n] %s ... " "$$f"; \
			sh -n "$$f" && echo "OK"; \
		fi; \
	done

build-boot:
	@mkdir -p out
	@python3 tools/build/mkboot.py script boot/boot.cmd out/boot.scr --name "UltraOS $(VERSION) boot"
	@python3 tools/build/mkboot.py verify out/boot.scr

gen-font:
	@mkdir -p out
	@python3 tools/build/gen-font-header.py out/ultraos_font.h

gen-ui-assets:
	@mkdir -p out
	@python3 tools/build/gen-ui-assets.py out/ultraos_ui_assets.h out/ultraos_ui_assets.bin

test-bringup-host:
	@mkdir -p out
	@gcc -O2 -Wall -Wextra -Werror src/ui/ultraos-bringup.c -o out/ultraos-bringup-host -lm
	@./out/ultraos-bringup-host --test-render out/bringup-preview.ppm

test-xmb-host: gen-font gen-ui-assets
	@gcc -O2 -Wall -Wextra -Werror -Iout -Isrc/libs -Isrc/third_party -Wa,-Iout src/ui/ultraos-xmb.c src/libs/ultraos_audio.c src/libs/ultraos_music_dec.c src/libs/ultraos_img.c src/ui/ultraos_ui_blob.S -o out/ultraos-xmb-host -pthread -lm
	@./out/ultraos-xmb-host --test-render out/xmb-preview.ppm
	@./out/ultraos-xmb-host --test-render-sys out/xmb-sys-preview.ppm

build-bringup:
	@sh tools/build/build-bringup.sh

package-bringup: build-bringup
	@python3 -c 'import os, zipfile; root="out/sd-p1"; out="out/ultraos-$(VERSION)-sd-p1.zip"; files=["boot.scr","SHA256SUMS","ultraos/initrd.uimg","ultraos/rootfs.squashfs"]; zf=zipfile.ZipFile(out,"w",zipfile.ZIP_DEFLATED); [zf.write(os.path.join(root,f), f) for f in files]; zf.close(); print("[OK] ZIP gerado:", out)'

clean:
	@rm -rf out/
	@echo "Diretório out/ removido."
