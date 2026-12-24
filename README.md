<p align="center">
  <img src=".github/readme/banner.png" alt="NewBrew, baseado no PortNX" width="100%">
</p>

<h3 align="center">🍺 Gostou? Pague uma cerveja para o projeto</h3>

<p align="center">
  O NewBrew é gratuito, de código aberto e feito nas horas vagas.<br>
  Se ele é útil para você e quiser ajudar no desenvolvimento, qualquer valor é bem-vindo.
</p>

<p align="center">
  <img src=".github/readme/pix.svg" alt="QR Code Pix para apoiar o NewBrew" width="200"><br>
  <sub>Aponte a câmera do app do seu banco</sub>
</p>

<details>
<summary><b>Está no celular? Use o Pix copia e cola</b></summary>
<br>

```text
00020126580014BR.GOV.BCB.PIX0136df0545c2-33e3-465b-aba4-e50803ed87cd5204000053039865802BR5921RAFAEL DO COUTO LOPES6006GUAIBA62070503***6304A194
```

</details>

<p align="center">
  <sub>A doação é opcional e não libera nada a mais: o app é igual para todos.<br>
  Não pode doar? Uma ⭐ no repositório ou uma <a href="https://github.com/grouland/NewBrew/issues">sugestão</a> também ajuda. Obrigado!</sub>
</p>

---

<p align="center">
  <b>Sua loja de homebrew no Switch.</b><br>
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

> [!WARNING]
> **O NewBrew não apoia a pirataria.** Ele é só um launcher: não hospeda jogos nem mantém servidores
> de jogos. Tudo o que aparece nele vem de lojas e catálogos de terceiros, que o projeto não
> administra nem confere.
>
> **As lojas que já vêm na lista, de Jogos e de Portados, estão desativadas** e servem de exemplo de
> como cadastrar. Usar essas ou outras é decisão e responsabilidade de quem usa o app. Use só
> conteúdo que você tem direito de usar.

