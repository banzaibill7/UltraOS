.PHONY: help check-env lint-scripts clean

VERSION := $(strip $(shell cat VERSION))
REQUIRED_TOOLS := git make gcc aarch64-linux-gnu-gcc mkimage mksquashfs dtc docker python3 zstd ssh

help:
	@echo "UltraOS $(VERSION) - GKD 350H Ultra (Rockchip RK3576S)"
	@echo ""
	@echo "Alvos disponíveis:"
	@echo "  make help          Exibe esta ajuda (padrão)"
	@echo "  make check-env     Diagnostica ferramentas instaladas no host"
	@echo "  make lint-scripts  Valida sintaxe POSIX (sh -n) dos scripts em tools/"
	@echo "  make clean         Remove o diretório de saída out/"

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
	@echo "Validando sintaxe POSIX dos scripts em tools/..."
	@found=0; \
	for f in $$(find tools -type f -name '*.sh' | sort); do \
		found=1; \
		printf "  [sh -n] %s ... " "$$f"; \
		sh -n "$$f" && echo "OK"; \
	done; \
	if [ "$$found" -eq 0 ]; then \
		echo "Nenhum script .sh encontrado em tools/."; \
	fi

clean:
	@rm -rf out/
	@echo "Diretório out/ removido."
