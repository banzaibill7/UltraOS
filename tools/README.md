# tools/

Scripts e utilitários auxiliares para diagnóstico, build e recuperação do **GKD 350H Ultra**:

- [`recon/device-recon.sh`](recon/device-recon.sh): coleta **somente-leitura** de informações de hardware e software rodando via SSH no sistema stock (POSIX `sh`, compatível com BusyBox `ash`).
- `build/`: scripts de automação do ambiente Docker/Buildroot e empacotamento de imagens (Fase 2+).
- `recovery/`: utilitários de backup/restauração do eMMC, geração de cartão de resgate e preparo local do loader USB Maskrom RK3576 (sem versionar binários proprietários).
