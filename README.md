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
> A base de catálogo, download e instalação é do app original; este fork refaz a interface e
> acrescenta recursos. Não é uma versão oficial: não peça ajuda sobre ele ao autor do PortNX.

> [!NOTE]
> Este projeto não hospeda jogos. A aba Portados já vem com o catálogo público do autor do
> PortNX, que pode ser desligado em Ajustes; a aba Jogos vem vazia, e você informa o
> endereço do seu catálogo ou loja. Use só conteúdo que você tem direito de usar.

## Telas

<p align="center">
  <img src=".github/readme/descobrir.jpg" alt="Descobrir: item em destaque com a capa ao fundo e descrição, outros quatro ao lado e a fileira de lançamentos mais recentes" width="100%">
</p>
<p align="center">
  <img src=".github/readme/jogos.jpg" alt="Jogos: grade de capas com gênero e tamanho, filtros e ordenação" width="49.5%">
  <img src=".github/readme/downloads.jpg" alt="Downloads: item em andamento com progresso e velocidade, fila de espera e espaço livre" width="49.5%">
</p>
<p align="center">
  <img src=".github/readme/detalhes.jpg" alt="Detalhes: capa, botão Instalar, dados do item e descrição" width="49.5%">
  <img src=".github/readme/buscar.jpg" alt="Buscar: resultados separados em Jogos e Portados" width="49.5%">
</p>
<p align="center">
  <img src=".github/readme/meus-jogos.jpg" alt="Meus jogos: os jogos instalados no console, com o espaço que cada um ocupa" width="49.5%">
  <img src=".github/readme/desinstalar.jpg" alt="Pergunta antes de desinstalar um jogo, com o espaço ocupado em cada memória" width="49.5%">
</p>

<sub>Capturas feitas com um catálogo de teste. Os títulos e as capas são fictícios.</sub>

## Recursos

- **Visual de vidro fosco**, com o fundo iluminado pela capa do item escolhido e transições suaves
- **Descobrir:** destaques que se alternam sozinhos e fileiras montadas com os dados do seu catálogo
- **Jogos e Portados** em abas separadas, cada uma com um ou mais catálogos
- **Sem repetidos:** um item que está em vários catálogos aparece uma vez, e você escolhe de qual baixar
- **Busca** por nome, editora, gênero ou origem, sem se importar com acentos
- **Filtros e ordenação** por nome, data e tamanho
- **Downloads** com progresso, velocidade, tempo restante, fila, motivo das falhas e espaço livre
- **Instala direto** NSP, NSZ, XCI e XCZ no cartão SD ou na memória do console, sem arquivo intermediário
- **Descompacta e instala sozinho:** um `.zip`, `.rar` ou `.7z` é conferido, aberto e instalado, e um `.nro` vai para a pasta certa
- **Sem lixo no cartão:** o arquivo baixado é excluído depois de instalado; dá para desligar em Ajustes
- **Cancele quando quiser**, mantendo o que já baixou ou excluindo o arquivo
- **Meus jogos:** veja o que está instalado no console, quanto ocupa, e desinstale
- **Controle e toque**, em português (Brasil) e inglês

## Instalação em quatro passos

Você precisa de um **Switch com Atmosphère**, do **hbmenu** e de um jeito de copiar
arquivos para o cartão SD.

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

**Informe os catálogos.** A aba Portados já abre com o catálogo padrão. Para acrescentar
outros, vá até **Ajustes** (último ícone do topo), escolha
**Catálogos de Jogos** ou **Catálogos de Portados** e adicione um ou mais endereços.
Um jogo que está em vários catálogos aparece uma vez só, e você escolhe de qual
baixar, comparando versão e tamanho.

<p align="center">
  <img src=".github/readme/ajustes.jpg" alt="Ajustes: idioma, catálogos de cada aba e destino da instalação" width="49%">
  <img src=".github/readme/catalogos.jpg" alt="Escolha de onde baixar: versão, tamanho e formato do item em cada catálogo" width="49%">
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
| **A** | Abre ou confirma; em Meus jogos, desinstala |
| **B** | Volta |
| **X** | Filtros; em Downloads, cancela |
| **Y** | Ordena; em Detalhes, lê a descrição inteira; em Downloads, tira da espera ou exclui o arquivo |
| **ZL** / **ZR** | Avança mais rápido na grade |
| **−** | Abre Downloads |
| **+** | Sai, pedindo confirmação se houver item em andamento |

Na tela de toque, um toque abre e arrastar rola.

