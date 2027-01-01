# Especificação de Produto — UltraOS v1.0

**Versão atual:** `0.5.1` *(escopo alvo: v1.0)*

Documento oficial com as definições de escopo, experiência do usuário (UI/UX), identidade visual e design sonoro da primeira versão do **UltraOS**, focado exclusivamente no **Game Kiddy GKD 350H Ultra (Rockchip RK3576S)**.

---

## 1. Visão e Diferenciais

O **UltraOS** nasce para preencher uma lacuna no **GKD 350H Ultra**: oferecer um sistema operacional **rápido, leve, bonito e funcional**, que não exija cartões **microSD Express** (como ocorre com o GammaOS) e funcione **100% a partir de um microSD comum**, **preservando integralmente o eMMC original** de fábrica.

| Pilar | Definição v1.0 |
|---|---|
| **Dispositivo alvo** | Exclusivamente GKD 350H Ultra (3.5", `1600×1440` / 10:9, sem touchscreen, 2 GB RAM, DAC ESS ES9018K2M) |
| **Instalação / Boot** | **Modo 1 — 100% microSD**, zero escritas no eMMC original |
| **Desempenho** | Boot enxuto, baixo uso de RAM, interface a **60 fps** leves e sem overhead de Wayland/systemd |
| **Experiência** | Interface **XMB Tactile Anodized Hi-Fi**, **2 ondas assíncronas estilo PSP coloridas e limpas**, **SFX estilo PS5**, navegação 100% por botões |

---

## 2. Matriz de Funcionalidades (v1.0)

### 2.1 Emulação e Plataformas (até Saturn, Dreamcast e N64)

| Geração / Categoria | Sistemas incluídos na v1.0 |
|---|---|
| **Portáteis clássicos** | Game Boy (`GB`), Game Boy Color (`GBC`), Game Boy Advance (`GBA`), Nintendo DS (`NDS`), PSP |
| **Consoles 8/16-bit** | NES, SNES, Master System, Mega Drive, Sega CD, 32X, Game Gear, PC Engine |
| **Arcade & Fantasia** | Neo Geo, Arcade (`FBNeo`), **PICO-8** (integrado em `Jogos` para manter o menu horizontal mais limpo) |
| **32/64-bit / 128-bit inicial** | PlayStation (`PS1`), Nintendo 64 (`N64`), Dreamcast, Sega Saturn |

> **Fora do escopo v1.0 (Update Extra futuro):** **PlayStation 2 (`PS2`), GameCube e Nintendo Wii** **não** serão incluídos na v1.0. Esses sistemas ficam planejados para um *update extra* pós-v1.0, após a base estar madura, rápida e estável.

### 2.2 Demais Pilares v1.0

| Módulo | Requisitos |
|---|---|
| **PICO-8 (em `Jogos`)** | Integrado como plataforma dentro da categoria `Jogos` (mantendo 5 categorias XMB limpas), com suporte a cartuchos locais (`.p8` / `.p8.png`) e **Splore** (usando os arquivos oficiais fornecidos pelo próprio usuário). |
| **Música (Hi-Fi DAP)** | Player de interface limpa projetado para o DAC **ESS ES9018K2M** (`card 0: rockchipes9018`), suportando FLAC, WAV, ALAC, OGG, MP3 e **DSD** (quando disponível no driver), saída **ALSA direta / *bit-perfect***, reprodução *gapless* e restauração de volume pós-*deep sleep*. |
| **RetroAchievements** | Integração nativa para login, visualização de progresso por jogo/sistema, conquistas recentes, notificações discretas no shell e suporte aos modos *Softcore* e *Hardcore*. |
| **Ports** | Suporte a **PortMaster** e ports Linux nativos, prevendo userland `aarch64` (`glibc ≥ 2.40`) e camada opcional `armhf` 32-bit em `/usr/lib32`. |

---

## 3. Especificação de Interface (UI/UX)

### 3.1 Estrutura XMB adaptada para `1600×1440` (10:9)

Toda a navegação é pensada para **botões físicos** (D-pad, ABXY, L1/R1, Home/Menu, Select/Start), sem depender de touchscreen:

- **Barra superior de telemetria:** placa metálica `ULTRAOS`, barra espectral LED de 8 segmentos, visor OLED térmico em verde-menta (`34.2°C`), barras Wi-Fi luminosas, bateria (`%` + ícone segmentado), volume e relógio.
- **Eixo horizontal (5 categorias XMB limpas):** `Jogos` *(inclui `PICO-8` nas plataformas)* · `Ports` · `Música` · `Conquistas` · `Sistema`.
- **Eixo vertical (Itens):** lista limpa abaixo da categoria ativa (plataformas/jogos incluindo `PICO-8`, ports, faixas/álbuns, conquistas ou opções de sistema).
- **Painel contextual à direita:** instrumento Hi-Fi com capa/arte do item focado em moldura chanfrada, metadados técnicos OLED (sistema, resolução, fps ou formato de áudio) e barra segmentada LED de **RetroAchievements**.
- **Barra inferior de atalhos:** legenda compacta e tátil (`[A] ABRIR/JOGAR`, `[B] VOLTAR`, `[X] FAVORITO/OPÇÕES`, `[L/R] CATEGORIA`, `[HOME] MENU RÁPIDO`).

### 3.2 Fundo Animado — 2 Ondas Assíncronas Estilo PSP (coloridas e limpas)

- Duas ondas translúcidas sedosas e independentes (fases, frequências, amplitudes e velocidades distintas) atravessando a tela em **60 fps**, seguindo o visual limpo e colorido da versão **Tactile Anodized**:
  - **Onda 1:** fita translúcida em **ciano/água (`#4adede`)**.
  - **Onda 2:** fita translúcida em degradê quente **âmbar (`#ff9f43`) → violeta (`#9b6bff`)**.
- **Requisito de leveza:** implementação via shader **OpenGL ES 2.0** simples sobre SDL2/KMSDRM (sem grade de fundo ou poluição visual; mínimo consumo de CPU, GPU e bateria), permitindo ajuste de intensidade (`Suave` / `Médio` / `Intenso`) ou desativação nas configurações de sistema.

### 3.3 Direção Visual Oficial Aprovada — Tactile Anodized Hi-Fi

Decisão fechada em `a0.1` com base no conceito **`ultraos_xmb_tactile`** (descartando a variação cyber-neon com grade do protótipo inicial):

- **Superfície e paleta:** fundo fosco em alumínio/grafite anodizado escuro (`#14171c` → `#0d0f13`) com microtextura discreta e chanfros suaves, harmonizando com a carcaça metálica CNC do GKD 350H Ultra.
- **Cabeçalho superior segmentado (deck Hi-Fi):** placa metálica `ULTRAOS`, barra espectral LED de 8 segmentos, visor OLED térmico em verde-menta (`34.2°C`), barras Wi-Fi luminosas, bateria e relógio.
- **Eixo horizontal XMB:** ícones metálicos volumétricos limpos com **dial circular escovado** e halo luminoso ciano-âmbar na categoria ativa.
- **Lista vertical:** limpa e legível, com destaque tátil rebaixado no item selecionado (filete lateral ciano-âmbar + ícone metálico do console).
- **Painel direito:** estilo instrumento Hi-Fi com moldura chanfrada, metadados em visor OLED e barra segmentada LED de **RetroAchievements**.
- **Ondas de fundo:** 2 ondas assíncronas estilo PSP coloridas, translúcidas e limpas (`#4adede` + `#ff9f43`→`#9b6bff`).

### 3.4 Player de Música Hi-Fi Dedicado

Tela limpa seguindo a mesma estética **Tactile Anodized Hi-Fi** (`ES9018K2M`), focada em audição sem distrações:
- Mesmo fundo anodizado escuro com as **2 ondas PSP assíncronas** (ciano + âmbar/violeta) em modo sutil.
- Capa do álbum em moldura chanfrada + título, artista, álbum e visores/badges técnicos OLED (`FLAC 24-BIT / 192 KHZ`, `DSD`, `ES9018K2M`, `BIT-PERFECT`, `GAPLESS`).
- **Osciloscópio de onda senoidal limpa** no centro/base.
- Barra de progresso segmentada/fina e 3 controles táteis quadrados (`|<`, `||`, `>|`), com atalhos diretos (`[A] Pausar`, `[←/→] Faixa`, `[L1/R1] Seek`, `[X] Filtro DAC`, `[B] Biblioteca`).

---

## 4. Design Sonoro (SFX estilo PS5)

Os efeitos sonoros da interface seguem uma assinatura moderna, limpa, suave e espacial — inspirada no **PlayStation 5** (*"zhoom"*, *"whoom"*, cliques cristalinos abafados), sem agudos estridentes ou ruídos de "arcade barato".

| Evento | Caráter sonoro | Função |
|---|---|---|
| **Mover categoria (XMB horizontal)** | *Whoom* suave e espacial | Varredura macia de frequência com leve sub-grave para dar sensação de peso e deslocamento. |
| **Mover item (XMB vertical)** | *Tik-bloom* cristalino | Clique curto e aveludado, levemente arredondado, confortável em rolagens rápidas. |
| **Confirmar (`A`)** | *Zhoom* harmônico | Acorde sutil ascendente com brilho espacial curto (sensação de transição fluida). |
| **Voltar (`B`)** | *Woosh* descendente suave | Fechamento leve filtrado em passa-baixa. |
| **Menu rápido (`Home`)** | *Pulse* etéreo | Som discreto sinalizando pausa/overlay. |
| **Conquista / Notificação** | *Chime* futurista limpo | Pequena cadência cristalina sem interromper bruscamente o áudio do jogo. |

### Requisitos técnicos de áudio para SFX
- Samples curtos pré-renderizados (ou síntese muito leve em memória) com **baixa latência** e volume independente (incluindo opção **Mudo**).
- **Liberação limpa do dispositivo ALSA** ao lançar emuladores ou o Player Hi-Fi em modo *bit-perfect*, evitando conflito de sample rate ou bloqueio do DAC `ES9018K2M`.
