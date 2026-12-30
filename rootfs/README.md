# rootfs/

Overlay aplicado sobre o sistema de arquivos raiz gerado pelo Buildroot (`rootfs.squashfs`):

- `overlay/etc/`: arquivos de configuração do sistema (`inittab`, `fstab`, `profile`, `os-release`, regras de rede, hooks de *suspend/resume* do DAC ES9018K2M, etc.).
- `overlay/usr/`: scripts de inicialização, utilitários de sistema, serviço de sessão gráfica e recursos compartilhados.

O rootfs final é empacotado em **SquashFS somente-leitura**, mantendo `/tmp`, `/run` e logs em `tmpfs` para reduzir desgaste do eMMC soldado.
