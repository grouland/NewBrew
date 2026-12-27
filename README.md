<p align="center">
  <img src=".github/readme/banner.png" alt="NewBrew, baseado no PortNX" width="100%">
</p>

<p align="center">
  <b>Sua loja de homebrew no Switch.</b><br>
  Navegue, busque, baixe e instale direto do console.
</p>

<p align="center">
  <img src=".github/readme/navegacao.gif" alt="Navegação pelo NewBrew: Descobrir, Jogos com filtros, um download em andamento, busca em Homebrews e Instalados" width="100%">
</p>

<p align="center">
  <img src=".github/readme/descobrir.jpg" alt="Descobrir: item em destaque e lançamentos mais recentes" width="32.9%">
  <img src=".github/readme/meus-jogos.jpg" alt="Instalados: os jogos do console e os homebrews do cartão" width="32.9%">
  <img src=".github/readme/downloads.jpg" alt="Downloads: progresso, velocidade, fila e espaço livre" width="32.9%">
</p>

<p align="center"><sub>Títulos e capas fictícios, de um catálogo de teste.</sub></p>

<p align="center">
  <a href="#instalação">Instalação</a> ·
  <a href="#controles">Controles</a> ·
  <a href="#cadastrar-uma-loja">Cadastrar uma loja</a> ·
  <a href="#mais-informações">Mais informações</a> ·
  <a href="#apoie-o-projeto">Apoie / Support</a>
</p>

## O que ele faz

