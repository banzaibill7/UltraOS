# Instalação na Memória Interna (eMMC) e Análise de Riscos

Este documento responde diretamente à pergunta: **podemos instalar o UltraOS por cima do sistema atual na memória interna do GKD 350H Ultra? Quais são os riscos?**

**Resposta curta:** **Sim, é possível** — tanto em modo de coexistência (*dual-boot / side-by-side*) quanto substituindo as partições do sistema original. Porém, **não recomendamos começar sobrescrevendo o eMMC**. O caminho seguro é desenvolver 100% no **cartão microSD**, validar um backup integral e os modos de recuperação, e só então optar por instalar na memória interna (preferencialmente em coexistência).

## 1. Comparação dos 3 Modos de Instalação

| Modo | O que toca no eMMC | Reversibilidade | Risco | Uso recomendado |
|---|---|---|---|---|
| **Modo 1 — 100% microSD** | **Nada** (eMMC permanece intacto) | Imediata: basta desligar e remover o cartão | **Mínimo** | Desenvolvimento ativo, testes de kernel/UI/drivers |
| **Modo 2 — Coexistência no eMMC (*side-by-side*)** | Preserva setores `0..32767` e arquivos stock; adiciona `p1:/ultraos/`, `p2:/ultraos-data/` e substitui `boot.scr` mantendo `boot.scr.stock` | Alta: fallback automático após falhas de boot + atalho de retorno ao stock | **Baixo a Moderado** | Uso diário na memória interna (**recomendado** para eMMC) |
| **Modo 3A — Sobrescrita das partições `p1`/`p2`** | Mantém setores `0..32767` (MBR + `idbloader` + U-Boot FIT); substitui o conteúdo de `p1` e `p2` | Exige restauração do backup via UMS (`Menu + Home`) ou cartão de resgate | **Alto** | Quando não se quer mais manter o ROCKNIX stock |
| **Modo 3B — Sobrescrita do disco inteiro (`0..fim`)** | Sobrescreve MBR, `idbloader`, U-Boot FIT, `p1` e `p2` | Se falhar, aparelho não dá vídeo e não boota microSD — exige **Maskrom** | **Crítico** | Apenas para restore completo ou troca planejada de bootloader |

### Detalhe importante sobre o Modo 1 (microSD)

O U-Boot do eMMC procura `boot.scr` primeiro no cartão microSD (`boot_targets=mmc1 mmc0 ...`). Contudo, o kernel stock carrega um initramfs embutido que força a montagem de `/dev/mmcblk0p1` e `/dev/mmcblk0p2` pelo nome (e os aliases do DTB colocam o eMMC em `mmc0`). Por isso:

- Para bootar **o sistema stock** pelo cartão (cartão de resgate), os DTBs no cartão precisam trocar os aliases `mmc0` ↔ `mmc1`.
- Para bootar **o UltraOS** pelo cartão, devemos usar um **`initrd` próprio** que monte explicitamente o rootfs a partir do microSD (ex.: por `LABEL`/`UUID` ou parâmetro `ultraos.disk=mmcblk1`), garantindo **zero escritas no eMMC**.

### Detalhe sobre o Modo 2 (Coexistência *side-by-side*)

O modelo mais seguro para rodar no eMMC aproveita o fato de a partição `p1` ter ~3 GB (`vfat`) e `p2` ter vários GB livres (`ext4`):

1. Os setores `0..32767` (bootloader) **nunca são escritos**.
2. `boot.scr` original é preservado como `boot.scr.stock`.
3. O kernel `Image`, os DTBs e o `SYSTEM` stock continuam intactos e podem ser montados somente-leitura (ex.: em `/stock`) para referenciar blobs Mali/Wi-Fi/módulos *in-place*.
4. Os arquivos do UltraOS vivem isolados em `p1:/ultraos/` e `p2:/ultraos-data/`.
5. Se `initrd.uimg` ou o rootfs do UltraOS falharem (ou após N boots incompletos), o script de boot ou initrd faz fallback automático para o stock (`boot.scr.stock` / `/init` original).

## 2. Matriz de Riscos

