# Hardware — Game Kiddy GKD 350H Ultra

Ficha técnica consolidada para o desenvolvimento do **UltraOS**, baseada em documentação pública da plataforma **RK3576S** e medições comunitárias do modelo de varejo lançado em 2026.

> **Aviso de validação:** alguns lotes ou revisões podem variar (por exemplo, capacidade real do eMMC ou versão do firmware stock — há menções a lotes iniciais com IUX 3.0 beta). Sempre confirme os valores na sua unidade real usando [`tools/recon/device-recon.sh`](../tools/recon/device-recon.sh) na Fase 0.

> **Não confundir:** este documento trata do **GKD 350H Ultra (2026, Rockchip RK3576S ARM64)** e **não** do antigo GKD 350H (2019, Ingenic JZ4770 MIPS).

## 1. Plataforma e Processamento

| Item | Especificação |
|---|---|
| **SoC** | Rockchip **RK3576S** (variante ARM64, processo 8 nm) |
| **CPU** | Octa-core big.LITTLE: `4× Cortex-A53` (`policy0`, 408–2016 MHz) + `4× Cortex-A72` (`policy4`, 408–2208 MHz) |
| **GPU** | Arm **Mali-G52 MC3** (Bifrost, 300–900 MHz, `27800000.gpu`) |
| **Motor 2D** | Rockchip **RGA** (aceleração para rotação/composição de vídeo) |
| **NPU** | 3 TOPS (presente no RK3576S) |
| **RAM** | 2 GB LPDDR4X (~1962 MB visíveis pelo Linux) + 1.5 GB swap em `zram` (no stock) |
| **Governadores CPU** | `interactive conservative ondemand userspace powersave performance schedutil` |
| **Governadores GPU/DMC** | `dmc_ondemand vop2_ondemand userspace powersave performance simple_ondemand` |

Nota do perfil stock: `SLOW_CORES` costuma apontar para os núcleos `0-3` (A53) e `FAST_CORES` para `4-5` (A72), enquanto os `policy` expõem todos os núcleos `0-3` e `4-7`.

## 2. Armazenamento Interno (eMMC) e Expansão

- **Controlador interno:** `/dev/mmcblk0` (`mmc0` / `2a330000.mmc`, `dwcmshc`).
- **Capacidade:** anunciado comercialmente como **8 GB** em algumas lojas, porém unidades reais medidas possuem chip **`SPeMMC` de ~15.6 GB** soldado na placa.
- **SPI flash:** **ausente** (sem `/proc/mtd`, sem barramento SPI de boot). Toda a cadeia de boot reside na área de usuário do eMMC.
- **Partições de hardware (`mmcblk0boot0` / `mmcblk0boot1`):** existem (4 MB cada), porém o BootROM do RK3576 **carrega da área de usuário**. Não altere `boot0`/`boot1`.
- **Slot externo:** microSD em `/dev/mmcblk1` (`mmc1` / `2a310000.mmc`, `dw-mshc`).

### Layout de Fábrica (tabela **MBR**, não GPT)

| Região / Partição | Offset / Tamanho | Sistema de arquivos | Função no stock |
|---|---|---|---|
| MBR | setor `0` | — | Tabela de partições DOS/MBR |
| `idbloader` (`RKNS`) | setor `64` | raw | DDR init + Rockchip vendor U-Boot SPL 2017.09 |
| U-Boot FIT | `8 MiB` | raw | U-Boot + BL31 + OP-TEE |
| `p1` (`/dev/mmcblk0p1`) | setor `32768` (16 MiB), ~3.0 GB | `vfat` | Montada RO em `/flash`: `boot.scr`, `Image` (Linux 6.1.118), DTBs e `SYSTEM` (squashfs ~2.2 GB) |
| `p2` (`/dev/mmcblk0p2`) | restante até o fim (~11.6 GB em chip de 15.6 GB) | `ext4` | Montada RW em `/storage`: dados do usuário, configs, `/storage/.config/system.d/` |

### Ordem de Boot Observada

