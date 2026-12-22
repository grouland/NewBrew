<p align="center">
  <img src="icon.jpg" alt="Ícone do PortNX" width="120">
</p>

<h1 align="center">PortNX-NewBrew</h1>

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

**1. Consiga o `PortNX-NewBrew.nro`.** Baixe da página de
[Releases](https://github.com/grouland/PortNX-NewBrew/releases). Se ainda não
houver uma versão publicada, [compile](#compilar).

**2. Copie para o cartão SD**, nesta pasta:

```text
Cartão SD
└── switch
    └── PortNX-NewBrew
        └── PortNX-NewBrew.nro
```

**3. Abra pelo hbmenu.** Prefira segurar **R** ao iniciar um jogo: pelo Álbum, o
app tem menos memória.

**4. Informe os catálogos.** Vá até **Ajustes** (último ícone do topo), escolha
**Catálogo de Jogos** ou **Catálogo de Portados**, aperte **A** e digite o endereço.

<p align="center">
  <img src=".github/readme/ajustes.jpg" alt="Ajustes: idioma, endereço de cada catálogo e destino da instalação" width="80%">
</p>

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
git clone --recursive https://github.com/grouland/PortNX-NewBrew.git
cd PortNX-NewBrew
echo '""' > source/catalog/TinfoilPrivateKey.inc   # sem chave: só catálogos em JSON comum
make -j$(nproc) TARGET=PortNX-NewBrew
```

O resultado é o `PortNX-NewBrew.nro`. A lista de portlibs e as ferramentas de teste
estão no [`contexto.md`](contexto.md); as regras de design, no [`design.md`](design.md).

## Créditos e licença

Baseado no [PortNX](https://github.com/CostelaCNX/PortNX), de CostelaCNX, que fez o app
e toda a parte de catálogo, download e instalação. Este fork refaz a interface, com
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
