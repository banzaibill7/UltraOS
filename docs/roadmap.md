# Roadmap do UltraOS

Plano incremental de desenvolvimento para o **GKD 350H Ultra (Rockchip RK3576S)**, priorizando segurança do hardware e entregas testáveis desde o cartão microSD.

---

## Fase 0 — Reconhecimento, Backup e Rede de Segurança *(em andamento)*

**Objetivo:** confirmar as especificações exatas da sua unidade física e garantir recuperação total antes de qualquer experimento.

- **Concluído na unidade real:**
  - Recon inicial coletado via SSH confirmando `ROCKNIX 20260613` (`BUILD_ID=c8ed06c7`), kernel `6.1.118`, DT `GameKiddy GKD ATOM`, eMMC **`Biwin` ~15.63 GB**, tela `DSI-1` `1440×1600`, DAC `ES9018K2M`, `libmali` 64/32-bit, `bcmdhd`, `deep sleep` e `BQ25892` com `PD_PPS` ([`docs/hardware-gkd350h-ultra.md`](hardware-gkd350h-ultra.md)).
- **Próximos passos imediatos:**
  - Inspecionar o texto de `/flash/boot.scr` (endereços exatos de carga do U-Boot) e confirmar `backlight`, `cpufreq`, zonas térmicas e firmwares Broadcom.
  - Confirmar um cartão **microSD comum reserva** para os primeiros boots do UltraOS (o cartão de 128 GB atual está 96% cheio).
- **Entregáveis de segurança (obrigatórios antes de qualquer escrita futura no eMMC):**
  - Backup integral e compactado de `/dev/mmcblk0` (`mmcblk0.img.zst`) com hash MD5/SHA-256 conferido após releitura (e segunda cópia fora do aparelho).
  - Confirmação do cabo **USB-A para USB-C** funcionando no modo **Menu + Home** (UMS).
  - Loader USB específico do **RK3576** gerado localmente via `rkbin` e modo **Volume Down** (Maskrom) validado em leitura.
  - Cartão microSD de resgate pronto e testado em boot real.
- **Critério de conclusão:** `boot.scr` inspecionado, microSD reserva pronto e hardware documentado com dados reais da unidade (mais backups validados caso se avance além do Modo 1).

---

## Fase 1 — Escopo do Produto e Decisão de Arquitetura *(Concluída — `a0.1`)*

**Objetivo:** fechar o propósito do UltraOS e congelar a direção visual antes da implementação.

- **Decisões concluídas ([`docs/product-spec.md`](product-spec.md)):**
  - Versão inicial definida: **`a0.1`** ([`VERSION`](../VERSION)).
  - Alvo exclusivo: **GKD 350H Ultra**, rodando **100% via microSD comum** (preservando o eMMC).
  - Escopo v1.0: emulação até **Saturn, Dreamcast e N64**, **PICO-8**, **Música Hi-Fi** (`ES9018K2M`), **RetroAchievements** e **Ports** (PortMaster/nativos com camada `armhf` 32-bit).
  - Fora da v1.0: **PS2, GameCube e Wii** (update extra pós-v1.0).
  - Direção visual oficial aprovada: **Tactile Anodized Hi-Fi** (`ultraos_xmb_tactile`) — interface **XMB** industrial em `1600×1440` (10:9) com **2 ondas assíncronas estilo PSP coloridas e limpas** (`#4adede` + `#ff9f43`→`#9b6bff`) em GLES 2.0 e **SFX estilo PS5**.
  - Base técnica: **Abordagem A** (Buildroot `br2-external` + kernel BSP stock `6.1.118`).
- **Pendências técnicas para Fase 2/5:**
  - Definição final da linguagem da UI/daemons (`C/C++ + SDL2 + GLES 2.0` vs alternativa) e configuração inicial em `buildroot/configs/`.
- **Critério de conclusão:** escopo e direção visual aprovados em `a0.1` ✅.

---

## Fase 2 — Ambiente de Build Reprodutível

**Objetivo:** montar o pipeline de compilação cruzada `aarch64` reprodutível (preferencialmente em container Docker/Linux).

- **Entregáveis:**
  - `Dockerfile` / scripts em `tools/build/` com Buildroot fixado em versão específica, `u-boot-tools` (`mkimage`), `squashfs-tools`, `dtc`, `zstd` e toolchain `aarch64` glibc compatível (≥ 2.40 para compatibilidade com libs stock/ports).
  - `defconfig` inicial em `buildroot/configs/` usando a árvore `br2-external` `ULTRAOS`.
  - Geração de `rootfs.squashfs` mínimo contendo BusyBox, shell, utilitários de disco/rede e acesso SSH.