> [!NOTE]
> Na aba Jogos, um exemplo é a [Homebrew App Store](https://hb-app.store/switch), de programas
> gratuitos feitos pela comunidade. Na aba Portados, é o catálogo público do autor do PortNX.
> Veja como [ativar ou cadastrar lojas](#ativar-e-cadastrar-lojas).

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
- **Descobrir:** destaques que se alternam sozinhos e fileiras montadas com os dados do seu catálogo; mostre tudo, só jogos ou só portados
- **Jogos e Portados** em abas separadas, cada uma com um ou mais catálogos
- **Sem repetidos:** um item que está em vários catálogos aparece uma vez, e você escolhe de qual baixar
- **Busca** por nome, editora, gênero ou origem, sem se importar com acentos
- **Filtros e ordenação** por nome, data e tamanho
- **Downloads** com progresso, velocidade, tempo restante, fila, motivo das falhas e espaço livre
- **Instala direto** NSP, NSZ, XCI e XCZ no cartão SD ou na memória do console, sem arquivo intermediário
- **Descompacta e instala sozinho:** um `.zip`, `.rar` ou `.7z` é conferido, aberto e instalado, e um `.nro` vai para a pasta certa
- **Sem lixo no cartão:** o arquivo baixado é excluído depois de instalado; dá para desligar em Ajustes
- **A fila não se perde:** feche o app e, ao abrir de novo, os downloads continuam
- **Cancele quando quiser**, mantendo o que já baixou ou excluindo o arquivo
- **Meus jogos:** veja o que está instalado no console, quanto ocupa, inicie um jogo direto da loja ou desinstale
- **Atualiza a si mesmo:** em Ajustes → Atualização, o app verifica a última versão no GitHub, baixa, confere e troca o arquivo
- **Ajustes em seções:** Lojas, Downloads, Idioma, Atualização e Sobre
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

**Escolha as lojas.** Para ligar a Homebrew App Store, vá até **Ajustes** (último ícone
do topo) → **Lojas** → **Lojas da aba Jogos**, abra a loja, mude **Ativada** para **Sim** e
salve com **X**. Para acrescentar outra, veja [Ativar e cadastrar lojas](#ativar-e-cadastrar-lojas).
Um jogo que está em vários catálogos aparece uma vez só, e você escolhe de qual
baixar, comparando versão e tamanho.

<p align="center">
  <img src=".github/readme/ajustes.jpg" alt="Ajustes: seções à esquerda e, à direita, as lojas de cada aba" width="49%">
  <img src=".github/readme/catalogos.jpg" alt="Escolha de onde baixar: versão, tamanho e formato do item em cada catálogo" width="49%">
</p>

</td>
</tr>
</table>

Pronto: escolha um item, aperte **A** para ver os detalhes e **A** de novo para
instalar. Acompanhe em **Downloads**.

**Para atualizar**, vá até **Ajustes** → **Atualização** (a partir da versão 1.4.6) ou troque o
`.nro` pelo novo. Pacotes de módulos do sistema (pasta `atmosphere`) são baixados, mas o app não
escreve nessa pasta: copie-os à mão, se quiser. Os ajustes ficam em
`switch/NewBrew/config.json`. Quem vem da versão 1.3.1 ou anterior não precisa fazer nada: na primeira
abertura, o app traz ajustes, capas e downloads de `switch/PortNX`.

## Controles

| Botão | O que faz |
|---|---|
| **L** / **R** | Troca de aba |
| Direcional ou analógicos | Move a seleção |
| **A** | Abre ou confirma; em Meus jogos, inicia o jogo e fecha o app |
| **B** | Volta |
| **X** | Filtros; em Descobrir, alterna entre todos, jogos e portados; em Meus jogos, opções (iniciar, desinstalar); em Downloads, cancela |
| **Y** | Ordena; em Detalhes, lê a descrição inteira; em Downloads, tira da espera ou exclui o arquivo |
| **ZL** / **ZR** | Avança mais rápido na grade |
| **−** | Abre Downloads |
| **+** | Sai, pedindo confirmação se houver item em andamento |

Na tela de toque, um toque abre e arrastar rola.

<p align="center">
  <img src=".github/readme/filtros.jpg" alt="Painel de filtros por gênero e região" width="80%">
</p>

## Ativar e cadastrar lojas

O app não carrega nenhuma loja até você ativar uma.

> [!WARNING]
> Quem mantém cada loja responde pelo conteúdo dela. Antes de ativar ou cadastrar uma, confira se ela
> tem autorização para distribuir o que oferece.

Tudo fica em **Ajustes** (último ícone do topo) → **Lojas**. Cada aba, Jogos e Portados, tem a
sua lista.

### Ativar uma loja que já está na lista

Exemplo com a Homebrew App Store, que vem desativada:

1. Abra **Ajustes → Lojas → Lojas da aba Jogos**.
2. Escolha **Homebrew App Store** e aperte **A**.
3. Desça até **Ativada** e aperte **A** para mudar de **Não** para **Sim**.
4. Aperte **X** para salvar. Os itens aparecem na aba **Jogos**.

Para desativar, faça o mesmo e deixe em **Não**: a loja continua na lista, sem ser carregada. O
catálogo do autor do PortNX se liga e desliga com **A**, em **Lojas da aba Portados**.

### Cadastrar uma loja ou um JSON

1. Em **Ajustes → Lojas**, escolha **Adicionar loja ou catálogo**.
2. Diga em qual aba os itens devem aparecer: **Jogos** ou **Portados**.
3. Em **Host**, digite o endereço inteiro. O app separa o protocolo, a porta e o caminho.
4. Se quiser, preencha **Título**. Se a loja pedir login, preencha **Usuário** e **Senha**.
5. Aperte **X** para salvar.

Uma loja no formato do Tinfoil e um arquivo JSON seu são cadastrados do mesmo jeito. Exemplos
fictícios de como o endereço se divide nos campos:

| O que você tem | Endereço | Protocolo | Host | Porta | Caminho |
|---|---|---|---|---|---|
| Loja em um site | `https://loja.exemplo.com` | `https` | `loja.exemplo.com` | | `/` |
| JSON em um site | `https://exemplo.com/switch/catalogo.json` | `https` | `exemplo.com` | | `/switch/catalogo.json` |
| JSON no seu computador | `http://192.168.0.10:8080/catalogo.json` | `http` | `192.168.0.10` | `8080` | `/catalogo.json` |
| JSON no GitHub | `https://github.com/usuario/repositorio/blob/main/catalogo.json` | `https` | `github.com` | | `/usuario/repositorio/blob/main/catalogo.json` |

No GitHub, use o link comum da página do arquivo; o repositório precisa ser público.

### Organizar a lista

| Botão | O que faz na loja escolhida |
|---|---|
| **A** | Altera os dados, ativa ou desativa |
| **Y** | Renomeia |
| **X** | Remove |
| **ZL** / **ZR** | Muda a ordem: num item repetido, valem os dados da primeira loja |

### Bom saber

- A busca entra sozinha nas pastas do catálogo, desde que estejam no mesmo servidor.
- A senha fica em texto puro no cartão SD e o app não confere o certificado HTTPS da loja: use uma
  senha que não sirva para mais nada.
- Não abrem: lojas criptografadas, lojas que só aceitam o próprio Tinfoil e endereços
  `gdrive:` e `1f:`.

## Montar um catálogo

> [!WARNING]
> Publique só arquivos seus ou que você tenha autorização para distribuir.

Um catálogo é um arquivo JSON em um servidor que aceite downloads parciais
(*HTTP Range*).

### Exemplo mínimo

Salve como `catalogo.json`, na mesma pasta dos arquivos. Os endereços podem ser relativos ao
JSON, como aqui, ou completos, com `https://`:

```json
{
  "files": [
    "meu-app.nro",
    { "url": "0500000000001000.nsp", "size": 1234567890 }
  ]
}
```

`size` é o tamanho em bytes.

### Testar no seu computador

1. Na pasta do `catalogo.json`, com o [Node.js](https://nodejs.org) instalado, rode
   `npx http-server -p 8080`. A pasta fica visível para a sua rede enquanto ele estiver aberto.
2. Descubra o IP do computador, por exemplo `192.168.0.10`. O console precisa estar na mesma rede.
3. No NewBrew, cadastre `http://192.168.0.10:8080/catalogo.json`, trocando pelo seu IP.

### Exemplo com nome, capa e pasta

Ponha o **title ID** (16 dígitos hexadecimais) no nome do arquivo, como em
`0500000000001000.nsp` ou `Meu jogo [0500000000001000][v0].nsp`, e descreva-o em `titledb`. Se o
endereço não termina no nome do arquivo, acrescente-o depois de `#`, como no segundo item:

```json
{
  "files": [
    { "url": "https://exemplo.com/0500000000001000.nsp", "size": 1234567890 },
    { "url": "https://exemplo.com/baixar?id=2#Outro app [0500000000002000][v0].nsp", "size": 987654321 }
  ],
  "directories": [
    "https://exemplo.com/ferramentas.json"
  ],
  "titledb": {
    "0500000000001000": {
      "name": "Meu homebrew",
      "iconUrl": "https://exemplo.com/capa.jpg",
      "version": "1.0.0",
      "genre": "Aventura",
      "publisher": "Minha equipe",
      "region": "BR",
      "releaseDate": 20260214,
      "description": "Texto exibido em Detalhes."
    }
  }
}
```

| Campo | Para que serve |
|---|---|
| `files` | Os arquivos: só o endereço, ou `url` e `size` |
| `directories` | Outros catálogos, que aparecem como pastas |
| `titledb` | Dados de cada title ID; todos os campos são opcionais. `releaseDate` é `AAAAMMDD` |

### Formatos aceitos

O que acontece com cada formato:

| Arquivo | O que o app faz |
|---|---|
| `.nsp`, `.nsz`, `.xci`, `.xcz` | Descompacta enquanto baixa e instala, sem deixar arquivo no cartão |
| `.zip`, `.rar` ou `.7z` com um desses dentro | Baixa, descompacta, instala e exclui o download |
| `.zip`, `.rar` ou `.7z` de homebrew | Baixa e descompacta em `switch/`, na pasta que o arquivo já traz ou em uma com o nome dele |
| `.nro` | Baixa e coloca em uma pasta própria dentro de `switch/` |
| Outros | Só baixa, para `switch/NewBrew/downloads/` |

Arquivos com senha ou divididos em partes não são abertos. Um compactado nunca escreve nas pastas do sistema e do Atmosphère. Se trouxer algo para elas, o
resto é instalado, o app avisa e o arquivo fica no cartão.

Para criptografar um catálogo, veja [`tools/`](tools/README.md).

## Problemas comuns

<details>
<summary><b>"Não foi possível carregar"</b></summary>
<br>

Confira em Ajustes o protocolo, o host e o caminho da loja, e se o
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
make -j$(nproc)
```

O resultado é o `NewBrew.nro`. Os portlibs se instalam uma vez, no terminal MSYS2 do devkitPro:

```sh
pacman -S --needed switch-sdl2 switch-sdl2_ttf switch-sdl2_image switch-sdl2_gfx \
  switch-sdl2_mixer switch-mesa switch-glad switch-glm switch-libdrm_nouveau \
  switch-freetype switch-harfbuzz switch-libwebp switch-libpng switch-libjpeg-turbo \
  switch-bzip2 switch-opusfile switch-curl switch-mbedtls switch-libzstd switch-zlib \
  switch-libarchive
```

## Aviso legal

- O NewBrew é um launcher gratuito e de código aberto. Não apoia nem incentiva a pirataria.
- O projeto não hospeda jogos nem mantém servidores de jogos. As lojas e os catálogos são de
  terceiros, que respondem pelo que disponibilizam.
- As lojas que já vêm na lista estão desativadas e servem de exemplo de cadastro. Ativar essas ou
  cadastrar outras é decisão do usuário final.
- O uso é de responsabilidade de quem instala. Respeite os direitos autorais e as leis do seu país.
- O projeto não tem vínculo com a Nintendo. Nomes, capas e marcas pertencem aos seus donos.
- É titular de direitos? Fale com quem mantém a loja que distribui o arquivo. Se o endereço dela vem
  no app, abra também uma [issue](https://github.com/grouland/NewBrew/issues).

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
