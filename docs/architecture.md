# Arquitetura do UltraOS

Este documento descreve a arquitetura proposta para o **UltraOS** no **GKD 350H Ultra (Rockchip RK3576S)**, comparando as abordagens de base de sistema operacional e detalhando o fluxo de boot e os subsistemas críticos.

## 1. Escolha da Base do Sistema

| Critério | **Abordagem A — Userland próprio + Kernel BSP stock** *(recomendada para iniciar)* | **Abordagem B — 100% Mainline (longo prazo)** |
|---|---|---|
| **Bootloader** | Reutiliza U-Boot do eMMC (carrega `boot.scr` próprio) | U-Boot mainline + TF-A (maior risco ao gravar no eMMC) |
| **Kernel e DTB** | Linux `6.1.118` BSP stock + DTBs da placa (`rk3576-gkd-atom*.dtb`) | Linux mainline `6.12+` / `7.x` + escrita própria de DTS para a placa |
| **GPU / Vídeo 2D** | `libmali` (GLES/EGL/Vulkan/GBM) + Rockchip `librga` | Mesa Panfrost (suporte em evolução para Mali-G52/RK3576) |
| **Áudio DAC ES9018K2M** | Funcional desde o início (com hook de restauração pós-resume) | Requer validação/porta do *machine driver* e rotas ALSA |
| **Wi-Fi / BT Broadcom** | `bcmdhd.ko` + firmware stock funcionais | Requer configuração de `brcmfmac`/DTB/firmware no mainline |
| **Deep sleep / Bateria** | Funcional (`s2idle [deep]`, `bq25890`, `hym8563`) | Alto esforço de bring-up e depuração energética |
| **Tempo até o 1º boot útil** | Rápido (foco no OS, daemons, UI e experiência) | Longo (meses de bring-up de drivers e Device Tree) |
| **Consumo / Boot time** | Muito baixo (~4–5 s até menu, <80 MB RAM com BusyBox/Buildroot) | Similar após maduro |

### Estratégia oficial definida (v1.0)

Seguir a **Abordagem A** em **Modo 1 — 100% microSD comum** (sem exigir microSD Express e **preservando integralmente o eMMC original**). O U-Boot já presente no eMMC (`boot_targets=mmc1 mmc0 ...`) carrega `boot.scr` do microSD (`mmc 1:1`); a partir daí, o carregamento opera de forma híbrida e **estritamente somente-leitura** sobre a partição de boot do eMMC:

- O `boot.scr` no microSD pode carregar `Image` e DTBs diretamente da `mmc 0:1` em modo **somente-leitura** (zero escritas no eMMC e sem redistribuir arquivos proprietários), iniciando `ultraos/initrd.uimg` do próprio microSD.
- O `initrd` do UltraOS monta `rootfs.squashfs` do microSD como `/` (RO), monta `/dev/mmcblk0p1` **estritamente somente-leitura (`-o ro`)** para expor `SYSTEM` em `/stock` (acessando `bcmdhd.ko`, firmwares Wi-Fi/BT e `libmali` 64/32-bit *in-place*), **nunca monta `/dev/mmcblk0p2`** (`/storage` do stock), e utiliza exclusivamente o microSD para `/data`, ROMs, PICO-8, Ports e músicas.

A pilha base usa **Buildroot (`br2-external`) + BusyBox + `initrd` próprio + rootfs SquashFS somente-leitura**, eliminando systemd e Wayland pesados para entregar boot rápido, baixo consumo de RAM e execução fluida em `1600×1440` (10:9). Uma transição para a **Abordagem B** (mainline) poderá ser avaliada no futuro sem reescrever o userland nem a interface.

## 2. Fluxo de Boot (SD-first e Coexistência)

```mermaid
flowchart TD
    A["BootROM RK3576S (eMMC)"] --> B["idbloader + U-Boot FIT (eMMC, setores 64..32767)"]
    B --> C{"Tecla de recuperação?"}
    C -->|"Volume Down"| M["Rockchip Maskrom (USB 2207:350E)"]
    C -->|"Menu + Home"| U["U-Boot USB Mass Storage (USB 2207:0010)"]
    C -->|"Normal"| D{"boot.scr no microSD (mmc1)?"}
    D -->|"Sim (Modo 1)"| E["Carrega Kernel + DTB + initrd UltraOS do microSD"]
    D -->|"Não"| F["Executa boot.scr do eMMC (p1)"]
    F --> G{"Modo 2: ultraos/ saudável?"}
    G -->|"Não ou fallback acionado"| S["boot.scr.stock → ROCKNIX original"]
    G -->|"Sim"| H["Carrega Kernel/DTB stock + initrd UltraOS"]
    E --> I["/init do UltraOS monta SquashFS RO + tmpfs + /data"]
    H --> I
    I --> J["Init (BusyBox) → daemons de hardware → UI UltraOS (1600×1440)"]
```