- **Critério de conclusão:** build limpo do zero gerando `initrd.uimg` e `rootfs.squashfs` sem incluir nenhum binário proprietário no Git.

---

## Fase 3 — Primeiro Boot Mínimo no microSD (Modo 1)

**Objetivo:** iniciar o UltraOS **100% pelo cartão microSD**, sem realizar nenhuma escrita no eMMC.

- **Entregáveis:**
  - `boot/boot.cmd` compilado em `boot.scr` no cartão microSD (com opção de ajuste de 60 Hz no DTB via `fdt set`).
  - `initrd` próprio montando explicitamente o cartão microSD (validando que `mmcblk0` permanece desmontado).
  - Tela inicial renderizada corretamente em **1600×1440** (rotação 270°), teste de leitura de botões (`evdev`) e conexão Wi-Fi + SSH ativos.
- **Critério de conclusão:** aparelho dá boot no UltraOS a partir do microSD, responde por SSH e volta ao stock imediatamente ao remover o cartão.

---

## Fase 4 — Subsistemas de Hardware (HAL e Daemons)

**Objetivo:** entregar abstrações estáveis e eficientes para todo o hardware do GKD 350H Ultra.

- **Entregáveis:**
  - Pilha gráfica KMSDRM com rotação via `librga` + aceleração Mali (`libmali` GLES/EGL/Vulkan).
  - Subsistema de áudio ALSA para o DAC **ESS ES9018K2M** (com restauração automática de volume no *wake* e suporte a reprodução *bit-perfect* / SFX de baixa latência).
  - Daemon de energia/botões: controle de brilho, leitura de bateria/carregador `bq25890`, *deep sleep* com *cooldown* do falso `KEY_POWER`, monitoramento térmico e perfis de CPU/GPU.
  - Suporte a Bluetooth (`ap6611s`/Broadcom), vibração (`FF_RUMBLE`), modo USB gadget (MTP/UMS/ADB opcional) e saída de vídeo externa (HDMI / USB-C DP).
- **Critério de conclusão:** bateria, sono/retorno, áudio Hi-Fi, rede, brilho e vídeo 60 Hz validados em testes prolongados no microSD.

---

## Fase 5 — Interface XMB, SFX PS5 e Aplicativos (v1.0)

**Objetivo:** entregar a experiência completa do **UltraOS v1.0** em **1600×1440 (10:9)**, 100% navegável por botões físicos (sem touchscreen).

- **Entregáveis:**
  - Shell/UI **XMB retrofuturista** em `src/ui/` com **2 ondas assíncronas estilo PSP** (shader GLES 2.0 leve a 60 fps).
  - Sistema de **SFX estilo PS5** (*whoom*, *zhoom*, clique cristalino, retorno) com volume/mudo independente e liberação limpa do ALSA ao abrir jogos/player.
  - Menus de sistema (Wi-Fi, Bluetooth, Áudio/DAC `ES9018K2M`, Tema e ondas PSP, SFX, Energia/Sleep, Armazenamento microSD e Atualizações).
  - **Player de Música Hi-Fi** limpo com suporte a PCM Hi-Res/FLAC/WAV/ALAC/OGG/MP3/DSD, *gapless* e osciloscópio leve.
  - Integração de emuladores até **Saturn, Dreamcast e N64** (mais NDS, PSP e clássicos 8/16/32-bit), **PICO-8** (cartuchos + Splore), **RetroAchievements** e **Ports** (PortMaster + camada `armhf` 32-bit).
- **Critério de conclusão:** uso diário completo a partir do cartão microSD comum sem depender de SSH.

---

## Fase 6 — Empacotamento, Atualizações (100% microSD) e Updates Extras

**Objetivo:** distribuir imagens e atualizações seguras para o cartão microSD, mantendo o eMMC intacto, e evoluir o sistema após a v1.0.

- **Entregáveis:**
  - Imagem gravável para **microSD comum** (sem exigir microSD Express) e script de atualização atômica com verificação de hash (`rootfs.new` → `rootfs.squashfs`).
  - Mecanismo de *rollback* simples no próprio microSD caso uma atualização falhe.
  - **Update Extra Pós-v1.0:** avaliação e empacotamento opcional de **PS2, GameCube e Nintendo Wii** (após validação térmica, de RAM e desempenho no RK3576S).
  - *(Opcional futuro)* Estudo de coexistência *side-by-side* no eMMC (Modo 2) apenas para usuários avançados com backup validado.
- **Critério de conclusão:** pacote de atualização 100% microSD validado com *rollback* funcional e roadmap pós-v1.0 documentado.