| Risco | Severidade | Probabilidade | Impacto e Mitigação |
|---|---|---|---|
| **Perda irreversível do stock sem backup** | Alta | Alta (se pular Fase 0) | Não há garantia de imagem oficial de fábrica publicada pela GKD para todas as revisões. **Mitigação:** backup bruto completo `mmcblk0.img.zst` com MD5 verificado antes de escrever no eMMC. |
| **Corrupção do bootloader (setores `64..32767`)** | Crítica | Baixa (se não tocar) / Alta (no Modo 3B) | Aparelho liga apenas LED de energia, sem vídeo e **não boota microSD**. Como não existe SPI flash, não há recuperação via pinça CH341A. **Mitigação:** manter bootloader stock intacto e testar **Maskrom RK3576** antes. |
| **Queda de energia ou cabo desconectado durante flash** | Alta | Média | Partição corrompida ou tabela MBR danificada. **Mitigação:** bateria carregada (≥ 50% ou na tomada), `sync`/`fsync` e verificação por hash pós-gravação. |
| **Armadilha do cabo USB-C ↔ USB-C** | Média | Alta | O U-Boot do GKD 350H Ultra não negocia papel USB-C corretamente com cabos C-para-C; o PC não reconhece o modo UMS ou Maskrom. **Mitigação:** sempre usar cabo **USB-A para USB-C**. |
| **Loader Maskrom incompatível** | Alta | Média | Loaders de RK3568 que vêm em pacotes genéricos do `RKDevTool` **não funcionam** no RK3576S. **Mitigação:** gerar previamente o loader USB específico do RK3576 a partir do `rkbin` (`rk3576_ddr_*` + `rk3576_usbplug_*`). |
| **Desgaste do eMMC soldado (*flash wear*)** | Média | Média (longo prazo) | Como o eMMC é soldado na placa, escritas frequentes (logs, swaps, compilação, caches) reduzem sua vida útil. **Mitigação:** rootfs **SquashFS somente-leitura**, `/tmp`, `/run` e `/var/log` em `tmpfs`, swap em `zram`, e jogos/mídia pesada no microSD. |
| **Perda de blobs gráficos, Wi-Fi/BT e DTBs** | Alta | Média | Sem os blobs Mali `libmali`, firmwares Broadcom e DTBs da placa, o sistema perde aceleração 3D, Wi-Fi/BT, vídeo ou áudio. **Mitigação:** preservar a partição stock ou extrair cópia local privada (fora do Git). |
| **Risco térmico / PMIC / bateria com kernel customizado** | Alta | Baixa a Média | Configurações incorretas de reguladores (`RK806S-5`), carregador `bq25890` ou curvas térmicas podem causar superaquecimento ou falha de carregamento. **Mitigação:** usar inicialmente o kernel BSP stock `6.1.118` e validar limites térmicos em monitoração ativa antes de alterar clocks/tensões. |
| **Escrita acidental em `/storage/games-external`** | Baixa | Alta (no uso via SSH) | Sem cartão inserido, `/storage/games-external` é um diretório comum dentro de `mmcblk0p2` no eMMC. **Mitigação:** sempre conferir `mount` antes de copiar arquivos grandes. |
| **Bootloader em modo USB ignorando gravação de partição** | Baixa | Baixa | Endereços no `usbplug` (Maskrom) são absolutos (`0x0` = setor 0, sem offset `0x2000`). **Mitigação:** validar sempre os offsets e fazer leitura de MD5 após restaurar. |

## 3. Modos de Recuperação Verificados

Para qualquer operação de recuperação conectada ao PC, utilize **cabo USB-A para USB-C**. Para sair de qualquer modo USB/Maskrom, pressione e segure **Power**.

| Atalho ao ligar | Modo | Identificação USB no PC | Requisitos / Alcance |
|---|---|---|---|
| **Menu + Home** | U-Boot USB Mass Storage (`ums 0 mmc 0:0`) | `2207:0010` ("Linux UMS disk 0") | Expõe todo o eMMC como disco bruto. **Requer o U-Boot do eMMC intacto.** Útil para recuperar `p1` ou regravar backup sem driver especial. |
| **Volume Down** | **Rockchip Maskrom** (Boot ROM) | `2207:350E` ("Rockusb Device") | Tela preta. Funciona **mesmo com o bootloader do setor 64 zerado**. Exige loader USB **RK3576** + `RKDevTool` / `rkdeveloptool` + imagem completa `mmcblk0.img`. |
| Cartão microSD de resgate inserido | Linux de resgate via SD | N/A | **Requer o U-Boot do eMMC intacto.** Permite inspecionar, montar e restaurar `p1`/`p2` via SSH/terminal usando o backup no cartão. |

> **Nota sobre eMMC `boot0`/`boot1`:** essas partições de hardware podem conter resíduos antigos de fábrica não usados pelo RK3576. **Não** as apague ou sobrescreva durante restaurações.

## 4. Checklist Obrigatório Antes de Qualquer Escrita no eMMC

Não avance para o Modo 2 ou Modo 3 sem concluir **todos** os itens abaixo:

- [ ] Reconhecimento completo salvo fora do aparelho (`tools/recon/device-recon.sh`).
- [ ] Backup integral de `/dev/mmcblk0` concluído, compactado (`.img.zst`) e verificado com hash MD5/SHA-256 (idealmente em duas cópias distintas).
- [ ] Verificação da capacidade real e tabela de partições do eMMC da sua unidade.
- [ ] Teste de leitura do modo **Menu + Home** (UMS) com cabo **USB-A → USB-C**.
- [ ] Loader USB **RK3576** preparado localmente (a partir de `rkbin`) e modo **Volume Down** (Maskrom) validado ao menos em modo leitura (`Read Flash ID` / `Read Flash Info`).
- [ ] Cartão microSD de resgate preparado e testado em boot real (confirmando que o eMMC não é montado automaticamente).
- [ ] UltraOS já estável e testado previamente no **Modo 1 (100% microSD)** com vídeo, controles e acesso SSH funcionando.
- [ ] Bateria acima de **50%** (ou conectado a carregador estável).
