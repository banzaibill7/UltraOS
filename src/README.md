# src/

Código-fonte próprio do **UltraOS**:

- `ui/`: shell/interface gráfica nativa projetada para **1600×1440 (10:9)** e navegação 100% por botões físicos (sem touchscreen).
- `daemons/`: serviços de plano de fundo em nível de sistema (energia/suspensão com *cooldown* do falso `KEY_POWER`, restauração do volume do DAC ES9018K2M após *wake*, brilho, bateria, botões globais e térmica).
- `libs/`: bibliotecas internas compartilhadas (abstração de entrada `evdev`, vídeo KMSDRM/RGA, áudio ALSA, configuração).
