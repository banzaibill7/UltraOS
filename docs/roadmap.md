# Roadmap do UltraOS

Plano incremental de desenvolvimento para o **GKD 350H Ultra (Rockchip RK3576S)**, priorizando segurança do hardware e entregas testáveis desde o cartão microSD.

---

## Fase 0 — Reconhecimento, Backup e Rede de Segurança *(Concluída para Modo 1 — 100% microSD)*

**Objetivo:** confirmar as especificações exatas da sua unidade física e garantir recuperação total antes de qualquer experimento.

- **Concluído na unidade real:**
  - Recon inicial coletado via SSH confirmando `ROCKNIX 20260613` (`BUILD_ID=c8ed06c7`), kernel `6.1.118`, DT `GameKiddy GKD ATOM`, eMMC **`Biwin` ~15.63 GB**, tela `DSI-1` `1440×1600`, DAC `ES9018K2M`, `libmali` 64/32-bit, `bcmdhd`, `deep sleep` e `BQ25892` com `PD_PPS` ([`docs/hardware-gkd350h-ultra.md`](hardware-gkd350h-ultra.md)).
  - `/flash/boot.scr` inspecionado (`hdmi_detect`, restrição de apóstrofos do U-Boot 2017.09 e `fdt set` de `60.01 Hz`), `backlight` (`max=255`, `191`), `cpufreq` (`policy0`/`policy4`) e *quirk* de `thermal_zone7` vs `thermal_zone0` documentados.
  - Cartão microSD comum de 128 GB (Mechdiy) confirmado disponível para particionamento `p1 FAT32` (~1 GB) + `p2 exFAT` (~118 GB).
- **Entregáveis de segurança (obrigatórios apenas caso algum dia se escreva no eMMC):**
  - Backup integral e compactado de `/dev/mmcblk0` (`mmcblk0.img.zst`) com hash MD5/SHA-256 conferido após releitura (e segunda cópia fora do aparelho).
  - Confirmação do cabo **USB-A para USB-C** funcionando no modo **Menu + Home** (UMS).
  - Loader USB específico do **RK3576** gerado localmente via `rkbin` e modo **Volume Down** (Maskrom) validado em leitura.
  - Cartão microSD de resgate pronto e testado em boot real.
- **Critério de conclusão:** hardware e `boot.scr` verificados na unidade real para boot Modo 1 (100% microSD) ✅.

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
- **Pendências técnicas para Fase 2B/5:**
  - Definição final da linguagem da UI completa/daemons (`C/C++ + SDL2 + GLES 2.0` vs alternativa) — o bring-up inicial `a0.1` usa C nativo puro sobre `/dev/fb0` e `evdev`.
- **Critério de conclusão:** escopo e direção visual aprovados em `a0.1` ✅.

---

## Fase 2 / 3A — Cadeia de Boot 100% microSD, Build e Bring-up `a0.1` *(Concluída e validada em hardware real — `a0.1`)*

**Objetivo:** montar o pipeline de compilação cruzada `aarch64` reprodutível e gerar o pacote inicial de boot **Modo 1** com interface **Tactile Anodized Hi-Fi** e testador de botões.

- **Entregáveis concluídos:**
  - `boot/boot.cmd` real + `tools/build/mkboot.py` (cabeçalho stock `IH_ARCH_ARM=2` + `0xFFFFFFFF`, validação de apóstrofos e CRC32) gerando `boot.scr` e `initrd.uimg`.
  - `boot/initrd/init` montando `mmcblk0p1` estritamente RO (`/stock`) sem jamais montar `mmcblk0p2`, com *fallback* seguro para o stock e symlinks relativos do BusyBox no `rootfs.squashfs`.
  - Overlay mínimo (`rootfs/overlay/`) e binário nativo C `src/ui/ultraos-bringup.c` (2 ondas PSP, leitura OLED de `thermal_zone0`, bateria, prova de 0 escritas no eMMC, varredura `evdev` `event0..7` ignorando `gsensor`, blit linear 270° em `/dev/fb0` e atalhos de brilho/reboot/poweroff).
  - `tools/build/Dockerfile`, `tools/build/build-bringup.sh`, alvo `make package-bringup`, `buildroot/configs/ultraos_gkd350h_ultra_defconfig` e publicação automatizada via `.github/workflows/build-bringup.yml` na pré-release **`a0.1-bringup1`**.
- **Validação real no GKD 350H Ultra:**
  - Boot 100% via microSD FAT32 MBR (`Flags: boot, lba`) concluído com sucesso.
  - `0 SETORES` escritos no eMMC, `/stock` montado RO, display `1600×1440 @ 60.01 Hz` (rotação 270°) com 2 ondas PSP fluidas, telemetria (`thermal_zone0`, bateria), todos os botões físicos + analógico TMR, `MENU+VOL+/-` (brilho), `SEL+STA` 1 s (reboot limpo), `POWER` 2 s (desligamento limpo) e retorno imediato ao ROCKNIX ao remover o cartão.
