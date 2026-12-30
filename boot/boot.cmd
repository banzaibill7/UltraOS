# ==============================================================================
# UltraOS — Template de Script de Boot U-Boot (GKD 350H Ultra / RK3576S)
# ==============================================================================
# TODO / TEMPLATE: NÃO COMPILAR NEM GRAVAR NO APARELHO ANTES DA FASE 0!
# Os endereços de memória, índice do controlador MMC (mmc 0 vs mmc 1), nomes
# exatos de DTB, propriedade de timing de 60 Hz e comando de fallback precisam
# ser confirmados na sua unidade física via recon e testados 100% no microSD.
#
# Compilação futura (referência):
#   mkimage -C none -A arm64 -T script -d boot/boot.cmd out/boot.scr
# ==============================================================================

echo "=== UltraOS boot.cmd (template) ==="

# TODO: Confirmar endereços seguros de carga no U-Boot do RK3576S (ex.: lidos de
# printenv / boot.scr stock durante a Fase 0).
setenv ultraos_kernel_addr  "${kernel_addr_r}"
setenv ultraos_fdt_addr     "${fdt_addr_r}"
setenv ultraos_ramdisk_addr "${ramdisk_addr_r}"

# TODO: Selecionar dispositivo/partição de boot automaticamente (SD = mmc1 em
# boot_targets no U-Boot stock; confirmar mapeamento real em runtime).
setenv ultraos_dev   "1:1"
setenv ultraos_prefix "/ultraos"

# Seleção de DTB conforme saída de vídeo escolhida no U-Boot (ex.: hdmi_detect)
# Valores típicos no stock ROCKNIX: rk3576-gkd-atom{,-hdmi,-usbdp}.dtb
setenv ultraos_dtb "rk3576-gkd-atom.dtb"
if test "${hdmi_detect}" = "hdmi"; then
    setenv ultraos_dtb "rk3576-gkd-atom-hdmi.dtb"
elif test "${hdmi_detect}" = "usbdp"; then
    setenv ultraos_dtb "rk3576-gkd-atom-usbdp.dtb"
fi

# Parâmetros de kernel (TODO: validar console e flags com o recon da unidade)
setenv bootargs "rdinit=/ultraos/init ultraos.disk=mmcblk1 quiet console=ttyFIQ0 consoleblank=0 fbcon=rotate:3"

# Tenta carregar kernel, DTB e initrd do UltraOS
if load mmc ${ultraos_dev} ${ultraos_kernel_addr} /Image; then
    if load mmc ${ultraos_dev} ${ultraos_fdt_addr} /${ultraos_dtb}; then
        fdt addr ${ultraos_fdt_addr}
        fdt resize 8192

        # TODO (Fase 3): opcionalmente ajustar timing do painel DSI-1 de ~59.11 Hz
        # para 60 Hz exatos via `fdt set <caminho-do-no-timing> clock-frequency ...`
        # após inspecionar o DTB real da sua unidade com dtc.

        if load mmc ${ultraos_dev} ${ultraos_ramdisk_addr} ${ultraos_prefix}/initrd.uimg; then
            echo "Iniciando UltraOS..."
            booti ${ultraos_kernel_addr} ${ultraos_ramdisk_addr} ${ultraos_fdt_addr}
        fi
    fi
fi

# Fallback seguro para o boot.scr original (Modo 2 - coexistência no eMMC)
echo "Falha ao carregar UltraOS — tentando fallback para boot.scr.stock..."
if test -e mmc 0:1 /boot.scr.stock; then
    if load mmc 0:1 ${scriptaddr} /boot.scr.stock; then
        source ${scriptaddr}
    fi
fi

echo "ERRO: Nenhum sistema bootavel encontrado."