Mecanismo de segurança previsto caso o **Modo 2** (coexistência no eMMC) seja adotado no futuro: contador de tentativas de boot em `/ultraos-data/`. Como decisão oficial da v1.0, o UltraOS opera **exclusivamente no Modo 1 (100% microSD)** — remover o cartão devolve o aparelho ao sistema original imediatamente.

## 3. Camadas e Subsistemas Críticos

### Vídeo, UI XMB e Ondas PSP (`1440×1600` físico → `1600×1440` lógico)
- O painel `DSI-1` opera fisicamente em retrato (`1440×1600`).
- Sem Wayland/Sway, a pilha gráfica da interface usa **SDL2 + OpenGL ES 2.0** sobre **KMS/DRM direto** (`libmali` GBM/EGL/GLES/Vulkan).
- A rotação de **270°** deve ser acelerada pelo bloco 2D **Rockchip RGA (`librga`)**, evitando cópia/rotação por CPU e expondo área lógica **`1600×1440` (10:9)** para UI, apps e emuladores.
- As **2 ondas assíncronas estilo PSP** rodam via shader **GLES 2.0 leve a 60 fps**, com baixo custo de CPU/bateria e opção de intensidade/desativação.
- O script de boot pode aplicar ajuste no DTB (`fdt set`) para fixar exatamente **60 Hz** (em vez de ~59.11 Hz padrão de fábrica), a ser validado na Fase 3.
- Saídas micro-HDMI e USB-C DP devem ser selecionadas via DTBs correspondentes (`-hdmi`, `-usbdp`).

### Áudio: SFX estilo PS5 e Player Hi-Fi (`ES9018K2M`)
A arquitetura separa claramente os dois perfis de áudio sobre **ALSA** (`card 0: rockchipes9018`):
- **SFX da interface (estilo PS5):** samples curtos e suaves pré-carregados em memória (*whoom*, *zhoom*, clique cristalino, retorno) com baixa latência, volume independente e liberação imediata do dispositivo ALSA ao abrir jogos ou o player Hi-Fi.
- **Player de Música Hi-Fi (DAP):** acesso **ALSA direto / *bit-perfect*** ao DAC **ESS ES9018K2M** (PCM até 32-bit/384 kHz, FLAC/WAV/ALAC/OGG/MP3 e DSD quando suportado pelo driver), com reprodução *gapless* e zero resampling desnecessário.
- **Hook obrigatório de *resume*:** restaurar o volume do DAC ES9018K2M após saída de *deep sleep*.

### Energia, Suspensão e Térmica
- Suspensão profunda via `/sys/power/state` (`mem` / `deep`).
- **Debounce / cooldown de `KEY_POWER`:** ignorar o evento falso `KEY_POWER` disparado pelo `rk805 pwrkey` em todo *wake*.
- **RTC `hym8563`:** arredondar alarmes programados para múltiplos de 1 minuto.
- Gerenciador de perfis de energia ajustando `cpufreq` (`policy0` A53 e `policy4` A72), GPU (`27800000.gpu`) e `dmc`, com atenção especial à temperatura durante carregamento 18 W (`bq25890-charger`).

### Controles e Entrada
- Leitura direta via `/dev/input/event*` (`evdev`) com camada de abstração unificada para UI e apps.
- Nenhum fluxo da UI pode depender de touchscreen (hardware sem toque).
- Suporte a vibração via `FF_RUMBLE` (`pwm-vibrator`).

### Armazenamento, Emuladores v1.0 e Suporte a Ports
- **Execução 100% microSD:** raiz imutável **SquashFS somente-leitura** (`rootfs.squashfs`), mantendo `/tmp`, `/run` e logs em `tmpfs` e swap comprimida em `zram` (protegendo também a durabilidade do cartão microSD).
- **Dados persistentes isolados:** diretório/partição de dados no próprio microSD para configurações, chaves SSH, histórico, saves, ROMs, músicas e cache de RetroAchievements.
- **Escopo de emulação v1.0:** RetroArch/libretro e cores otimizados até **Sega Saturn, Dreamcast e N64** (mais **PICO-8**, NDS e PSP). **PS2, GameCube e Wii** ficam fora da v1.0 (update extra futuro).
- **Ports / PortMaster:** userland `aarch64` com `glibc ≥ 2.40` e camada compatível `armhf` 32-bit em `/usr/lib32` (via segundo alvo Buildroot) para garantir ampla compatibilidade com ports Linux nativos e PortMaster.

## 4. Diretriz de Separação de Licença e Blobs

Seguindo as boas práticas para sistemas embarcados distribuíveis:
- O repositório Git do UltraOS contém **apenas** código, patches, scripts, manifestos e configurações de autoria do projeto ou open source.
- Nenhum arquivo proprietário extraído do aparelho (`libmali*`, firmwares Broadcom, kernel/DTB binário stock, `rkbin`) é commitado ou redistribuído.
- Em builds locais, esses arquivos entram como camada externa somente-leitura ou são linkados *in-place* em `/stock` no aparelho.