- **Critério de conclusão:** `make build-boot`, `make test-bringup-host`, CI GitHub Actions e primeiro boot real aprovados ✅.

---

## Fase 3 — Primeiro Boot Mínimo no microSD (Modo 1) *(Concluída — Wi-Fi nativo validado em hardware real na `0.4`)*

**Objetivo:** iniciar o UltraOS **100% pelo cartão microSD**, sem realizar nenhuma escrita no eMMC.

- **Entregáveis:**
  - ✅ `boot/boot.cmd` compilado em `boot.scr` no cartão microSD (com ajuste de 60.01 Hz no DTB via `fdt set`).
  - ✅ `initrd` próprio montando explicitamente o cartão microSD (validando `0 SETORES` escritos em `mmcblk0` e `mmcblk0p2` desmontada).
  - ✅ Tela inicial renderizada corretamente em **1600×1440** (rotação 270°), leitura completa de botões/analógico TMR (`evdev`), brilho, reboot/poweroff e retorno ao stock ao remover o cartão.
  - ✅ Conexão Wi-Fi (`bcmdhd.ko` RO + `/run/kernel-overlays/firmware` + `wpa_supplicant` + `udhcpc` + `ntpd`) e teclado virtual (OSK) validados em hardware real na **`0.4`** *(SSH previsto em atualização futura)*.
- **Critério de conclusão:** boot real, controles e Wi-Fi concluídos ✅.

---

## Fase 4 — Subsistemas de Hardware (HAL e Daemons) *(Áudio DAC, Deep Sleep, Emulação RO, Wi-Fi/OTA e console limpo validados até `0.4.3`)*

**Objetivo:** entregar abstrações estáveis e eficientes para todo o hardware do GKD 350H Ultra.

