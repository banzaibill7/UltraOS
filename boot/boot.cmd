# UltraOS a0.1 - Boot Script U-Boot (Modo 1: 100% microSD, eMMC somente-leitura)
# Compilar com: python3 tools/build/mkboot.py script boot/boot.cmd out/boot.scr
#
# Regras do shell hush do U-Boot 2017.09:
#   - Apenas 1 condicao por bloco if
#   - ZERO apostrofos fora de linhas iniciadas com #

if test "x${devtype}" = "x"; then
	setenv devtype mmc
fi
if test "x${devnum}" = "x"; then
	setenv devnum 1
fi
if test "x${distro_bootpart}" = "x"; then
	setenv distro_bootpart 1
fi
setenv bdev "${devtype} ${devnum}:${distro_bootpart}"

setenv rotate 0
setenv panel 0
if test "${hdmi_detect}" = "1"; then
	setenv dtb rk3576-gkd-atom-hdmi.dtb
elif test "${hdmi_detect}" = "2"; then
	setenv dtb rk3576-gkd-atom-usbdp.dtb
else
	setenv dtb rk3576-gkd-atom.dtb
	setenv rotate 3
	setenv panel 1
fi

# Carrega o initrd primeiro enquanto ${bdev} (microSD) ja esta ativo; depois
# carrega Image e DTB tentando primeiro ${bdev} e caindo para leitura RO da
# particao /flash do eMMC (mmc 0:1). Nada e escrito no eMMC.
setenv have_initrd 0
if load ${bdev} ${ramdisk_addr_r} ultraos/initrd.uimg; then
	setenv have_initrd 1
fi

setenv have_kernel 0
if test "${have_initrd}" = "1"; then
	if load ${bdev} ${kernel_addr_r} Image; then
		setenv have_kernel 1
	fi
fi
if test "${have_initrd}" = "1"; then
	if test "${have_kernel}" = "0"; then
		if load mmc 0:1 ${kernel_addr_r} Image; then
			setenv have_kernel 1
		fi
	fi
fi

setenv have_dtb 0
if test "${have_initrd}" = "1"; then
	if load ${bdev} ${fdt_addr_r} ${dtb}; then
		setenv have_dtb 1
	fi
fi
if test "${have_initrd}" = "1"; then
	if test "${have_dtb}" = "0"; then
		if load mmc 0:1 ${fdt_addr_r} ${dtb}; then
			setenv have_dtb 1
		fi
	fi
fi

setenv loaded 0
if test "${have_kernel}" = "1"; then
	if test "${have_dtb}" = "1"; then
		if test "${have_initrd}" = "1"; then
			setenv loaded 1
		fi
	fi
fi

if test "${loaded}" = "1"; then
	fdt addr ${fdt_addr_r}
	fdt resize 8192
	# Evita espera de deteccao de carregador no USB2 PHY durante o boot
	fdt set /syscon@2602e000/usb2-phy@0/otg-port rockchip,vbus-always-on
fi

# Ajusta timing do painel interno DSI-1 em RAM para 60.01 Hz (padrao: 59.11 Hz)
if test "${loaded}" = "1"; then
	if test "${panel}" = "1"; then
		fdt set /dsi@27d80000/panel@0/display-timings/timing0 clock-frequency <169715000>
		fdt set /dsi@27d80000/panel@0/display-timings/timing0 hfront-porch <124>
	fi
fi

if test "${loaded}" = "1"; then
	setenv bootargs "fbcon=rotate:${rotate} console=/dev/ttyFIQ0 quiet loglevel=0 consoleblank=0 vt.global_cursor_default=0 rdinit=/ultraos/init initcall_blacklist=raid6_select_algo rcupdate.rcu_expedited=1 ultraos.disk=mmcblk${devnum}"
	booti ${kernel_addr_r} ${ramdisk_addr_r} ${fdt_addr_r}
fi

# Fallback seguro para o boot.scr stock do eMMC se algo nao carregar
echo "UltraOS: falha ao carregar arquivos de boot, iniciando ROCKNIX stock"
if load mmc 0:1 ${pxefile_addr_r} boot.scr; then
	source ${pxefile_addr_r}
fi
