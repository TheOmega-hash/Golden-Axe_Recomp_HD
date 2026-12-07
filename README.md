# Golden Axe Recomp HD

Port nativo em C baseado na análise e descompilação de Golden Axe para Mega Drive, com suporte a Windows e Android. O renderizador também aceita pacotes HD opcionais instalados localmente.

**Este repositório não inclui ROM, arquivos do jogo, texturas HD, imagens extraídas, APKs ou executáveis.** Cada pessoa deve fornecer sua própria ROM. O projeto não é afiliado à Sega.

## ROM

A versão testada é uma ROM Mega Drive de **524.288 bytes**, em formato BIN sem cabeçalho adicional. A versão usada no desenvolvimento tem SHA-256 `f141e79401280c89eb2ce49f9130d15250c68ae590ff6d5546fc19b493d07905`. Outras revisões não foram verificadas. Arquivos `.smd` com cabeçalho ou entrelaçados devem ser convertidos pelo próprio usuário antes de usar.

- **Android:** ao abrir o aplicativo, escolha sua ROM pelo seletor de arquivos. Ela é copiada para a pasta privada do aplicativo. Nas próximas aberturas, é possível jogar ou escolher outra ROM. Desinstalar o aplicativo remove essa cópia.
- **Windows:** coloque sua ROM em `rom/Golden_Axe.bin`, passe `--rom "caminho/para/sua-rom.bin"`, ou escolha o arquivo na janela que abre se a ROM padrão não existir. Execute o programa a partir da raiz do projeto.

Os arquivos são usados localmente e não são enviados a nenhum servidor pelo aplicativo.

## Compilar no Windows

Instale MinGW-w64 para i686 e o SDL2-devel 2.32.0 para MinGW. Em um shell Bash:

```bash
export SDL2_ROOT="C:/caminho/SDL2-2.32.0/i686-w64-mingw32"
bash build.sh
./build/goldenaxe.exe --rom "C:/caminho/Golden_Axe.bin"
```

Sem `--rom`, o aplicativo procura `rom/Golden_Axe.bin` e oferece o seletor se o arquivo não existir. O build copia a DLL do SDL2 para `build/`. O jogo opera sem o pacote HD; os pacotes de arte usados durante o desenvolvimento não são distribuídos aqui.

## Compilar no Android

Necessário: Android SDK 34, NDK 25.1.8937393, CMake 3.22.1, Ninja, JDK 17 e o código-fonte do SDL2 2.28.5. O wrapper Gradle baixa o Gradle 8.1.1 quando necessário.

```bash
export ANDROID_SDK_ROOT="C:/caminho/Android/Sdk"
export SDL2_SRC="C:/caminho/SDL2-2.28.5"
bash android/build_apk.sh
```

O APK de depuração fica em `android/goldenaxe/app/build/outputs/apk/debug/app-debug.apk`. Ele não contém ROM nem pacote HD. O build usa no máximo 16 tarefas paralelas. No Linux/macOS, ajuste os caminhos conforme o ambiente e disponibilize o Android SDK correspondente.

## Controles

No Android: direcional, **ATAQUE**, **PULO**, **MAGIA**, **START** e opção HD na tela. O símbolo de magia muda com o personagem. No PC: setas/WASD, Z/J para atacar, X/K para pular, C/L para magia, Enter para Start; F6 alterna HD e F11 alterna tela cheia.

## Estado

Projeto em desenvolvimento. Algumas correções foram exercitadas com testes controlados, mas ainda precisam de confirmação em partidas completas e em aparelhos Android. Veja também o código-fonte para as funcionalidades de diagnóstico.

O código Java do SDL2 incluído em `android/goldenaxe/app/src/main/java/org/libsdl/app`, exceto `RomSelectActivity.java`, segue a licença em `SDL2-LICENSE.txt`. As dependências externas mantêm suas próprias licenças. Nenhuma licença geral para o código do projeto foi definida neste repositório.

## Downloads opcionais

O Android oferece a opção **Baixar ou atualizar texturas HD** na tela inicial. No Windows, o gerenciador aparece ao iniciar `goldenaxe.exe` sem argumentos; mantenha `downloads.ps1` junto ao executável. O pacote é baixado separadamente, validado por SHA-256 e instalado em `data/`.

O endereço do manifesto é `https://raw.githubusercontent.com/TheOmega-hash/Golden-Axe-HD-Assets/main/manifest.json`. Enquanto o repositório estiver privado, o download sem autenticação não estará disponível. A opção **Novas versões** oferece o download do APK ou do ZIP Windows da release mais recente; a instalação é manual. A ROM deve ser escolhida pelo usuário e não faz parte dos pacotes.

O menu de abertura oferece português, inglês, espanhol e francês. **Jogo normal** abre a sequência original; **Iniciar com seleção** usa o herói e a fase escolhidos. O idioma é guardado em `goldenaxe.cfg`. Sem o pacote HD, ele usa uma apresentação simples com fonte embutida.

No PC, o menu oferece resolução interna HD 4× ou 6×; 6× exige mais processamento. A arte continua a do pacote HD instalado.

O gerenciador de downloads no Windows oferece os cenários 6× opcionais para PC. Se instalados, o jogo os usa ao selecionar resolução HD 6×; os demais modos usam o pacote normal.