- **Homebrews prontos para baixar:** a [Homebrew App Store](https://hb-app.store/switch), de programas gratuitos da comunidade, já vem ativada
- **Suas lojas:** cadastre lojas no formato do Tinfoil ou catálogos em JSON nas abas Jogos, Portados e Homebrews
- **Instala sozinho** NSP, NSZ, XCI, XCZ e NRO, também de dentro de `.zip`, `.rar` e `.7z`
- **Downloads** com fila, progresso e retomada, mesmo depois de fechar o app
- **Atualizações à vista:** ao abrir, veja quais jogos, ports e homebrews têm versão nova nas suas lojas e atualize todos de uma vez
- **Instalados:** veja, inicie ou desinstale jogos, ports e homebrews, e crie atalhos de homebrews na tela inicial
- **Atualiza a si mesmo** pelo GitHub; a atualização automática é opcional
- **Controle e toque**, em português, inglês e espanhol

## Instalação

### O que você precisa

- Um Nintendo Switch com **Atmosphère** e o **hbmenu**, o menu de homebrews que vem com ele
- Internet no console
- Um jeito de copiar arquivos para o cartão SD: um leitor no computador ou o cabo USB

### Passo a passo

**1. Baixe o app.** Abra a [última versão](https://github.com/grouland/NewBrew/releases/latest) e, em
**Assets**, baixe o arquivo `NewBrew.zip`. Os arquivos *Source code* não servem para instalar.

**2. Copie para o cartão SD.** Desligue o console, ponha o cartão no computador e descompacte o zip direto na
pasta `switch`: a pasta `NewBrew` já vem pronta, com o app dentro. Se ela já existir, junte as duas em vez de
substituir, porque é nela que ficam suas lojas e ajustes. Precisa ficar assim:

```text
Cartão SD
├── atmosphere
├── Nintendo
└── switch
    └── NewBrew
        └── NewBrew.nro
```

Se preferir, baixe só o `NewBrew.nro` e coloque-o você mesmo nessa pasta.

**3. Abra o hbmenu.** Ponha o cartão de volta e ligue o console no Atmosphère. Segure **R** e abra qualquer
jogo instalado, sem soltar o botão até o menu aparecer. Pelo Álbum também funciona, mas o app tem menos
memória.

**4. Abra o NewBrew,** o app com a caneca de cerveja. O idioma segue o do console e pode ser trocado em
**Ajustes → Idioma**.

### Seu primeiro download

A aba **Homebrews** já vem com a [Homebrew App Store](https://hb-app.store/switch), então dá para testar
sem cadastrar nada:

1. Aperte **R** até chegar em **Homebrews**, ou toque na aba.
2. Escolha um item e aperte **A** para ver os detalhes.
3. Aperte **A** em **Baixar**. O app baixa, extrai e instala sozinho.
4. Acompanhe em **Downloads**, com o botão **−**. No fim, o item aparece em **Instalados**, pronto para iniciar.

<p align="center">
  <img src=".github/readme/instalar-1-homebrews.jpg" alt="Aba Homebrews com a grade de itens e um deles escolhido" width="49%">
  <img src=".github/readme/instalar-2-detalhes.jpg" alt="Detalhes do item, com o botão Baixar, o destino e o espaço livre" width="49%">
</p>

### Atualizar

O app avisa quando há uma versão nova. Vá até **Ajustes → Atualização** e aperte **A** em **Baixar a versão**.
Se preferir, ligue a **Atualização automática**: a versão nova é baixada sozinha e já abre na próxima vez.
Para receber também as versões de teste, ligue **Versões beta** (a partir da 1.6.1). Elas chegam antes, mas podem ter falhas.
Suas lojas, a fila e os ajustes são mantidos.

<p align="center">
  <img src=".github/readme/instalar-3-atualizacao.jpg" alt="Ajustes, seção Atualização: as chaves da atualização automática e das versões beta e o botão de verificar" width="70%">
</p>

## Controles

| Botão | O que faz |
|---|---|
| **A** / **B** | Abre ou confirma / volta |
| **X** | Filtros e ordem |
| **Y** | Opções do item |
| **L** / **R** | Troca de aba |
| **−** / **+** | Downloads / sair |

Tudo também funciona por toque, inclusive as dicas do rodapé.

## Cadastrar uma loja

As abas **Jogos** e **Portados** começam vazias. Para enchê-las, você precisa só do endereço de uma loja no
formato do Tinfoil ou de um catálogo em JSON. Neste exemplo, o endereço fictício é
`https://loja.exemplo.com/catalogo.json`.

**1. Abra as lojas.** Vá até **Ajustes**, o último ícone do topo. Em **Lojas**, escolha **Adicionar loja ou
catálogo**.

<p align="center">
  <img src=".github/readme/loja-1-ajustes.jpg" alt="Ajustes, seção Lojas, com Adicionar loja ou catálogo selecionado" width="70%">
</p>

**2. Escolha a aba** em que os itens vão aparecer: Jogos, Portados ou Homebrews.

<p align="center">
  <img src=".github/readme/loja-2-aba.jpg" alt="Pergunta Em qual aba?, com Jogos selecionado" width="70%">
</p>

**3. Preencha o formulário.** Em **Host**, aperte **A** e digite o endereço inteiro. O app separa sozinho o
protocolo, a porta e o caminho. Em **Título**, dê o nome que quiser.

<p align="center">
  <img src=".github/readme/loja-3-formulario.jpg" alt="Formulário preenchido: https, loja.exemplo.com, /catalogo.json e o título Minha loja" width="70%">
</p>

**4. Salve com X,** ou toque em **Salvar**. O app carrega a loja e mostra quantos itens encontrou.

<p align="center">
  <img src=".github/readme/loja-4-pronta.jpg" alt="Lojas da aba Jogos com Minha loja e 12 itens" width="49%">
  <img src=".github/readme/loja-5-aba.jpg" alt="Aba Jogos com os itens da loja cadastrada" width="49%">
</p>

### Exemplos de endereço

Digite sempre o endereço inteiro em **Host**. Todos estes são fictícios, menos o primeiro:

| O que você tem | O que digitar em Host |
|---|---|
| Homebrew App Store, que já vem no app | `https://switch.cdn.fortheusers.org/repo.json` |
| Loja em um site | `https://loja.exemplo.com` |
| Loja em uma pasta do site | `https://exemplo.com/switch/` |
| Loja em outra porta | `http://loja.exemplo.com:8080` |
| Catálogo em JSON no GitHub | `https://github.com/usuario/repositorio/blob/main/catalogo.json` |
| Catálogo no seu computador | `http://192.168.0.10:8080/catalogo.json` |

**A loja pede login?** Preencha também **Usuário** e **Senha**. Eles ficam gravados no cartão SD sem
criptografia, então use uma senha que não sirva para mais nada.

### Alterar, desativar ou remover

Em **Ajustes → Lojas**, abra a lista da aba e escolha a loja:

- **A** altera os dados. Para desativar sem apagar, mude **Ativada** para **Não** e salve com **X**.
- **Y** abre as opções **Renomear** e **Remover**.
- **ZL** e **ZR** mudam a ordem. Quando um item existe em duas lojas, valem os dados da primeira.

<p align="center">
  <img src=".github/readme/loja-6-lista.jpg" alt="Lista de lojas da aba Homebrews, com o endereço, a quantidade de itens e o botão Opções" width="49%">
  <img src=".github/readme/loja-7-opcoes.jpg" alt="Opções da loja: Renomear, Remover e Cancelar" width="49%">
</p>

### A loja não abriu?

| Mensagem no app | O que fazer |
|---|---|
| Servidor não encontrado | Confira o endereço e se o console está na internet |
| Autenticação exigida | Confira o usuário e a senha |
| O servidor negou acesso ao índice | A loja recusou o app. Fale com quem a mantém |
| O endereço abriu uma página da web | Falta o caminho do catálogo, como `/catalogo.json` |
| Índice inválido | O endereço responde, mas não é um catálogo que o app entenda |
| Não conseguiu abrir o índice criptografado | A loja só funciona no Tinfoil |

## Mais informações

<details>
<summary><b>Criar o seu próprio catálogo</b></summary>
<br>

É um arquivo JSON em um servidor que aceite *HTTP Range*, como o `npx http-server`. Com o title ID no nome
do arquivo, `titledb` dá nome, capa e descrição ao item:

```json
{
  "files": [
    "meu-app.nro",
    { "url": "https://exemplo.com/0500000000001000.nsp", "size": 1234567890 }
  ],
  "directories": ["https://exemplo.com/outra-pasta.json"],
  "titledb": {
    "0500000000001000": {
      "name": "Meu homebrew",
      "iconUrl": "https://exemplo.com/capa.jpg",
      "version": "1.0.0",
      "genre": "Aventura",
      "publisher": "Minha equipe",
      "releaseDate": 20260214,
      "description": "Texto exibido em Detalhes."
    }
  }
}
```

`size` é o tamanho em bytes, e os campos de `titledb` são opcionais. Publique só o que você pode distribuir.

</details>

<details>
<summary><b>Usar no Ryujinx</b></summary>
<br>

O emulador não instala jogos, então o NewBrew os salva em `.nsp` na pasta `games` do cartão SD virtual.
Ligue o acesso à internet do convidado e acrescente `sdcard/games` às pastas de jogos do Ryujinx.

</details>

<details>
<summary><b>Compilar</b></summary>
<br>

Requer o [devkitPro](https://devkitpro.org), com `devkitA64`, `libnx` e os portlibs do Switch:

```sh
pacman -S --needed switch-sdl2 switch-sdl2_ttf switch-sdl2_image switch-sdl2_gfx \
  switch-sdl2_mixer switch-mesa switch-glad switch-glm switch-libdrm_nouveau \
  switch-freetype switch-harfbuzz switch-libwebp switch-libpng switch-libjpeg-turbo \
  switch-bzip2 switch-opusfile switch-curl switch-mbedtls switch-libzstd switch-zlib \
  switch-libarchive

git clone --recursive https://github.com/grouland/NewBrew.git
cd NewBrew
echo '""' > source/catalog/TinfoilPrivateKey.inc   # sem chave: só catálogos em JSON comum
make -j$(nproc)
```

</details>

## Apoie o projeto

<p align="center">
  O NewBrew é gratuito e feito nas horas vagas. Se ele é útil para você, pague uma cerveja 🍺<br>
  <i>NewBrew is free and made in my spare time. If you find it useful, buy me a beer!</i>
</p>

<table align="center">
  <tr>
    <th>Brasil: Pix</th>
    <th>International: Buy Me a Coffee</th>
  </tr>
  <tr>
    <td align="center">
      <img src=".github/readme/pix.svg" alt="QR Code Pix para apoiar o NewBrew" width="180"><br>
      <sub>Aponte a câmera do app do seu banco.</sub>
    </td>
    <td align="center">
      <a href="https://buymeacoffee.com/grouland"><img src=".github/readme/buy-me-a-beer.svg" alt="Buy me a beer on Buy Me a Coffee" width="240"></a><br>
      <sub>Pay by card, one-time or monthly.</sub>
    </td>
  </tr>
</table>

<p align="center">
  <sub>A doação é opcional e não libera nada a mais. <i>Support is optional and doesn't unlock anything.</i></sub>
</p>

## Aviso legal

O NewBrew **não apoia a pirataria**: não hospeda jogos nem mantém servidores de jogos. As lojas são de
terceiros, que respondem pelo que oferecem. A única que vem no app é a Homebrew App Store; cadastrar e usar
qualquer outra é decisão e responsabilidade sua. O projeto não tem vínculo com a Nintendo.

## Créditos e licença

Baseado no [PortNX](https://github.com/CostelaCNX/PortNX), de CostelaCNX, que fez o app e a base de catálogo,
download e instalação. Este é um fork não oficial: não peça ajuda sobre ele ao autor do PortNX. A
interface tem inspiração visual na loja [Overdrive](https://github.com/MyLuxy/overdrive), sem código nem
imagens dela.

O carregador dos atalhos vem do [nx-hbloader](https://github.com/switchbrew/nx-hbloader), por meio do
[sphaira](https://github.com/ITotalJustice/sphaira) e do [OQB-updater](https://github.com/ohquebacan/OQB-updater).

Usa libnx, Plutonium, SDL2, mbedTLS, libcurl, nlohmann/json, zstd, zlib e libarchive.
Licença [GNU GPL v3.0](LICENSE).
