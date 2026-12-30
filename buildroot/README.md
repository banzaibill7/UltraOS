# buildroot/

Árvore externa (`br2-external`) do Buildroot para o **UltraOS**, identificada como `ULTRAOS`.

- [`external.desc`](external.desc): metadados exigidos pelo Buildroot (`name: ULTRAOS`).
- [`Config.in`](Config.in): menu de seleção de pacotes customizados do UltraOS.
- [`external.mk`](external.mk): inclui automaticamente os Makefiles de `package/*/*.mk`.
- `configs/`: arquivos `*_defconfig` fixados (previsto na Fase 2, ex.: `ultraos_gkd350h_ultra_defconfig`).
- `package/`: receitas de pacotes específicos do UltraOS (SDL2 com rotação RGA, `librga`, daemons, UI, etc.).

Uso futuro (com o repositório do Buildroot clonado externamente):

```sh
make -C /caminho/para/buildroot BR2_EXTERNAL=/caminho/para/UltraOS/buildroot ultraos_gkd350h_ultra_defconfig
```