- No U-Boot gravado no eMMC: `boot_targets=mmc1 mmc0 mtd2 mtd1 mtd0 usb0 pxe dhcp` e `bootdelay=0`.
- Na prática, o U-Boot do eMMC procura **`boot.scr` no microSD antes do eMMC**.
- Porém, o BootROM/SPL **não** executa um U-Boot alternativo gravado apenas no cartão microSD quando o bootloader do eMMC está ausente ou corrompido — em testes práticos, apenas o bootloader do eMMC iniciou o aparelho.
- **Atenção sobre `mmcblk`:** no kernel stock, os aliases do Device Tree fixam `mmc0` = eMMC e `mmc1` = microSD. Além disso, o initramfs embutido no `Image` stock monta `/dev/mmcblk0p1` e `p2` **pelo nome fixo**, ignorando de qual mídia o U-Boot carregou o script. Para bootar o stock a partir do SD, é necessário trocar os aliases `mmc0`/`mmc1` no DTB; para o UltraOS, recomenda-se usar `initrd` próprio que identifica explicitamente a partição raiz.

## 3. Tela e Saídas de Vídeo

| Propriedade | Detalhe |
|---|---|
| **Painel interno** | 3.5" IPS laminada (`DSI-1`), vidro temperado |
| **Resolução física** | **1440×1600** (retrato nativo) |
| **Orientação lógica** | Rotação de **270°** → **1600×1440** (proporção **10:9**, 615 PPI) |
| **Touchscreen** | **Não possui** (toda a navegação deve ser feita por botões) |
| **Taxa de atualização** | Nominal **60 Hz**; o padrão de fábrica roda a ~**59.11 Hz** salvo ajuste no DTB via `fdt set` |
| **Backlight** | `/sys/class/backlight/backlight` (`max_brightness=255`, `bl_power`) |
| **Saídas externas** | micro-HDMI (topo) e suporte a USB-C DP (`DP-1` / DTBs dedicados) |
| **DTBs stock** | `rk3576-gkd-atom.dtb`, `rk3576-gkd-atom-hdmi.dtb`, `rk3576-gkd-atom-usbdp.dtb` |

No stock, o Sway aplica `output DSI-1 transform 270`. Em um sistema leve sem Wayland/Sway (KMSDRM direto), a rotação precisa ser feita por `librga` / SDL2 modificado / compositor próprio para entregar `1600×1440` às aplicações com baixo custo de CPU.

## 4. Áudio Hi-Fi

- **DAC dedicado:** **ESS ES9018K2M** (`card 0: rockchipes9018`, `dailink-multicodecs es9018k2m-dai-0`).
- **Capacidades:** PCM até 32-bit/384 kHz e decodificação DSD (segundo especificações do chip/hardware). Sem entrada de captura/microfone.
- **Saídas:** alto-falantes estéreo AAC duplos (câmaras acústicas inferiores) e saída P2 3.5 mm amplificada.
- **Controles ALSA:** `Master`, `Capture` (no stock há um bug inofensivo onde `start_es.sh` tenta ajustar `Digital`).
- ***Quirk* conhecido de suspensão:** ao acordar de *deep sleep*, o kernel BSP stock perde o volume configurado no DAC ES9018K2M. Um hook de *wake* deve reaplicar o nível de volume salvo.

## 5. Controles e Entradas (`evdev`)

| Dispositivo | Nome | Eventos / Notas |
|---|---|---|
| `event0` | `rk805 pwrkey` | `KEY_POWER` (116) |
| `event1` | `bt-powerkey` | `KEY_POWER` (116), wake via Bluetooth |
| `event2` | `gpio-keys` | `KEY_VOLUMEDOWN` (114), `KEY_VOLUMEUP` (115) |
| `event3` / `js0` | `gkd_atom_joypad` | Botões abaixo, 1 analógico esquerdo TMR Hall-effect (`ABS_X`/`ABS_Y`, faixa reportada `-900..899`, fuzz/flat 32) e vibração `pwm-vibrator` (`FF_RUMBLE`) |
| `event4` / `js5` | `gsensor` | Acelerômetro (`ABS_X`/`ABS_Y`/`ABS_Z`, ±32768) |

### Mapeamento Físico de Botões (verificado via `evtest`)

