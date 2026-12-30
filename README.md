# UltraOS (`a0.1`)

Sistema Operacional customizado para o portátil **Game Kiddy GKD 350H Ultra** (lançamento de 2026, SoC **Rockchip RK3576S**).

> **Atenção:** este projeto é direcionado ao **GKD 350H Ultra** (ARM64 / RK3576S, 2026). **Não** é compatível com o antigo GKD 350H de 2019 (Ingenic JZ4770 MIPS).

## Definições Oficiais (`a0.1` → meta v1.0)

- **Execução:** **100% via cartão microSD comum** (sem exigir microSD Express como o GammaOS), **preservando integralmente o eMMC original** de fábrica.
- **Objetivo:** sistema rápido, leve e funcional, focado exclusivamente no GKD 350H Ultra.
- **Escopo funcional:**
  - **Emulação** até **Sega Saturn, Dreamcast e Nintendo 64** (GB/GBC/GBA, NES, SNES, Master System, Mega Drive, Sega CD, 32X, Game Gear, PC Engine, Neo Geo, Arcade/FBNeo, PS1, N64, Dreamcast, Saturn, NDS e PSP). *PS2, GameCube e Wii ficam para um update extra pós-v1.0.*
  - **PICO-8** (cartuchos locais + Splore com arquivos oficiais do usuário).
  - **Música Hi-Fi** aproveitando o DAC **ESS ES9018K2M** com player limpo (*bit-perfect*/gapless).
  - **RetroAchievements** integrado.
  - **Ports** (PortMaster e ports Linux nativos).
- **Interface e áudio:** UI estilo **XMB Tactile Anodized Hi-Fi** em `1600×1440` (10:9), fundo animado leve com **2 ondas assíncronas coloridas e limpas estilo PSP** (`#4adede` + `#ff9f43`→`#9b6bff`) e **SFX estilo PS5** (*zhoom*, *whoom*, cliques cristalinos).

Especificação completa em [docs/product-spec.md](docs/product-spec.md).

## Resumo do Hardware Alvo

| Componente | Especificação verificada |
|---|---|
| **SoC** | Rockchip RK3576S (4× Cortex-A72 + 4× Cortex-A53, ARM64) |
| **GPU / 2D** | Arm Mali-G52 MC3 (Bifrost) + Rockchip RGA |
| **RAM** | 2 GB LPDDR4X (~1962 MB utilizáveis) + zram |
| **Memória interna** | eMMC soldado (`mmc0` / `2a330000.mmc`, tabela MBR; anunciado como 8 GB, lotes reais medidos com chip `SPeMMC` de ~15.6 GB) — **sem SPI flash** |
| **Expansão** | Slot microSD (`mmc1` / `2a310000.mmc`) |
| **Tela** | 3.5" IPS laminada **1440×1600 físico @ 60 Hz**, rotacionada 270° para **1600×1440 lógico (10:9, 615 PPI)**, **sem touchscreen** |
| **Saída de vídeo** | micro-HDMI e USB-C DisplayPort |
| **Áudio** | DAC Hi-Fi dedicado **ESS ES9018K2M**, alto-falantes estéreo AAC, saída 3.5 mm |
| **Conectividade** | Wi-Fi 5 dual-band + Bluetooth 4.2 (Broadcom `bcmdhd` / AP6611S) |
| **Bateria** | 5000 mAh, carregamento USB-C PD 18 W (`bq25890-charger`) |
| **Sistema stock** | Baseado em ROCKNIX (Linux 6.1.118 BSP aarch64, glibc 2.40, systemd, Sway) |

Detalhes completos em [docs/hardware-gkd350h-ultra.md](docs/hardware-gkd350h-ultra.md).

## Estrutura do Repositório

| Pasta / Arquivo | Finalidade |
|---|---|
| [`boot/`](boot/README.md) | Script de boot do U-Boot (`boot.cmd`) e estrutura do `initrd` |
| [`buildroot/`](buildroot/README.md) | Árvore externa `br2-external` (`ULTRAOS`) para construir o userland ARM64 |
| [`kernel/`](kernel/README.md) | Referências, Device Trees e patches futuros de kernel |
| [`rootfs/`](rootfs/README.md) | Overlay do sistema de arquivos (`/etc`, `/usr`, scripts de init) |
| [`src/`](src/README.md) | Código-fonte próprio do UltraOS (UI, daemons e bibliotecas) |
| [`apps/`](apps/README.md) | Integração de aplicativos, emuladores e players de áudio |
| [`tools/`](tools/README.md) | Scripts de reconhecimento ([`tools/recon/device-recon.sh`](tools/recon/device-recon.sh)), build e recuperação |
| `docs/` | Documentação técnica, análise de riscos e roadmap |
| [`Makefile`](Makefile) | Alvos de diagnóstico e validação local |
| [`VERSION`](VERSION) | Versão atual do projeto (`a0.1`) |

## Regras de Segurança Inegociáveis

1. **100% microSD (eMMC preservado):** na v1.0, o UltraOS roda inteiramente a partir do **cartão microSD comum**, sem realizar escritas na memória interna.
2. **Backup integral antes de qualquer escrita futura no eMMC:** realize e valide (com hash MD5/SHA-256) o dump completo de `/dev/mmcblk0` caso algum dia opte por testar instalação interna.
3. **Proteção do bootloader:** nunca grave nos setores `0..32767` (MBR, `idbloader`, U-Boot FIT) sem ter um **backup completo** e o **modo Maskrom RK3576** testado previamente com cabo **USB-A para USB-C**.
4. **Zero binários proprietários no Git:** drivers Mali fechados, firmwares Broadcom Wi-Fi/BT, kernel/DTB stock, `rkbin` e backups do eMMC **nunca** devem ser versionados neste repositório.

## Comandos Rápidos

```sh
# Exibe ajuda do Makefile
make help

# Verifica ferramentas disponíveis no host (compilador cruzado, mkimage, docker, etc.)
make check-env

# Valida sintaxe POSIX (sh -n) dos scripts em tools/
make lint-scripts

# Coleta diagnóstico SOMENTE-LEITURA do GKD 350H Ultra via SSH (salva no seu PC)
ssh root@<IP_DO_APARELHO> 'sh -s' < tools/recon/device-recon.sh > recon-gkd350h-ultra.txt
```

## Documentação

- [Especificação de Produto v1.0](docs/product-spec.md) — escopo oficial, emulação, PICO-8, Música Hi-Fi, RetroAchievements, Ports, UI XMB retrofuturista com 2 ondas PSP e SFX estilo PS5.
- [Hardware do GKD 350H Ultra](docs/hardware-gkd350h-ultra.md) — ficha técnica, layout do eMMC, controles, áudio, vídeo e *quirks* conhecidos.
- [Instalação na Memória Interna e Riscos](docs/internal-storage-risks.md) — comparação entre microSD, coexistência *side-by-side* e sobrescrita total, matriz de riscos e modos de recuperação.
- [Arquitetura do UltraOS](docs/architecture.md) — comparação entre userland sobre kernel BSP vs mainline, fluxo de boot e subsistemas críticos.
- [Roadmap](docs/roadmap.md) — fases de execução (Fase 0 a Fase 6), entregáveis e critérios de validação.
