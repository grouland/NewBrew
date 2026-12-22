<p align="center">
  <img src=".github/readme/banner.png" alt="NewBrew, baseado no PortNX" width="100%">
</p>

<p align="center">
  <b>O PortNX com cara de loja.</b><br>
  Homebrew de Nintendo Switch para navegar, buscar e instalar a partir do <b>seu próprio</b> catálogo.
</p>

<p align="center">
  <a href="#telas">Telas</a> ·
  <a href="#recursos">Recursos</a> ·
  <a href="#instalação-em-quatro-passos">Instalação</a> ·
  <a href="#controles">Controles</a> ·
  <a href="#montar-um-catálogo">Catálogo</a> ·
  <a href="#problemas-comuns">Problemas comuns</a> ·
  <a href="#compilar">Compilar</a>
</p>

> [!IMPORTANT]
> **O NewBrew é baseado no [PortNX](https://github.com/CostelaCNX/PortNX), de CostelaCNX.**
> Catálogo, download e instalação são do app original; este fork refaz a interface. Não é
> uma versão oficial: não peça ajuda sobre ele ao autor do PortNX.

> [!NOTE]
> Este projeto não hospeda nem indica jogos. A aba Jogos vem sem catálogo, e você
> informa o endereço do seu. Use só conteúdo que você tem direito de usar.

> [!WARNING]
> A nova interface foi testada em emulador e **ainda não em um console**.

## Telas

<p align="center">
  <img src=".github/readme/descobrir.jpg" alt="Descobrir: item em destaque com descrição, outros quatro ao lado e a fileira de lançamentos mais recentes" width="100%">
</p>
<p align="center">
  <img src=".github/readme/jogos.jpg" alt="Jogos: grade de capas com gênero e tamanho, filtros e ordenação" width="49.5%">
  <img src=".github/readme/downloads.jpg" alt="Downloads: item em andamento com progresso e velocidade, fila de espera e espaço livre" width="49.5%">
</p>
<p align="center">
  <img src=".github/readme/detalhes.jpg" alt="Detalhes: capa, botão Instalar, dados do item e descrição" width="49.5%">
  <img src=".github/readme/buscar.jpg" alt="Buscar: resultados separados em Jogos e Portados" width="49.5%">
</p>

<sub>Capturas feitas no emulador, com um catálogo de teste. Os títulos e as capas são fictícios.</sub>

## Recursos

- **Descobrir:** destaques e fileiras montadas com os dados do seu catálogo
- **Jogos e Portados** em abas separadas, cada uma com o seu endereço
- **Busca** por nome, editora, gênero ou origem, sem se importar com acentos
- **Filtros e ordenação** por nome, data e tamanho
- **Downloads** com progresso, velocidade, tempo restante, fila, motivo das falhas e espaço livre
- **Instala direto** NSP, NSZ, XCI e XCZ no cartão SD ou na memória do console, sem arquivo intermediário
- **Controle e toque**, em português (Brasil) e inglês

## Instalação em quatro passos

Você precisa de um **Switch com Atmosphère** e do **hbmenu**, do endereço de um
**catálogo em JSON** e de um jeito de copiar arquivos para o cartão SD.

<table>
<tr>
<td width="64" align="center" valign="top"><img src=".github/readme/passo-1.svg" alt="1" width="40"></td>
<td>

**Consiga o `NewBrew.nro`.** Baixe da página de
[Releases](https://github.com/grouland/NewBrew/releases). Se ainda não
houver uma versão publicada, [compile](#compilar).

</td>
</tr>
<tr>
<td width="64" align="center" valign="top"><img src=".github/readme/passo-2.svg" alt="2" width="40"></td>
<td>

**Copie para o cartão SD**, nesta pasta:

```text
Cartão SD
└── switch
    └── NewBrew
        └── NewBrew.nro
```

</td>
</tr>
<tr>
<td width="64" align="center" valign="top"><img src=".github/readme/passo-3.svg" alt="3" width="40"></td>
<td>

**Abra pelo hbmenu.** Procure a caneca de cerveja. Prefira segurar **R** ao iniciar um jogo: pelo Álbum, o
app tem menos memória.

</td>
</tr>
<tr>
<td width="64" align="center" valign="top"><img src=".github/readme/passo-4.svg" alt="4" width="40"></td>
<td>

**Informe os catálogos.** Vá até **Ajustes** (último ícone do topo), escolha
**Catálogo de Jogos** ou **Catálogo de Portados**, aperte **A** e digite o endereço.

<p align="center">
  <img src=".github/readme/ajustes.jpg" alt="Ajustes: idioma, endereço de cada catálogo e destino da instalação" width="80%">
</p>

</td>
</tr>
</table>

Pronto: escolha um item, aperte **A** para ver os detalhes e **A** de novo para
instalar. Acompanhe em **Downloads**.

**Para atualizar**, troque o `.nro` pelo novo. Os ajustes ficam em
`switch/PortNX/config.json`, a mesma pasta do PortNX original.

## Controles

| Botão | O que faz |
|---|---|
| **L** / **R** | Troca de aba |
| Direcional ou analógicos | Move a seleção |
| **A** | Abre ou confirma |
| **B** | Volta |
| **X** | Filtros; em Downloads, cancela |
| **Y** | Ordena; em Detalhes, lê a descrição inteira; em Downloads, tira da espera |
| **ZL** / **ZR** | Avança mais rápido na grade |
| **−** | Abre Downloads |
| **+** | Sai, pedindo confirmação se houver item em andamento |

Na tela de toque, um toque abre e arrastar rola.

<p align="center">
  <img src=".github/readme/filtros.jpg" alt="Painel de filtros por gênero e região" width="80%">
</p>

## Montar um catálogo

Um catálogo é um arquivo JSON em um servidor que aceite downloads parciais
(*HTTP Range*). O mínimo é a lista de arquivos:

```json
{
  "files": [
    { "url": "https://example.com/0500000000001000.nsp", "size": 1234567890 }
  ]
}
```

Para mostrar nome, capa e detalhes, dê ao arquivo o **title ID** (16 dígitos
hexadecimais) como nome e descreva-o em `titledb`:

```json
{
  "files": [
    { "url": "https://example.com/0500000000001000.nsp", "size": 1234567890 }
  ],
  "titledb": {
    "0500000000001000": {
      "name": "Meu homebrew",
      "iconUrl": "https://example.com/capa.jpg",
      "genre": "Aventura",
      "publisher": "Minha equipe",
      "releaseDate": 20260214,
      "description": "Texto exibido em Detalhes."
    }
  }
}
```

Arquivos de outros formatos, como `.zip`, são só baixados para
`switch/PortNX/downloads/`. Para criptografar um catálogo, veja
[`tools/`](tools/README.md).

## Problemas comuns

<details>
<summary><b>"Não foi possível carregar"</b></summary>
<br>

Confira em Ajustes se o endereço está completo, com `http://` ou `https://`, e se o
console está na internet. A tela mostra o motivo; `HTTP 404` quer dizer que o arquivo
não existe naquele endereço.

</details>

<details>
<summary><b>A aba Portados não abre o catálogo padrão</b></summary>
<br>

O catálogo do autor original é criptografado, e a chave não faz parte do código
público. Informe um catálogo em JSON comum.

</details>

<details>
<summary><b>A instalação falha logo no começo</b></summary>
<br>

O servidor precisa aceitar *HTTP Range*. O `python -m http.server`, por exemplo, não
aceita; `npx http-server` aceita. O motivo da falha aparece em **Downloads → Com falha**.

</details>

<details>
<summary><b>Os itens aparecem sem capa e com o nome do arquivo</b></summary>
<br>

O nome do arquivo precisa ser o title ID, e ele precisa estar em `titledb`. Veja
[Montar um catálogo](#montar-um-catálogo).

</details>

## Compilar

Requer o [devkitPro](https://devkitpro.org) com `devkitA64`, `libnx` e os portlibs do
Switch. No terminal do devkitPro:

```sh
git clone --recursive https://github.com/grouland/NewBrew.git
cd NewBrew
echo '""' > source/catalog/TinfoilPrivateKey.inc   # sem chave: só catálogos em JSON comum
make -j$(nproc) TARGET=NewBrew
```

O resultado é o `NewBrew.nro`. Os portlibs se instalam uma vez, no terminal MSYS2 do devkitPro:

```sh
pacman -S --needed switch-sdl2 switch-sdl2_ttf switch-sdl2_image switch-sdl2_gfx \
  switch-sdl2_mixer switch-mesa switch-glad switch-glm switch-libdrm_nouveau \
  switch-freetype switch-harfbuzz switch-libwebp switch-libpng switch-libjpeg-turbo \
  switch-bzip2 switch-opusfile switch-curl switch-mbedtls switch-libzstd switch-zlib
```

## Créditos e licença

O [PortNX](https://github.com/CostelaCNX/PortNX) é de CostelaCNX, que fez o app e toda a
parte de catálogo, download e instalação. O NewBrew refaz a interface e tem logo próprio, com
inspiração visual na loja [Overdrive](https://github.com/MyLuxy/overdrive), sem usar
código nem imagens dela.

GNU General Public License v3.0. Veja [LICENSE](LICENSE).

| Biblioteca | Licença |
|---|---|
| [libnx](https://github.com/switchbrew/libnx) | ISC |
| [Plutonium](https://github.com/XorTroll/Plutonium) | GPLv3 |
| [mbedTLS](https://github.com/Mbed-TLS/mbedtls) | Apache 2.0 |
| [libcurl](https://curl.se/libcurl/) | curl (semelhante à MIT) |
| [nlohmann/json](https://github.com/nlohmann/json) | MIT |
| [zstd](https://github.com/facebook/zstd) | BSD / GPLv2 |
| [zlib](https://zlib.net) | zlib |