| Botão físico | Código Linux | Botão físico | Código Linux |
|---|---|---|---|
| **A** | `BTN_EAST` (305) | **Select** | `BTN_SELECT` (314) |
| **B** | `BTN_SOUTH` (304) | **Start** | `BTN_START` (315) |
| **X** | `BTN_NORTH` (307) | **Home** | `BTN_TRIGGER_HAPPY1` (704) |
| **Y** | `BTN_WEST` (308) | **Menu** | `BTN_MODE` (316) |
| **L1** | `BTN_TL` (310) | **L3** (clique do analógico) | `BTN_THUMBL` (317) |
| **R1** | `BTN_TR` (311) | **D-pad Up / Down** | `BTN_DPAD_UP` (544) / `BTN_DPAD_DOWN` (545) |
| **L2** (digital) | `BTN_TL2` (312) | **D-pad Left / Right** | `BTN_DPAD_LEFT` (546) / `BTN_DPAD_RIGHT` (547) |
| **R2** (digital) | `BTN_TR2` (313) | **Vol+ / Vol-** | `KEY_VOLUMEUP` (115) / `KEY_VOLUMEDOWN` (114) |

Observações adicionais:
- Apenas **1 analógico** (esquerdo); não existe analógico direito nem `BTN_THUMBR`.
- D-pad emite botões discretos (`BTN_DPAD_*`), não `ABS_HAT0X/Y`.
- Não há `/sys/class/leds` (sem LEDs controláveis por software).

## 6. Conectividade, Energia e Suspensão

- **Wi-Fi / Bluetooth:** Wi-Fi 5 dual-band (2.4/5 GHz) + Bluetooth 4.2, módulo Broadcom em SDIO (`mmc2` / `2a320000.mmc`), driver `bcmdhd` (referenciado também como `ap6611s-bluetooth`).
- **USB:** controlador USB-C OTG (`usb@23000000`) com suporte a modo *device*/gadget (necessário para UMS e Maskrom).
- **Bateria e carregamento:** 5000 mAh, carregamento rápido USB-C PD até 18 W gerenciado pelo carregador TI **BQ25892** (`bq25890-charger`, `/sys/class/power_supply/battery` e `tcpm-source-psy-*`).
- **Sensores térmicos:** zonas `soc`, `bigcore`, `little-core`, `ddr`, `npu`, `gpu`, `charger`, `battery`.
- **Suspensão (*deep sleep*):** `/sys/power/mem_sleep` = `s2idle [deep]`. Entra e acorda de forma limpa com Power ou RTC (`hym8563@51`).
- ***Quirks* conhecidos de energia:**
  1. **Falso `KEY_POWER` ao acordar:** todo *resume* (inclusive alarme do RTC) emite um par `KEY_POWER` down/up em `event0`. O daemon de energia do UltraOS precisa aplicar um *cooldown* pós-wake para não dormir novamente logo após acordar.
  2. **Alarme RTC de 1 minuto:** o `hym8563` possui resolução de apenas 1 minuto (pode disparar até 59 s antes no início do minuto alvo).

## 7. Sistema Original (Stock)

- **Identidade medida:** `ROCKNIX` (`20260613`, commit `c8ed06c7`), kernel `Linux 6.1.118 aarch64` (compilado em Jul 2026), `glibc 2.40`, BusyBox `1.36.1`.
- **Pilha gráfica/áudio:** Sway/Wayland + PipeWire 1.2.6 / WirePlumber + EmulationStation + RetroArch.
- **Serviços úteis para desenvolvimento:** `sshd` (root) e compartilhamento Samba via Wi-Fi.
- **Armadilha de caminho:** sem cartão microSD inserido, `/storage/games-external` é uma pasta comum no eMMC — qualquer escrita lá cai na memória interna.

## 8. Inventário de Componentes Proprietários / Stock

Estes componentes **não** são armazenados no repositório do UltraOS; quando reutilizados (Abordagem A), devem ser lidos diretamente do sistema stock do próprio aparelho:

- **Kernel e DTBs:** `Image` (`6.1.118`), `rk3576-gkd-atom{,-hdmi,-usbdp}.dtb` e árvore de módulos `/usr/lib/modules/6.1.118/` (em especial `bcmdhd.ko`).
- **GPU Arm Mali Bifrost G52 (64-bit e 32-bit):** `libmali.so.1.9.0`, `libmali-hook.so.1.9.0`, `libmali-vulkan-g52.so`, `mali.json` e wrappers (`libEGL`, `libGLESv1_CM`, `libGLESv2`, `libgbm`, `libwayland-egl`).
- **Firmware Broadcom Wi-Fi/BT:** `/usr/lib/firmware/fw_bcm4345*.bin`, `nvram_ap625*.txt`, `BCM4345C*.hcd`.
- **Loader USB para Maskrom:** construído localmente a partir do `rkbin` oficial da Rockchip (`rk3576_ddr_*` + `rk3576_usbplug_*`).
