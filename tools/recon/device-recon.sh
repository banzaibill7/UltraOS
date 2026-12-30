#!/bin/sh
# ==============================================================================
# UltraOS — Script de reconhecimento SOMENTE-LEITURA (GKD 350H Ultra)
# ==============================================================================
# Uso recomendado (a partir do seu computador, via SSH):
#   ssh root@<IP_DO_APARELHO> 'sh -s' < tools/recon/device-recon.sh > recon-gkd350h-ultra.txt
#
# Garantias:
#   - Estritamente POSIX sh (compatível com BusyBox ash do ROCKNIX).
#   - Estritamente SOMENTE-LEITURA: não cria, altera ou remove arquivos.
#   - Toda saída é enviada para stdout.
# ==============================================================================

has_cmd() {
    command -v "$1" >/dev/null 2>&1
}

section() {
    printf '\n'
    printf '==============================================================================\n'
    printf '## %s\n' "$1"
    printf '==============================================================================\n'
}

show_file() {
    _sf_path="$1"
    printf '\n--- %s ---\n' "$_sf_path"
    if [ -r "$_sf_path" ]; then
        cat "$_sf_path"
    else
        printf '[ausente ou ilegível]\n'
    fi
}

show_dt_string() {
    _dt_path="$1"
    printf '\n--- %s ---\n' "$_dt_path"
    if [ -r "$_dt_path" ]; then
        tr '\0' '\n' < "$_dt_path"
    else
        printf '[ausente ou ilegível]\n'
    fi
}

printf 'UltraOS device recon (SOMENTE-LEITURA)\n'
if has_cmd date; then
    printf 'Data (relógio do aparelho): %s\n' "$(date)"
fi

# ------------------------------------------------------------------------------
# 1. Identidade do sistema
# ------------------------------------------------------------------------------
section "1. Identidade do sistema"
show_file /etc/os-release
printf '\n--- uname -a ---\n'
uname -a 2>/dev/null || printf '[uname indisponível]\n'
printf '\n--- hostname ---\n'
if has_cmd hostname; then
    hostname 2>/dev/null || true
elif [ -r /proc/sys/kernel/hostname ]; then
    cat /proc/sys/kernel/hostname
else
    printf '[hostname indisponível]\n'
fi
show_file /proc/cmdline
show_dt_string /sys/firmware/devicetree/base/model
show_dt_string /sys/firmware/devicetree/base/compatible

# ------------------------------------------------------------------------------
# 2. CPU, frequências e memória
# ------------------------------------------------------------------------------
section "2. CPU, frequências e memória"
printf '\n--- /proc/cpuinfo (resumo) ---\n'
if [ -r /proc/cpuinfo ]; then
    grep -E '^(processor|model name|Hardware|CPU implementer|CPU architecture|CPU variant|CPU part|CPU revision|BogoMIPS)' /proc/cpuinfo || cat /proc/cpuinfo
else
    printf '[ausente]\n'
fi

printf '\n--- free -m ---\n'
if has_cmd free; then
    free -m 2>/dev/null || free 2>/dev/null || true
else
    show_file /proc/meminfo
fi
show_file /proc/swaps

printf '\n--- cpufreq policies ---\n'
for _pol in /sys/devices/system/cpu/cpufreq/policy*; do
    [ -d "$_pol" ] || continue
    printf '\n[%s]\n' "$_pol"
    for _attr in affected_cpus related_cpus scaling_driver scaling_governor scaling_available_governors cpuinfo_min_freq cpuinfo_max_freq scaling_min_freq scaling_max_freq scaling_cur_freq scaling_available_frequencies; do
        if [ -r "$_pol/$_attr" ]; then
            printf '  %s: ' "$_attr"
            cat "$_pol/$_attr"
        fi
    done
done

