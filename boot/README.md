# boot/

Arquivos responsáveis pela etapa de inicialização carregada pelo U-Boot do **GKD 350H Ultra**:

- [`boot.cmd`](boot.cmd): **template inicial** do script de boot U-Boot (a compilar em `boot.scr` com `mkimage -C none -A arm64 -T script -d boot/boot.cmd out/boot.scr`). Ainda não deve ser gravado no eMMC sem concluir a Fase 0 e validar primeiro no microSD.
- `initrd/`: estrutura do `initramfs` próprio do UltraOS (`initrd.uimg`), responsável por identificar a mídia de boot (microSD no Modo 1 ou eMMC no Modo 2), montar o `rootfs.squashfs` somente-leitura, preparar `tmpfs`/`/data`, aplicar contador de tentativas e realizar *fallback* seguro para o sistema stock em caso de falha.