- **Entregáveis:**
  - ✅ Pilha gráfica Wayland sob demanda (`seatd` + `sway` `transform 270`, `MALI_WAYLAND_AFBC=0`, `MALI_DEFAULT_DISPLAY=wayland`, `xwayland disable`, fallback automático para KMS) e console/fbcon silencioso (`loglevel=0`, limpeza de `/dev/tty1` e `printk=0`) validados em hardware real na **`0.4.3`** *(UI XMB nativa segue em `/dev/fb0` otimizado; GLES/RGA em `0.5`)*.
  - ✅ Subsistema de áudio ALSA direto (`src/libs/ultraos_audio.c`) para o DAC **ESS ES9018K2M** — descoberta de mixer, unmute, auto-release de 1,5 s e restauração automática de volume com *regmap bounce* no *wake* validados na `0.2`; *suspend* determinístico e volume/*wake restore* em jogos validados na **`0.3`**.
  - ✅ Energia/botões: controle de brilho sem flash no *wake*, leitura de bateria, *deep sleep* com *cooldown* de `KEY_POWER` (1,25 s), monitoramento térmico (`thermal_zone0`) e perfis de CPU (`policy0`/`policy4`) validados na `0.2`; Deep Sleep (`SIGSTOP`/`SIGCONT`) e `Vol+/Vol-` em jogos validados na **`0.3`**; encerramento limpo via PID 1 (`rcK` + `ifconfig wlan0 down` + `rmmod bcmdhd` + `rfkill`) na **`0.4.2`**.
  - ✅ Persistência segura em microSD FAT32 único (`/boot/ultraos-data` → `/data` e `/boot` → `/mnt/sd`, com remount RO limpo no `rcK`).
  - ✅ Wi-Fi nativo (`ultraos-wifi` + `ultraos-udhcpc.script` + `/run/kernel-overlays/firmware` + CA bundle `/stock/etc/ssl/cacert.pem.system` + `ntpd`) validado em hardware real na **`0.4`**.
  - Suporte a Bluetooth (`ap6611s`/Broadcom), vibração (`FF_RUMBLE`), modo USB gadget (MTP/UMS/ADB opcional) e saída de vídeo externa (HDMI / USB-C DP).
- **Critério de conclusão:** bateria, sono/retorno, áudio Hi-Fi, rede, brilho e vídeo 60 Hz validados em testes prolongados no microSD.

---

## Fase 5 — Interface XMB, SFX PS5 e Aplicativos (v1.0) *(Shell `0.2`, Emulação `0.3`, Wi-Fi/OTA `0.4.1`, GB/GBC `0.4.2`, GBA/SNES/MD `0.4.3`, Visual `0.4.4`, Energia/XMB `0.4.5`, Player Hi-Fi/RA/Shaders `0.5`, `0.5.1` e `0.5.2` validados; `0.6` pronto localmente)*

**Objetivo:** entregar a experiência completa do **UltraOS v1.0** em **1600×1440 (10:9)**, 100% navegável por botões físicos (sem touchscreen).

- **Entregáveis:**
  - ✅ Shell/UI **XMB Tactile Anodized Hi-Fi** (`src/ui/ultraos-xmb.c`) com **5 categorias limpas** (`Jogos` com `PICO-8` integrado nas plataformas, `Ports`, `Música`, `Conquistas`, `Sistema`), fontes anti-aliased PT-BR (`tools/build/gen-font-header.py`), seletor rápido fade/brilho por cor, **2 ondas assíncronas estilo PSP apenas no fundo**, Menu Rápido (`HOME`), favoritos e **Diagnóstico & Controles** integrados — validado em hardware real na `0.2`.
  - ✅ Sistema de **SFX estilo PS5** (*whoom*, *tik-bloom*, *zhoom*, *woosh*, *pulse*, *chime*) sintetizados em memória com volume/mudo independente e liberação limpa do ALSA — validado em hardware real na `0.2`.
  - ✅ **Emulação jogável híbrida RO sobre `/stock` (`0.3`):** symlinks RO (`/lib`, `/usr/lib`, `/usr/lib32`, `/usr/share`, `/etc/fonts`, `/etc/ssl`), launcher POSIX (`ultraos-launch`), **20 plataformas v1.0** (até Saturn, Dreamcast e N64 + PICO-8), troca de core por `[Y]`, subpastas `DIR`, filtro inteligente de CD, `input_driver = "sdl2"` + `linuxraw` joypad (`/dev/input/js0`), `video_rotation` automático, saves/states/BIOS/logs 100% no microSD — **validado em hardware real**.
  - ✅ **Menus de Wi-Fi, Teclado Virtual (OSK) e Atualização OTA (`0.4`):** varredura/conexão de redes, importação opcional `/wifi.txt`, OSK 3 páginas navegável por botões, indicador dinâmico Wi-Fi no cabeçalho, log persistente `/data/ultraos-wifi.log` e proteção contra sleep/poweroff durante gravação OTA — **validado em hardware real** *(BT em `0.6`)*.
  - ✅ **Navegação rápida da XMB (`0.4.1`):** contagem exata de cliques rápidos na XMB, loop com `poll()`, ondas PSP por linha e blit 270° em tiles `32×32` — **validado em hardware real**.
  - ✅ **Wayland `libmali-g24p0` + fallback KMS + reinício limpo (`0.4.2`):** `MALI_WAYLAND_AFBC=0`, `MALI_DEFAULT_DISPLAY=wayland`, `xwayland disable`, fallback automático KMS, encerramento via PID 1 + `rmmod bcmdhd` — **GB/GBC validados em hardware real**.
  - ✅ **Cores 32-bit/fallback e transição sem tela de console (`0.4.3`):** detecção automática de classe ELF (`retroarch32` + `/stock/usr/lib32` para cores `armhf` como `gpsp`/`pcsx_rearmed`), fallback automático de core em falha `dlopen` (`Failed to open libretro core`) sem derrubar o Wayland, `loglevel=0` no `boot.cmd` e limpeza/silenciamento completo de `printk`/`/dev/tty1` — **GB, GBC, GBA, SNES e Mega Drive validados em hardware real**.
  - ✅ **Repaginada visual anodizada & UX de ROMs (`0.4.4`):** placas de alumínio grafite escovado espessas com sombras e sulcos usinados, painel superior de 4 baias (`ULTRAOS` com rebites, analisador colorido *flat* de 8 barras, bolso OLED de temperatura com dígitos maiores/`°C` menor e escala vernier fiel, e status limpo sem `%` de bateria), dial CNC radial ciano→âmbar, ícones 3D metálicos, cursor de 2 peças com junta vertical junto ao LED, moldura chanfrada grossa com 4 placas de canto arredondadas e aparafusadas, pílula OLED de especificações, barra LED 24 segmentos, remoção da barra inferior de legenda de atalhos, nomes limpos de ROMs e inicialização direta de `.zip` — **validado em hardware real**.
  - ✅ **Ajustes de energia, áudio, RetroArch XMB e lista de plataformas (`0.4.5`):** correção do encerramento pelos botões **Desligar** e **Reiniciar** da interface (`do_poweroff`/`do_reboot`), curva perceptual de volume DAC ES9018K2M via TLV dB, troca da UI in-game do RetroArch para **XMB** (`0.75`), pílula OLED exibindo emulador + runtime, remoção de contadores/siglas à direita das plataformas, `SNES` → `Super Nintendo` e ordenação por tipo, empresa e data de lançamento — **validado em hardware real**.
  - ✅ **Player Hi-Fi, RetroAchievements, Shaders padrão e RetroArch manual (`0.5`):** círculo translúcido no painel lateral, volume DAC equilibrado (`-6,0 dB`), shaders padrão (`lcd3x.glslp`/`fakelottes.glslp`, toggle `L3 + B`), **Sistema → Abrir RetroArch**, Player Hi-Fi com osciloscópio duplo/anéis holográficos e tela RetroAchievements com login via token oficial — **validado em hardware real**.
  - ✅ **Rolagem rápida `L2`/`R2`, correção de pastas de música e ordem por empresa (`0.5.1`):**
    - Rolagem de **7 em 7 itens** com **`L2` / `R2`** em todas as listas e menus (XMB, ROMs, Música, Wi-Fi, OTA e Menu Rápido; no Player Hi-Fi busca ±30 s);
    - Correção de `scan_folder()` (`mode == 3`) para detectar e exibir pastas e subpastas dentro de `/music/` (incluindo `Music`/`MUSIC`), mais formatos de áudio e fallback `mpv` em `ultraos-music`;
    - Nova ordenação das 20 plataformas por **Empresa → Portáteis → Mesa** (`Nintendo`, `Sega`, `Sony`, `NEC`, `SNK`, `Arcade (FBNeo)`, `PICO-8`).
  - ✅ **Decodificador Hi-Fi nativo e ícones geométricos do player (`0.5.2`):**
    - Decodificadores pure-C embarcados (`dr_flac`, `dr_mp3`, `dr_wav`, `stb_vorbis` em `src/libs/ultraos_music_dec.{c,h}`), eliminando a dependência de `ffmpeg`/`mpv` CLI inexistentes no `/stock` para **FLAC, MP3, WAV e OGG Vorbis** com reamostragem linear contínua para 48 kHz estéreo e seek instantâneo in-place;
    - Correção do bug de EOF em `mp_decode_helper()` e aviso visível `"Formato não suportado"` na pílula OLED do player;
    - Ícones geométricos anti-aliased (`fill_triangle_aa()` 4×4) para **Play**, **Pause**, **Prev (`|<`)** e **Next (`>|`)** com sombra de profundidade no dial CNC — **validado em hardware real**.
  - 🟡 **Scraper SteamGridDB (`0.6`):**
    - Helper POSIX `ultraos-scraper` com API Key segura via `curl -K -` (nunca exposta em log/argv), URL-encoder e parser JSON em `awk` puro, importação opcional `/mnt/sd/steamgriddb-key.txt` e cache de miniaturas em `/tmp/ultraos-sgdb-thumbs/`;
    - Biblioteca `src/libs/ultraos_img.{c,h}` (`stb_image.h`) com decodificação PNG/JPG/BMP, downscale area-box/bilinear e cache LRU de 48 slots em RAM, exibindo artes diretamente no `draw_showcase_art()`;
    - Tela **Sistema → Scraper (SteamGridDB)**, **Seletor de plataformas** para busca em lote, **Menu de contexto (`[X]`)** sobre consoles e jogos com opção **Scrape**, **Lista de resultados** (`[Y]` editar busca) e **Galeria 4×2** de imagens (`GRIDS`/`LOGOS`/`HEROES`/`ICONS` via `L1`/`R1`).
  - **Ports** (PortMaster + camada `armhf` 32-bit) *(próxima fase)*.
  - *(Planejado após estabilização)* Migração gradual para userland/cores **Buildroot standalone (Método 2)**.
- **Critério de conclusão:** uso diário completo a partir do cartão microSD comum sem depender de SSH.

---

## Fase 6 — Empacotamento, Atualizações (100% microSD) e Updates Extras

**Objetivo:** distribuir imagens e atualizações seguras para o cartão microSD, mantendo o eMMC intacto, e evoluir o sistema após a v1.0.

- **Entregáveis:**
  - ✅ Atualização atômica OTA (`ultraos-ota`) e ZIP local (`/ultraos-update.zip`) com validação `SHA256SUMS`, *magic check* (`hexdump`), gravação `.new` com releitura SHA-256 e promoção atômica no `boot/initrd/init` — **primeira atualização OTA real (`0.4` → `0.4.1`) validada em hardware real** *(correção de reinício limpo na **`0.4.2`**)*.
  - ✅ Mecanismo de *rollback* automático no `initrd` (`backup/rootfs.squashfs.prev`) e manual pela interface OTA — incluído na **`0.4`**.
  - **Update Extra Pós-v1.0:** avaliação e empacotamento opcional de **PS2, GameCube e Nintendo Wii** (após validação térmica, de RAM e desempenho no RK3576S).
  - *(Opcional futuro)* Estudo de coexistência *side-by-side* no eMMC (Modo 2) apenas para usuários avançados com backup validado.
- **Critério de conclusão:** pacote de atualização 100% microSD validado com *rollback* funcional e roadmap pós-v1.0 documentado.