<p align="center">
  <img src=".github/readme/filtros.jpg" alt="Painel de filtros por gênero e região" width="80%">
</p>

## Adicionar uma loja

Em **Ajustes → Catálogos de Jogos** (ou **de Portados**), escolha **Adicionar loja ou
catálogo** e informe o endereço. Valem lojas no formato de índice do Tinfoil e catálogos em
JSON. Se a loja pedir login, preencha usuário e senha antes de salvar.

- Um JSON no GitHub pode ser informado pelo link comum da página do arquivo.
- O NewBrew não traz lojas de jogos. Use só conteúdo que você tem o direito de instalar.
- A senha fica em texto puro no cartão SD e o app não confere o certificado HTTPS: use uma
  senha que não sirva para mais nada.
- Não abrem: lojas criptografadas, lojas que só aceitam o próprio Tinfoil e endereços
  `gdrive:` e `1f:`.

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

Para mostrar nome, capa e detalhes, ponha o **title ID** (16 dígitos hexadecimais) no
nome do arquivo, como em `0500000000001000.nsp` ou `Meu jogo [0500000000001000][v0].nsp`, e
descreva-o em `titledb`. Se o endereço não termina no nome do arquivo, acrescente-o depois
de `#`:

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

O que acontece com cada formato:

| Arquivo | O que o app faz |
|---|---|
| `.nsp`, `.nsz`, `.xci`, `.xcz` | Descompacta enquanto baixa e instala, sem deixar arquivo no cartão |
| `.zip`, `.rar` ou `.7z` com um desses dentro | Baixa, descompacta, instala e exclui o download |
| `.zip`, `.rar` ou `.7z` de homebrew | Baixa e descompacta em `switch/`, na pasta que o arquivo já traz ou em uma com o nome dele |
| `.nro` | Baixa e coloca em uma pasta própria dentro de `switch/` |
| Outros | Só baixa, para `switch/PortNX/downloads/` |

Arquivos com senha ou divididos em partes não são abertos. Um compactado nunca escreve nas pastas do sistema e do Atmosphère. Se trouxer algo para elas, o
resto é instalado, o app avisa e o arquivo fica no cartão.

Para criptografar um catálogo, veja [`tools/`](tools/README.md).

## Problemas comuns

<details>
<summary><b>"Não foi possível carregar"</b></summary>
<br>

Confira em Ajustes se o endereço está completo, com `http://` ou `https://`, e se o
console está na internet. A tela mostra o motivo; `HTTP 404` quer dizer que o arquivo
não existe naquele endereço.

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

O nome do arquivo precisa ter o title ID, e ele precisa estar em `titledb`. Veja
[Montar um catálogo](#montar-um-catálogo).

</details>

<details>
<summary><b>Falta espaço no cartão SD</b></summary>
<br>

Em **Downloads → No cartão** estão os arquivos baixados, inclusive os que ficaram pela metade:
escolha um para excluir. Em **Meus jogos**, ordene por tamanho com **Y** e desinstale o que não
usa. Os dados salvos continuam no console.

</details>

<details>
<summary><b>Como usar no emulador</b></summary>
<br>

O Ryujinx não tem o serviço do console que instala jogos. O NewBrew percebe isso e, em vez de
instalar, converte cada jogo para `.nsp` e o salva na pasta `games` do cartão SD virtual.

1. Ligue o acesso à internet do convidado nas configurações de rede do Ryujinx.
2. Nas pastas de jogos, acrescente `sdcard/games`, dentro da pasta de dados do Ryujinx.
3. Baixe o jogo pelo NewBrew, feche o app e atualize a lista de jogos.

Muitos itens de **Portados** são instaladores, que o Ryujinx não consegue executar. O NewBrew
extrai o jogo e deixa na pasta `games` um atalho que o abre direto. Isso vale para `.nsz`, o
formato de quase todo o catálogo. Alguns ports não são compatíveis com o Ryujinx e fecham ao abrir.

O emulador ainda precisa das suas chaves e do firmware, como para qualquer jogo.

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
  switch-bzip2 switch-opusfile switch-curl switch-mbedtls switch-libzstd switch-zlib \
  switch-libarchive
```

## Créditos e licença

O [PortNX](https://github.com/CostelaCNX/PortNX) é de CostelaCNX, que fez o app e a base
de catálogo, download e instalação. O NewBrew refaz a interface e tem logo próprio, com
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
| [libarchive](https://www.libarchive.org) | BSD |
