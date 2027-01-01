> **Branch `wwe2k23`: WWE 2K23 for Android, in development, made by Shadow Xavier.**
> The game does not run yet. This branch changes the project described below (since December 2026): new
> app name, icon and launcher, a loader that accepts games other than God of War III, and more PS4
> system functions (`src/runtime_common.c`). It contains no game files: you need a dump of your own copy.
> Free, never for sale. Licenses and credits below still apply.

# God of War III — Daedalus Fork · Bionic

**Versão: 3.0.0 - Bionic**

[Código-fonte da versão 3.0.0](https://github.com/erickmendes22/gow3_android_daedalus_fork/tree/ab63209f53442e7e7f025fd09d06198e0c46e102)

**Português (Brasil)** | [English](README.en.md)

Fork mantido por **erickmendes22 — [Daedalus Emulator](https://www.youtube.com/@daedalusemulator)**, baseado no [projeto Android de zFitness](https://github.com/zFitness/gow3_android) e no trabalho dos colaboradores dos projetos de origem.

## Runtime nativo Android/Bionic

Esta versão utiliza **Bionic, a biblioteca de sistema nativa do Android**, com apresentação gráfica por **AHardwareBuffer** e integração Vulkan para drivers do sistema ou personalizados.

O código original do jogo é **compilado localmente de x86-64 para ARM64 nativo (AOT)**, substituindo o FEX nesta versão. A tela inicial exibe o progresso da compilação e só inicia o jogo após validar o código compilado. O cache compatível é reaproveitado sempre que possível. O renderizador baseado no shadPS4 traduz os gráficos para Vulkan.

Um único APK inclui caminhos de renderização independentes para Snapdragon/Adreno e Mali/PanVK compatíveis, selecionados automaticamente conforme o dispositivo.

O projeto é dedicado a **God of War III Remastered**.

## Principais recursos

- **Seleção de drivers:** Vulkan do sistema, Turnip integrado, alternativas PanVK compatíveis ou drivers personalizados.
- **Resoluções de renderização selecionáveis**, incluindo 720p, 900p e 1080p.
- **Otimizações de CPU e GPU**, incluindo uniform buffers (UBO), execução de shaders, gerenciamento de descritores, alocação de memória e sincronização gráfica.
- **Correções de coerência do cache de texturas** no renderizador.
- **Patches gráficos opcionais**, com validação de executáveis regionais e opções adicionais de MSAA 1x e Texture LOD em dispositivos Adreno compatíveis.
- **Instalação direta de PKG**, incluindo atualizações para o jogo selecionado.
- **Seleção unificada de FPS:** 30, 60, 120 ou 240 FPS, com apresentação de quadros projetada para desvincular a renderização da frequência da tela.
- **HUD de desempenho configurável:** FPS, GPU e CPU, posição e tamanho.
- **Controles Ações e Clássico alternáveis**, com layouts editáveis independentes.
- **Interface redesenhada em inglês e português brasileiro**, incluindo as configurações durante o jogo, com detecção do idioma do sistema e inglês como alternativa.
- **Seleção de português no jogo** conforme a edição e os idiomas disponíveis nos arquivos instalados.
- **Gerenciamento de saves e exportação de logs.**

A taxa de quadros real depende do hardware, dos drivers e das configurações do jogo; o FPS selecionado é uma meta, não um resultado garantido.

## Requisitos

- **Android 11 ou superior.**
- Dispositivo **ARM64 — arm64-v8a** com CPU que atenda aos requisitos ARMv8.2 do runtime, sem necessidade de root.
- GPU e driver compatíveis com os recursos Vulkan exigidos pelo runtime. O caminho dedicado Mali/PanVK exige GPU Mali CSF compatível e Android 15 ou superior.
- Sua própria cópia de **God of War III Remastered**.

Os patches dependem da edição e da versão do executável. A identificação e a validação dos patches regionais são realizadas com base no jogo instalado; patches incompatíveis não são aplicados indiscriminadamente.

## Instalação

1. Baixe e instale o APK em [Releases](https://github.com/erickmendes22/gow3_android_daedalus_fork/releases).
2. Conceda a permissão de acesso aos arquivos solicitada na primeira abertura.
3. Selecione uma pasta com o jogo já extraído ou utilize **Instalar PKG**.
4. Configure a resolução, os patches e o driver desejados.
5. Inicie o jogo. Na primeira execução ou após alterações que afetem o executável, aguarde a compilação e a validação automática do código ARM64.

O desempenho varia conforme o aparelho, o driver, a resolução e os efeitos selecionados.

## Créditos

- **erickmendes22 / Daedalus Emulator** — manutenção desta fork e adaptações para Android.
- **[zFitness/gow3_android](https://github.com/zFitness/gow3_android)** — projeto Android usado como base.
- **[ducvd89/Bloodborne-Android](https://github.com/ducvd89/Bloodborne-Android)** — infraestrutura Android/Bionic adaptada para o carregamento de drivers Vulkan, apresentação por AHardwareBuffer, preparação nativa e compilação de dependências.
- **[FelipePrado0/gow3_pc](https://github.com/FelipePrado0/gow3_pc)** e **[R-V-L/gow3_pc](https://github.com/R-V-L/gow3_pc)** — projetos de origem e melhorias do port.
- **[deadinside28/bloodborne_pc](https://github.com/deadinside28/bloodborne_pc)** — projeto que fundamentou a cadeia de ports.
- **[cuesta4/shadPS4](https://github.com/cuesta4/shadPS4)** e **[equipe do shadPS4](https://github.com/shadps4-emu/shadPS4)** — renderizador e correções gráficas.
- **[FEX-Emu](https://github.com/FEX-Emu/FEX)** — tradução dinâmica de x86-64 para ARM64 utilizada nas versões anteriores; crédito histórico preservado.
- **[fexdroid](https://github.com/cobrabm12/fexdroid)** — infraestrutura Android utilizada pelo projeto de origem.
- **kvicken, cuesta4 e illusion0001** — patches e trabalhos que deram origem às adaptações de resolução, texturas, vídeos e taxa de quadros.
- **[Alpish08/gow3_android_daedalus_fork](https://github.com/Alpish08/gow3_android_daedalus_fork)** — implementação de referência para uniform buffers (UBO) de leitura dos shaders, adaptada a partir do [commit 8290c9f](https://github.com/Alpish08/gow3_android_daedalus_fork/commit/8290c9faa91e6997439fa6e5592e87570cd0bce6).
- **[contatg/PistonPort-Android](https://github.com/contatg/PistonPort-Android)** — port de referência para melhorias de desempenho na Mali, especialmente indexação de shaders sob demanda e carregamento tardio de metadados de shaders compatíveis.
- **[JICA98/Bachata-S4](https://github.com/JICA98/Bachata-S4)** e **[zenithblue-oss/shadps4-arm64](https://github.com/zenithblue-oss/shadps4-arm64)** — referências de compatibilidade Mali/PanVK, incluindo alternativas de descriptor sets, operações de imagem e gerenciamento de recursos dos shaders.
- **[ducvd89/Bloodborne-android-rebuild-tool](https://github.com/ducvd89/Bloodborne-android-rebuild-tool)** — recompilador ARM64 AOT original; o compilador local e o backend nativo desta versão aproveitam as adaptações utilizadas no [The Last of Us Remastered Android](https://github.com/erickmendes22/tlou-remastered-android).
- **[JICA98/panvk-kbase-android](https://github.com/JICA98/panvk-kbase-android)**, **[MineGraph-bilibili/panvk-Android](https://github.com/MineGraph-bilibili/panvk-Android)** e **[JimVulkan/mali-panvk](https://github.com/JimVulkan/mali-panvk)** — desenvolvimento dos drivers PanVK e alternativas integradas.
- **[ibuhs/WWE2K17iOS](https://github.com/ibuhs/WWE2K17iOS)** — ideias das correções de calor do WWE 2K23 (a espera pela placa gráfica dorme depois de 1 ms, threads ociosas dormem em vez de girar, o jogo descansa em segundo plano), reescritas aqui.
- **StevenMXZ, WinNative-Emu e colaboradores do Mesa/Turnip** — drivers integrados e respectivas correções.

Mais atribuições estão nos [avisos do runtime Bionic](tools/android/bionic/NOTICE.txt) e nas licenças dos componentes utilizados.

## Suporte

**YouTube:** [@daedalusemulator](https://www.youtube.com/@daedalusemulator)  
**Problemas e sugestões:** [GitHub Issues](https://github.com/erickmendes22/gow3_android_daedalus_fork/issues)

Ao relatar um problema, informe o aparelho, o driver, a versão do jogo e anexe os logs exportados pelo aplicativo.

## Licença

**GNU GPL v2 ou posterior.** Consulte [LICENSE](LICENSE). Os componentes de terceiros mantêm suas respectivas licenças.

Nenhum arquivo do jogo é distribuído. Este projeto não é afiliado à Sony Interactive Entertainment ou ao Santa Monica Studio.