printf '\n--- devfreq ---\n'
for _df in /sys/class/devfreq/*; do
    [ -d "$_df" ] || continue
    printf '\n[%s]\n' "$_df"
    for _attr in governor available_governors min_freq max_freq cur_freq available_frequencies; do
        if [ -r "$_df/$_attr" ]; then
            printf '  %s: ' "$_attr"
            cat "$_df/$_attr"
        fi
    done
done

# ------------------------------------------------------------------------------
# 3. Armazenamento e partições
# ------------------------------------------------------------------------------
section "3. Armazenamento e partições"
if has_cmd lsblk; then
    printf '\n--- lsblk ---\n'
    lsblk -o NAME,SIZE,TYPE,FSTYPE,LABEL,MOUNTPOINT 2>/dev/null || lsblk 2>/dev/null || true
fi
show_file /proc/partitions

printf '\n--- df -h ---\n'
if has_cmd df; then
    df -h 2>/dev/null || df 2>/dev/null || true
fi

printf '\n--- mount ---\n'
if has_cmd mount; then
    mount 2>/dev/null || show_file /proc/mounts
else
    show_file /proc/mounts
fi

printf '\n--- /flash ---\n'
if [ -d /flash ]; then
    ls -la /flash 2>/dev/null || true
else
    printf '[/flash ausente]\n'
fi

printf '\n--- /sys/block/mmcblk* (detalhes) ---\n'
for _blk in /sys/block/mmcblk*; do
    [ -d "$_blk" ] || continue
    printf '\n[%s]\n' "$_blk"
    if [ -r "$_blk/size" ]; then
        _sectors="$(cat "$_blk/size")"
        printf '  size (setores de 512 B): %s\n' "$_sectors"
    fi
    for _attr in ro removable device/type device/name device/manfid device/oemid device/date device/cid; do
        if [ -r "$_blk/$_attr" ]; then
            printf '  %s: ' "$_attr"
            cat "$_blk/$_attr"
        fi
    done
done

printf '\n--- /proc/mtd (esperado vazio se não houver SPI flash) ---\n'
if [ -r /proc/mtd ]; then
    cat /proc/mtd
else
    printf '[/proc/mtd ausente]\n'
fi

# ------------------------------------------------------------------------------
# 4. Vídeo, DRM, backlight e GPU
# ------------------------------------------------------------------------------
section "4. Vídeo, DRM, backlight e GPU"
printf '\n--- /sys/class/drm/*/status e modes ---\n'
for _drm in /sys/class/drm/card*-*; do
    [ -d "$_drm" ] || continue
    printf '\n[%s]\n' "$_drm"
    for _attr in status enabled dpms modes; do
        if [ -r "$_drm/$_attr" ]; then
            printf '  %s:\n' "$_attr"
            sed 's/^/    /' "$_drm/$_attr"
        fi
    done
done

