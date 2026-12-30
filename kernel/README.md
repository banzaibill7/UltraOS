# kernel/

Documentação, Device Trees e patches relacionados ao kernel Linux para o **GKD 350H Ultra (RK3576S)**:

- `dts/`: fontes/overlays de Device Tree (`.dts` / `.dtsi`). Não versione `.dtb` compilados nem DTBs extraídos do firmware stock.
- `patches/`: patches de kernel aplicados durante o build (relevante principalmente caso o projeto avance para a Abordagem B / Linux mainline).

Na **Abordagem A** (recomendada inicialmente), o UltraOS reutiliza o kernel BSP stock `6.1.118` e os DTBs da placa fornecidos pela própria unidade, sem incluí-los neste repositório.
