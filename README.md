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

## O que ele faz

- **Homebrews prontos para baixar:** a [Homebrew App Store](https://hb-app.store/switch), de programas gratuitos da comunidade, já vem ativada
- **Suas lojas:** cadastre lojas no formato do Tinfoil ou catálogos em JSON nas abas Jogos, Portados e Homebrews
- **Instala sozinho** NSP, NSZ, XCI, XCZ e NRO, também de dentro de `.zip`, `.rar` e `.7z`
- **Downloads** com fila, progresso e retomada, mesmo depois de fechar o app
- **Instalados:** veja, inicie ou desinstale jogos, ports e homebrews
- **Atualiza a si mesmo** pelo GitHub; a atualização automática é opcional
- **Controle e toque**, em português e inglês

## Instalação

Você precisa de um Switch com Atmosphère e do hbmenu.

1. Baixe o `NewBrew.nro` em [Releases](https://github.com/grouland/NewBrew/releases/latest).
2. Copie para `switch/NewBrew/NewBrew.nro` no cartão SD.
3. Abra pelo hbmenu, de preferência segurando **R** ao iniciar um jogo: pelo Álbum, há menos memória.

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

Em **Ajustes → Lojas → Adicionar loja ou catálogo**, escolha a aba, digite o endereço inteiro em
**Host** e salve com **X**. Se a loja pedir login, preencha usuário e senha: eles ficam no cartão SD, sem
criptografia.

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
  O NewBrew é gratuito e feito nas horas vagas. Se ele é útil para você, pague uma cerveja 🍺<br><br>
  <img src=".github/readme/pix.svg" alt="QR Code Pix para apoiar o NewBrew" width="180"><br>
  <sub>Aponte a câmera do app do seu banco. A doação é opcional e não libera nada a mais.</sub>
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

Usa libnx, Plutonium, SDL2, mbedTLS, libcurl, nlohmann/json, zstd, zlib e libarchive.
Licença [GNU GPL v3.0](LICENSE).