printf '\n--- /sys/class/backlight/* ---\n'
for _bl in /sys/class/backlight/*; do
    [ -d "$_bl" ] || continue
    printf '\n[%s]\n' "$_bl"
    for _attr in brightness actual_brightness max_brightness bl_power type; do
        if [ -r "$_bl/$_attr" ]; then
            printf '  %s: ' "$_attr"
            cat "$_bl/$_attr"
        fi
    done
done

printf '\n--- Bibliotecas Mali (/usr/lib/libmali* e /usr/lib/mali) ---\n'
ls -la /usr/lib/libmali* /usr/lib/mali 2>/dev/null || printf '[nenhum arquivo libmali encontrado nos caminhos padrão]\n'
if [ -d /usr/lib32 ]; then
    printf '\n--- Bibliotecas Mali 32-bit (/usr/lib32/libmali*) ---\n'
    ls -la /usr/lib32/libmali* 2>/dev/null || printf '[nenhum libmali em /usr/lib32]\n'
fi

# ------------------------------------------------------------------------------
# 5. Áudio / DAC
# ------------------------------------------------------------------------------
section "5. Áudio / DAC"
show_file /proc/asound/cards

printf '\n--- aplay -l ---\n'
if has_cmd aplay; then
    aplay -l 2>/dev/null || printf '[aplay -l falhou]\n'
else
    printf '[aplay indisponível]\n'
fi

printf '\n--- amixer scontrols ---\n'
if has_cmd amixer; then
    amixer scontrols 2>/dev/null || printf '[amixer scontrols falhou]\n'
else
    printf '[amixer indisponível]\n'
fi

# ------------------------------------------------------------------------------
# 6. Controles e entradas
# ------------------------------------------------------------------------------
section "6. Controles e entradas"
show_file /proc/bus/input/devices

printf '\n--- /sys/class/leds ---\n'
if [ -d /sys/class/leds ]; then
    ls -la /sys/class/leds 2>/dev/null || true
else
    printf '[/sys/class/leds ausente]\n'
fi

# ------------------------------------------------------------------------------
# 7. Energia, bateria, carregador, suspensão e RTC
# ------------------------------------------------------------------------------
section "7. Energia, bateria, carregador, suspensão e RTC"
printf '\n--- /sys/class/power_supply/*/uevent ---\n'
for _ps in /sys/class/power_supply/*; do
    [ -d "$_ps" ] || continue
    show_file "$_ps/uevent"
done

show_file /sys/power/state
show_file /sys/power/mem_sleep

printf '\n--- /sys/class/rtc/* ---\n'
for _rtc in /sys/class/rtc/*; do
    [ -d "$_rtc" ] || continue
    printf '\n[%s]\n' "$_rtc"
    for _attr in name date time since_epoch wakealarm; do
        if [ -r "$_rtc/$_attr" ]; then
            printf '  %s: ' "$_attr"
            cat "$_rtc/$_attr"
        fi
    done
done

printf '\n--- Zonas térmicas (/sys/class/thermal/thermal_zone*) ---\n'
for _tz in /sys/class/thermal/thermal_zone*; do
    [ -d "$_tz" ] || continue
    _tz_type="[?]"
    _tz_temp="[?]"
    [ -r "$_tz/type" ] && _tz_type="$(cat "$_tz/type")"
    [ -r "$_tz/temp" ] && _tz_temp="$(cat "$_tz/temp")"
    printf '  %s: type=%s temp=%s\n' "$_tz" "$_tz_type" "$_tz_temp"
done

# ------------------------------------------------------------------------------
# 8. Rede, wireless e módulos do kernel
# ------------------------------------------------------------------------------
section "8. Rede, wireless e módulos do kernel"
printf '\n--- lsmod ---\n'
if has_cmd lsmod; then
    lsmod 2>/dev/null || show_file /proc/modules
else
    show_file /proc/modules
fi

printf '\n--- Interfaces de rede ---\n'
if has_cmd ip; then
    ip link 2>/dev/null || ip addr 2>/dev/null || true
elif has_cmd ifconfig; then
    ifconfig -a 2>/dev/null || true
else
    printf '[ip/ifconfig indisponíveis]\n'
fi

printf '\n--- Firmwares Wi-Fi/BT (Broadcom / AP*) ---\n'
_fw_found=0
for _fwdir in /usr/lib/firmware /lib/firmware; do
    [ -d "$_fwdir" ] || continue
    _fw_hits="$(find "$_fwdir" -maxdepth 3 \( -iname '*bcm*' -o -iname '*brcm*' -o -iname '*ap6*' -o -iname '*nvram*' \) 2>/dev/null | sort)"
    if [ -n "$_fw_hits" ]; then
        _fw_found=1
        printf '\n[%s]\n%s\n' "$_fwdir" "$_fw_hits"
    fi
done
if [ "$_fw_found" -eq 0 ]; then
    printf '[nenhum firmware Broadcom/AP* encontrado em /usr/lib/firmware ou /lib/firmware]\n'
fi

# ------------------------------------------------------------------------------
# 9. Serviços e overrides
# ------------------------------------------------------------------------------
section "9. Serviços e overrides"
printf '\n--- /storage/.config/system.d ---\n'
if [ -d /storage/.config/system.d ]; then
    ls -la /storage/.config/system.d 2>/dev/null || true
else
    printf '[/storage/.config/system.d ausente]\n'
fi

printf '\n--- Serviços ativos (systemctl) ---\n'
if has_cmd systemctl; then
    systemctl list-units --type=service --state=running --no-pager 2>/dev/null || printf '[systemctl falhou]\n'
else
    printf '[systemctl indisponível]\n'
fi

printf '\n=== Fim do reconhecimento UltraOS ===\n'
