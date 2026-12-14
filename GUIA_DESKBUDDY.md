# Guia do DeskBuddy: como tudo funciona

Este guia explica o projeto por dentro, etapa por etapa: a arquitetura, o áudio, o Claude, o ruído, os olhos, o Wi-Fi, o Vosk, o Piper e o µ-law. Ele foi escrito a partir da leitura de `DeskBuddy/DeskBuddy.ino` e dos módulos de `Agente_PC/`.

## Sumário

1. [Visão geral](#1-visão-geral)
2. [Como o áudio vira entendimento](#2-como-o-áudio-vira-entendimento)
3. [Tratamento de ruído](#3-tratamento-de-ruído)
4. [Integração com o Claude](#4-integração-com-o-claude)
5. [A resposta volta falada](#5-a-resposta-volta-falada)
6. [Olhos e expressões](#6-olhos-e-expressões)
7. [Palavra de chamada "Zé"](#7-palavra-de-chamada-zé-experimental-desligada)
8. [O papel do Wi-Fi](#8-o-papel-do-wi-fi-opcional)
9. [Mapa de comandos e um ciclo completo](#9-mapa-de-comandos-e-um-ciclo-completo)
10. [Vosk (fala para texto)](#10-vosk-fala-para-texto)
11. [Piper (texto para fala)](#11-piper-texto-para-fala)
12. [µ-law (compressão do áudio)](#12-µ-law-compressão-do-áudio)
13. [Observações sobre o código](#13-observações-sobre-o-código)
14. [Mapa dos arquivos](#14-mapa-dos-arquivos)

---

## 1. Visão geral

O projeto tem **duas metades ligadas por um cabo USB**:

- **ESP32** (`DeskBuddy.ino`): a parte física. Cuida dos olhos (OLED), do microfone, do alto-falante, do sensor de temperatura e do botão.
- **Python no PC** (`Agente_PC/`): a parte inteligente. Reconhece a fala, chama o Claude e gera a voz.

```
        ┌───────────────────── ESP32 (DeskBuddy.ino) ─────────────────────┐
        │  Mic INMP441 ──I2S──►┐                      ┌──I2C──► OLED     │
        │  Botão BOOT ────────►│   loop() cooperativo │         (olhos)  │
        │  DHT22 ─────────────►│   sem delays longos  │                  │
        │  MAX98357A ◄──I2S────┘                      │                  │
        │      ▲ alto-falante                         └─ Wi-Fi (OPCIONAL) │
        └──────┼──────────────────────────────────────────┬──────────────┘
               │            CABO USB (serial 921600 baud)  │ painel web
               │            linhas de TEXTO ASCII          │ (só rede local)
        ┌──────▼───────────────────────────────────────────▼──────────────┐
        │                PC Windows: agente_usb.py                         │
        │  voz.py ─► Vosk (fala→texto, offline)                            │
        │  claude_resposta.py ─► `claude -p` (Haiku) ─► INTERNET           │
        │  fala_local.py ─► Piper (texto→fala, offline)                    │
        │  gmail_resumo.py ─► Gmail API (opcional)                         │
        │  agente_buddy.py ─► CPU/RAM/temperatura do PC                    │
        └──────────────────────────────────────────────────────────────────┘
```

### Respostas diretas sobre o transporte

| Pergunta | Resposta |
|---|---|
| Como os dados vão do ESP ao PC? | **USB**, porta serial (UART) a **921600 baud**, em linhas de texto |
| Precisa de Wi-Fi no ESP? | **Não** para voz, olhos, Pomodoro e Claude. Só o painel web usa Wi-Fi |
| Bluetooth? | **Não é usado** em lugar nenhum |
| Quem fala com o Claude? | **Só o Python no PC.** O ESP32 nunca vê a internet nem o Claude |
| Precisa de internet? | Só o PC, e só para o Claude (e Gmail). Vosk e Piper rodam offline |

Com `WIFI_SSID` vazio, o firmware faz `WiFi.mode(WIFI_OFF)` e o rádio fica desligado. Esse é o estado atual do arquivo.

---

## 2. Como o áudio vira entendimento

O áudio **não vai ao Claude**. Ele é transformado em texto no PC, e só o texto segue adiante. Os dados trafegam como **bytes dentro de linhas de texto em Base64**, não como arquivos nem faixas.

```
 VOCÊ FALA
    │
    ▼
 Mic INMP441 (digital, I2S)  16.000 amostras/s, 32 bits, estéreo (usa só o canal esquerdo)
    │  firmware, bloco de 320 amostras = 20 ms
    ▼
 valor = amostra >> 13            (reduz de 24 para ~16 bits = ganho fixo)
 filtro passa-alta de DC          y = x − x[n-1] + (255/256)·y[n-1]
 clamp em ±32767                  (evita estouro)
    │
    ▼
 320 amostras × 2 bytes = 640 bytes (PCM 16 bits)
    │  Base64 (mbedtls)  →  856 caracteres
    ▼
 "@AUDIO 17 AbCd...\n"            ← uma linha por bloco, numerada
    │
    ══════════ USB serial 921600 baud ══════════
    │
    ▼  PC: classe Captura (voz.py)
 valida: número sequencial, tamanho do Base64, tamanho do PCM, total de blocos
 qualquer falha ⇒ descarta TUDO (não transcreve áudio quebrado)
    │
    ▼  junta 400 blocos = 8 s = 256 KB de PCM
 Vosk (modelo pt-BR "small", offline)  →  "como esta a temperatura"
```

### Protocolo da captura

Na ordem em que as linhas passam pelo cabo:

```
ESP → PC   @VOICE_BEGIN 16000 400
ESP → PC   @AUDIO 0 <base64>
           ... (400 vezes) ...
ESP → PC   @AUDIO 399 <base64>
ESP → PC   @VOICE_END 400        ← o PC confere se a contagem bate
```

- **Gatilho:** segurar o botão BOOT por 1 s (`lerBotaoBuddy`). Opcionalmente, a palavra "Zé" (seção 7).
- **Largura de banda:** cerca de 43 KB/s de áudio em Base64 (868 bytes a cada 20 ms), contra uns 92 KB/s que 921600 baud comporta. Reduzir o baud exige mudar os dois lados.
- **Durante a captura**, o loop do ESP fica dedicado ao I2S (`if (capturandoMic) { capturarBlocoMic(); return; }`). OLED, Wi-Fi e Pomodoro esperam. O Pomodoro recupera o tempo depois, porque usa subtração de `millis()`.
- **Privacidade:** o áudio fica só em memória e é descartado depois. O que sai do PC é só o texto reconhecido.

---

## 3. Tratamento de ruído

Não existe supressão de ruído de verdade neste projeto. O que existe é só o seguinte:

| Técnica | Onde | O que faz |
|---|---|---|
| **Microfone digital** (INMP441) | hardware | Converte para digital dentro do chip, então não capta o ruído elétrico que um mic analógico captaria no fio |
| **Filtro passa-alta de DC** | `DeskBuddy.ino:771` | Remove o deslocamento constante (offset) do mic. Não remove ruído de ambiente |
| **Descartar 8 blocos iniciais** (160 ms) | `DESCARTAR_BLOCOS` | Ignora o "estalo" de estabilização do I2S. O filtro de DC vai aquecendo nesse período |
| **Ganho fixo e clamp** | `GANHO_MIC_SHIFT = 13` | Era 16x e saturava com o mic perto do alto-falante, então caiu para 8x |
| **Nunca ouvir e falar ao mesmo tempo** | `podeTocarFalante()` | Evita eco, porque o alto-falante e o mic ficam perto |
| **Robustez do Vosk** | modelo Kaldi | Os modelos usam normalização de características (`online_cmvn.conf`), o que ajuda um pouco com volume e ruído constante |
| **Silêncio ⇒ encerra** | `vozfim` | Se o Vosk não reconhece nada, a conversa termina sem tentar adivinhar |

**Faltam:** supressão espectral, noise gate, AGC e detecção de atividade de voz (VAD). Em ambiente com ruído ou TV ligada, o reconhecimento vai errar. O README admite: "O modelo pequeno do Vosk pode errar frases".

As validações de sequência e tamanho da classe `Captura` protegem contra **corrupção do cabo**, não contra ruído acústico.

---

## 4. Integração com o Claude

Acontece só em `claude_resposta.py`, e é um **processo filho do Python**:

```
agente_usb.py ──► perguntar(texto)
                     │
                     ├─ padrão ("cli"):  subprocess.run([
                     │       "claude", "-p",
                     │       "--model", "claude-haiku-5-5",
                     │       "--tools", "",              ← desliga terminal, web e arquivos
                     │       "--system-prompt", INSTRUCOES ])
                     │     a pergunta entra pela STDIN; a resposta sai pela STDOUT
                     │     usa o login da sua conta Pro (sem chave de API)
                     │
                     └─ DESKBUDDY_BACKEND=api: POST https://api.anthropic.com/v1/messages
                           header x-api-key = variável ANTHROPIC_API_KEY (paga por uso)
```

- **Prompt de sistema:** manda responder em português do Brasil, em texto simples, sem markdown, com no máximo duas frases e 120 caracteres.
- **Sem histórico:** cada pergunta é independente. O Claude não lembra da frase anterior, embora o microfone reabra para a conversa continuar.
- **Limites:** timeout de 60 s no CLI e 15 s na API. A resposta é cortada em 400 caracteres para a fala e em 120 para o OLED.
- **Segurança:** `--tools ""` impede que o Claude execute algo no seu PC. Nenhum texto da resposta vira comando.

### Quando o Claude NÃO é chamado

Em `processar_texto` e no tratamento de `@VOICE_END`, a ordem de decisão é:

```
texto reconhecido
  ├─ "abrir calculadora"...  → lista fixa APPS (notepad, calc, paint, explorer, edge)
  ├─ "que horas são"/"data"   → relógio do PC
  ├─ comando fixo (interpretar) → pomodoro, oi, feliz, mudo, ambiente...
  │      ├─ "pc"     → resumo de CPU/RAM/temperatura
  │      └─ "email"  → Gmail (só leitura, só cabeçalhos "From")
  └─ qualquer outra coisa → Claude
```

Isso economiza tempo e dinheiro, e dá segurança: só frases da lista executam ações.

---

## 5. A resposta volta falada

```
texto do Claude
   │  Piper (voz pt_BR-faber-medium, offline) gera 22,05 kHz
   │  reamostra para 16 kHz mono (numpy.interp)
   │  se o Piper falhar → voz do Windows (PowerShell + System.Speech)
   ▼
 PCM 16 bits ──► compressão µ-law (G.711): 2 bytes → 1 byte por amostra
   ▼
 quadros de 320 bytes (20 ms) → Base64 → "@SPEAK_AUDIO <b64>"
   ▼
 enviados em TEMPO REAL (o PC dorme 20 ms entre quadros, com 5 de antecipação)
   ══════ USB ══════
   ▼
 ESP32: decodifica Base64 → µ-law→PCM → falante.write() → I2S → MAX98357A → alto-falante
```

- **Por que µ-law?** Metade dos bytes: cerca de 21 KB/s em vez de 43 KB/s (já com Base64).
- **Por que em tempo real?** O ESP só tem 8 KB de buffer serial (`setRxBufferSize(8192)`). Mandar tudo de uma vez estouraria o buffer.
- **No OLED:** em paralelo, o PC manda `vozresp <texto sem acento, ≤120 chars>`. O texto é sem acento porque a fonte da Adafruit GFX é ASCII.

---

## 6. Olhos e expressões

Nada de imagens ou bitmaps. Os olhos são **desenhados por código**, em tempo real, na tela OLED SSD1306 de 128×64 (I2C, pinos 21 e 22), com as primitivas da Adafruit GFX. A função é `desenharOlhos()`.

```
 NORMAL            FELIZ            TRISTE           TONTO            SONO
 ╭──────╮ ╭──────╮    ╱╲    ╱╲        ╲      ╱        ╲╱    ╲╱         ▬▬▬▬   ▬▬▬▬    z Z
 │      │ │      │   ╱  ╲  ╱  ╲        ╲╲  ╱╱         ╱╲    ╱╲
 │      │ │      │                      ●  (lágrima)
 ╰──────╯ ╰──────╯
 fillRoundRect     2 linhas em "^"   linhas inclinadas   2 linhas       barra fina de
 30×32 raio 8      (3 px de espessura) em sentidos         cruzadas = X   3 px (olho fechado)
                                       opostos por olho
```

- **Olho normal:** retângulo arredondado de 30×32 px. Dois olhos, com 16 px entre eles.
- **Olhar para os lados:** `xInicial` soma `POSICOES_OLHAR = {0, -10, 0, 10}` e muda a cada 1,8 s.
- **Piscar:** a cada 3,5 s, `olhosFechados = true` por 160 ms, e o olho vira uma barra de 3 px. O sono usa o mesmo desenho, mas permanente.
- **Triste:** cada olho é uma linha inclinada, com sentidos invertidos entre esquerdo e direito. Há uma pequena lágrima no olho direito.
- **Sonolento:** uma "pálpebra" preta (`fillRect` preto) cobre o topo do olho, mais o texto "zZ".
- **Boca:** só aparece nas brincadeiras. O sorriso é uma parábola calculada pixel a pixel (`y = 52 + dx²/18`). O assobio e o bocejo são círculos.

### A máquina de estados

```
          BOOT 1 clique / vozresp / Pomodoro termina
 NORMAL ───────────────────────────────────────► FELIZ ─┐
   ▲  ▲        BOOT 2 cliques ──────────────► TRISTE ───┤ voltam a NORMAL
   │  └────── BOOT 3 cliques / "tonto" ─────► TONTO ────┘ após 3 s
   │
   │ 20 s sem interação → brincadeira aleatória (esconder, sorriso, assobio,
   │                       olhar de lado, pulinho), a cada 8–16 s
   │ 45 s → sonolento (pálpebra + "zZ" + bocejo)
   └─ 60 s → SONO (não volta sozinho; voz ou BOOT acordam)
```

Quando o Claude não entende ou falha, aparece o **rosto confuso**, que reaproveita o desenho "tonto" por 1,8 s.

### Por que a tela não pisca

A variável `telaSuja` evita redesenhar à toa: só se redesenha quando algo mudou. Isso também é essencial porque **o OLED não é desenhado com o I2S ativo**, já que a transferência I2C pode corromper a tela. Por isso as animações pausam durante a captura.

O painel web tem uma cópia dos olhos em CSS (`.eyes[data-emotion=...]`), com o mesmo vocabulário de expressões.

---

## 7. Palavra de chamada "Zé" (experimental, desligada)

Com `--escuta`, o ESP grava trechos de **2 s** (100 blocos), um atrás do outro, e manda `@ESCUTA_BEGIN/END`. O Python transcreve cada trecho. Se encontra "ze" ou "jose", pega o que vem depois e responde direto, ou abre a captura de 8 s.

Vem desligada porque o ESP reabre o I2S a cada 2 s, o que atrapalha o botão BOOT.

---

## 8. O papel do Wi-Fi (opcional)

O ESP sobe um servidor HTTP **só na sua rede local**, com 5 rotas:

| Rota | Função |
|---|---|
| `GET /` | Página do painel (HTML embutido no firmware, sem CDN) |
| `GET /api/status` | Estado do Buddy |
| `POST /api/command` | Pomodoro e expressões |
| `POST /api/texto` | Você digita uma pergunta no navegador |
| `POST /api/pc` | O modo antigo, em que o PC envia métricas por HTTP |

A autenticação é por uma **chave de 32 hexadecimais** gerada com `esp_random()` a cada boot. Você a vê com o comando `chave` na Serial e a cola no painel.

Mesmo o texto digitado no painel **passa pelo USB**: o ESP recebe pelo Wi-Fi, escreve `@TEXTO ...` na serial, o Python processa e a resposta volta pelo USB. Por isso o painel de texto exige o agente USB aberto.

Há dois agentes Python:

- `agente_usb.py` (atual): faz tudo por USB.
- `agente_buddy.py` (antigo, HTTP): só envia CPU e RAM por Wi-Fi.

---

## 9. Mapa de comandos e um ciclo completo

**PC → ESP** (linhas terminadas em `\n`):

- `agente_voz` a cada 3 s: heartbeat. O firmware recusa a voz se ficar 10 s sem ele.
- `usb cpu ram usada total [temp]` a cada 2 s: métricas do PC.
- `voz`: reabre o mic para continuar a conversa.
- `vozresp <texto>`, `vozcmd <comando>` e `vozfim`: as três respostas possíveis.
- `@SPEAK_BEGIN`, `@SPEAK_AUDIO <b64>` e `@SPEAK_END`: áudio da resposta.

**ESP → PC:** `@VOICE_*`, `@AUDIO`, `@TEXTO`, `@AMBIENTE t h` e mensagens de log.

### Um ciclo completo: "Como está a temperatura?"

```
1. Segura BOOT 1s  → ESP: OLED "ouvindo", I2S abre, manda @VOICE_BEGIN + 400 @AUDIO
2. PC: Captura valida → Vosk → "como esta a temperatura"
3. interpretar() → "ambiente"  (comando local, Claude NÃO é chamado)
4. PC → ESP: "vozcmd ambiente"  → ESP lê o DHT22 → manda "@AMBIENTE 24.5 60"
5. PC: monta frase → Piper → µ-law → @SPEAK_AUDIO × N → alto-falante fala
6. PC: espera 1,2 s → manda "voz" → mic reabre (silêncio encerra com "vozfim")
```

Para uma pergunta livre, como "por que o céu é azul?", o passo 3 cai em `perguntar()` → `claude -p` → `vozresp` (OLED + olhos felizes) + fala.

---

## 10. Vosk (fala para texto)

O Vosk é uma biblioteca em cima do **Kaldi**, um motor clássico de reconhecimento de voz. Ele **não é uma rede neural gigante** como as de ditado do celular. É um sistema em etapas, e por isso o modelo "small" tem só uns 31 MB.

Os arquivos em `modelos/vosk-model-small-pt-0.3/` são exatamente as peças dessas etapas:

```
 PCM 16 kHz (seus 256 KB de áudio)
    │
    ▼ 1) EXTRAÇÃO DE CARACTERÍSTICAS            mfcc.conf, ivector/
    │    a cada ~10 ms, resume um pedacinho do som em ~13 números (MFCC):
    │    "qual é o formato do espectro agora". O ivector tenta
    │    descrever quem está falando (timbre), para adaptar o modelo.
    ▼
    ▼ 2) MODELO ACÚSTICO                        final.mdl
    │    rede neural pequena: dado o espectro, qual a probabilidade
    │    de ser cada fonema ("a", "k", "s"...)?  (lista em phones.txt)
    ▼
    ▼ 3) DICIONÁRIO + GRAMÁTICA (grafos)        HCLr.fst, Gr.fst
    │    HCLr: como fonemas formam palavras
    │    Gr:   quais palavras costumam seguir quais (modelo de linguagem)
    ▼
    ▼ 4) BUSCA (decodificação)
         procura o caminho de maior probabilidade pelos grafos
         → "como esta a temperatura"
```

O Vosk não "entende" nada. Ele escolhe a sequência de palavras **mais provável** dentro do vocabulário que conhece.

### Como o código usa o Vosk

Em `voz.py`, a função `transcrever`:

```python
rec = KaldiRecognizer(modelo, 16000)           # 16000 = taxa do seu mic
for i in range(0, len(pcm), 8000):             # fatias de 8000 bytes (0,25 s)
    if rec.AcceptWaveform(pcm[i:i+8000]):      # True quando detecta pausa/fim de frase
        partes.append(json.loads(rec.Result())["text"])
partes.append(json.loads(rec.FinalResult())["text"])   # o que sobrou
```

- Ele recebe o áudio **em pedaços**, como streaming. Quando percebe uma pausa, fecha uma frase.
- O resultado vem em JSON. O código só pega o campo `"text"` e junta as frases.
- O texto sai **sem pontuação, sem maiúsculas e às vezes com acento errado**. Por isso `normalizar()` tira acentos e símbolos antes de comparar com `COMANDOS`.
- O modelo é carregado **uma vez** no início (`carregar_modelo`), porque ler os arquivos leva alguns segundos. Depois cada transcrição é rápida.

### Por que ele erra

O modelo "small" tem vocabulário e gramática reduzidos:

- Palavras raras ou nomes próprios viram palavras parecidas.
- "Zé" é difícil: é curta e o modelo costuma ouvir "josé". Por isso `PALAVRAS_CHAMADA` aceita as duas formas.
- Ruído e eco pioram tudo, porque o decodificador procura a melhor hipótese mesmo em cima de som ruim. Como o código não filtra ruído, o Vosk recebe o áudio cru.

Existe um modelo grande de português, mais preciso, mas que pesa gigabytes e exige mais memória.

---

## 11. Piper (texto para fala)

O Piper é um sintetizador **neural**. Um modelo treinado com horas de gravações de uma pessoa aprende a gerar a voz dela a partir de texto. A arquitetura é a **VITS**, e o modelo roda no formato **ONNX**, executado pelo `onnxruntime`.

```
 "Temperatura de 24,5 graus."
    │
    ▼ 1) FONEMIZAÇÃO                          espeak-ng (espeak-ng-data/pt_dict)
    │    texto → fonemas: "t e m p e ɾ a t u ɾ a  d ʒ i ..."
    │    (o espeak-ng sabe regras de pronúncia do português)
    ▼
    ▼ 2) MODELO NEURAL                        voces/pt_BR-faber-medium.onnx
    │    fonemas → onda de áudio (22.050 amostras por segundo)
    │    o .onnx.json guarda a taxa, o mapa de fonemas e parâmetros
    ▼
    ▼ 3) SEU CÓDIGO (fala_local.py)
         reamostra 22,05 kHz → 16 kHz (numpy.interp)
         → µ-law → quadros de 20 ms → USB → ESP32
```

- **"faber-medium":** `faber` é a voz (masculina) e `medium` é o tamanho do modelo, entre `low` (rápido, mais robótico) e `high`.
- A síntese é bem mais natural que a voz do Windows, que é o plano B (`System.Speech`, via PowerShell).

### Como o código usa o Piper

```python
_voz_piper = PiperVoice.load("...pt_BR-faber-medium.onnx")   # carrega 1 vez e guarda
_voz_piper.synthesize_wav(texto, w)                          # gera um WAV na memória
```

Depois ele lê o WAV, converte para `int16` com numpy e reamostra. A reamostragem usa **interpolação linear**, que é simples e suficiente para voz.

Em `sintetizar()`: se o arquivo `.onnx` existe, tenta o Piper. Se qualquer erro acontecer, imprime "Piper indisponivel" e usa a voz do Windows.

### Detalhes

- O Piper **gera o áudio inteiro antes de mandar**. Só depois começa a enviar os quadros ao ESP32. Por isso existe um atraso entre o texto aparecer no OLED e a fala começar.
- O primeiro uso é mais lento (carrega o modelo), e os seguintes são rápidos.
- No código, o Piper é usado **como biblioteca Python** (`PiperVoice`). O `piper.exe` e as DLLs da pasta não são chamados em nenhum ponto lido. Além disso, `requirements.txt` não lista `piper-tts` nem `numpy`. Se a voz do Piper não sair e a do Windows assumir, confira isso primeiro: o terminal mostra "Piper indisponivel" com o motivo.

### Comparação Vosk × Piper

| | Vosk | Piper |
|---|---|---|
| Direção | áudio → texto | texto → áudio |
| Base | Kaldi (modelo acústico + grafos) | VITS neural em ONNX |
| Arquivo principal | `final.mdl` + grafos `.fst` | `pt_BR-faber-medium.onnx` |
| Taxa de áudio | 16 kHz (igual ao mic) | 22,05 kHz (reamostrado para 16 kHz) |
| Tamanho | ~31 MB | dezenas de MB |
| Fraqueza | ruído, nomes, frases fora do vocabulário | pronúncia de siglas e palavras estrangeiras |
| Quando falha | texto vazio ou errado | cai na voz do Windows |

Os dois são **independentes do ESP32**. O ESP só captura bytes e toca bytes. Dá para trocar o Vosk por outro reconhecedor, ou o Piper por outra voz, sem mexer no firmware, desde que o PC continue entregando PCM de 16 kHz na entrada e áudio de 16 kHz na saída.

---

## 12. µ-law (compressão do áudio)

O µ-law (padrão G.711, o mesmo do telefone) transforma cada amostra de **16 bits em 8 bits**. Isso corta pela metade os bytes que vão pelo cabo USB, com perda pequena de qualidade, porque aproveita um fato sobre o ouvido humano.

### A ideia

O ouvido percebe volume de forma **logarítmica**: num som baixo, uma diferença minúscula é audível; num som alto, uma diferença grande passa despercebida. Então não precisamos da mesma precisão em todos os volumes:

```
 PCM linear 16 bits: degraus IGUAIS em toda a escala
 0 ─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─ 32767
    (precisão desperdiçada nos sons altos)

 µ-law 8 bits: degraus PEQUENOS perto do zero, GRANDES nos extremos
 0 ┼┼┼┼┼┼┼┼┼┼ ┼ ┼ ┼ ┼  ┼  ┼  ┼   ┼   ┼    ┼     ┼        32767
    (precisão onde o ouvido nota, economia onde não nota)
```

### O formato do byte

```
   bit:  7      6 5 4       3 2 1 0
        ┌────┬──────────┬───────────┐
        │sinal│ expoente │ mantissa  │      (depois tudo é invertido com ~)
        │ 1bit│  3 bits  │  4 bits   │
        └────┴──────────┴───────────┘
```

- **Sinal:** positivo ou negativo.
- **Expoente (0 a 7):** "qual faixa de volume". São 8 faixas, cada uma com o dobro do tamanho da anterior.
- **Mantissa (0 a 15):** "onde dentro da faixa". São 16 posições por faixa.

É um **número em ponto flutuante minúsculo**: o expoente diz a ordem de grandeza e a mantissa dá os dígitos mais significativos.

### O algoritmo, passo a passo

Função `_ulaw_amostra` em `fala_local.py`:

```python
sinal = 0x80 if s < 0 else 0          # 1) guarda o sinal
s = min(abs(s), 32635) + 132          # 2) valor absoluto, limita, soma "bias" 132
expoente = 7; mascara = 0x4000        # 3) acha o bit 1 mais alto:
while expoente > 0 and not (s & mascara):
    expoente -= 1; mascara >>= 1
mantissa = (s >> (expoente + 3)) & 0x0F   # 4) pega os 4 bits logo abaixo dele
return ~(sinal | (expoente << 4) | mantissa) & 0xFF   # 5) monta e inverte
```

- **Passo 2:** o limite 32635 evita estourar o campo. O `+132` (0x84) é o *bias* do padrão e faz as faixas se encaixarem.
- **Passo 3:** achar o bit mais alto equivale a calcular o logaritmo na base 2. Esse é o "log" do µ-law.
- **Passo 4:** descarta os bits menos significativos. Essa é a **perda de informação**.
- **Passo 5:** o `~` inverte os bits. É uma convenção histórica da telefonia, sem efeito sobre a qualidade.

### Exemplos numéricos

| Amostra original | s + 132 | Expoente | Mantissa | Byte | Decodificado | Erro |
|---|---|---|---|---|---|---|
| **0** (silêncio) | 132 | 0 | 0 | `0xFF` | 0 | 0 |
| **100** (som baixo) | 232 | 0 | 13 | `0xF2` | 104 | 4 (4%) |
| **1000** | 1132 | 3 | 1 | `0xCE` | 988 | 12 (1,2%) |
| **20000** (som alto) | 20132 | 7 | 3 | `0x8C` | 19836 | 164 (0,8%) |

O erro **absoluto** cresce de 4 para 164, mas o erro **relativo** fica em torno de 1%. Isso é o que importa para o ouvido. Os degraus por faixa são:

| Faixa (expoente) | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---|---|---|---|---|---|---|---|
| Tamanho do degrau | 8 | 16 | 32 | 64 | 128 | 256 | 512 | 1024 |

O zero vira `0xFF`. Por isso, em `quadros()`, o último pedaço é preenchido com `b"\xff"`: é silêncio de verdade, sem "estalo".

### A volta no ESP32

A função `ulawParaPcm` do firmware desfaz a conta:

```c
u = ~u;                              // desfaz a inversão
t = ((u & 0x0F) << 3) + 0x84;        // mantissa×8 + bias
t <<= (u & 0x70) >> 4;               // desloca pelo expoente (multiplica por 2^expoente)
return (u & 0x80) ? (0x84 - t) : (t - 0x84);   // tira o bias e aplica o sinal
```

Ela reconstrói um valor **aproximado** do original. Os bits descartados na mantissa não voltam, e é por isso que o µ-law é compressão com perda.

### O ganho no projeto

| | PCM 16 bits | µ-law 8 bits |
|---|---|---|
| Bytes por amostra | 2 | **1** |
| Taxa a 16 kHz | 32 KB/s | **16 KB/s** |
| Quadro de 20 ms | 640 bytes | **320 bytes** |
| Com Base64 (+33%) | ~43 KB/s | **~21 KB/s** |
| Qualidade | referência | similar a cerca de 13 bits lineares |

Cabe com folga nos ~92 KB/s do cabo a 921600 baud. A qualidade é a de uma ligação telefônica boa, o que serve para voz num alto-falante pequeno. Para música seria fraco.

O caminho **inverso**, do microfone para o PC, **não usa µ-law**: o áudio do mic segue em PCM de 16 bits, porque o Vosk precisa dele com a melhor qualidade possível.

---

## 13. Observações sobre o código

- O `LEIA_PRIMEIRO.md` está **desatualizado** em alguns pontos: cita ganho `12` e captura de 4 s, mas o código usa `13` e 8 s (`BLOCOS = 400`).
- O buzzer do pino D4 virou código morto. Os bips agora saem pelo MAX98357A (`iniciarFala` gera onda quadrada). Esse caminho **bloqueia por cerca de 1 s** enquanto toca.
- O firmware tem um aviso no topo: "Arquivo privado: contém a senha do Wi-Fi". Hoje o SSID está vazio, mas não preencha a senha se for publicar o repositório.
- O README diz que o firmware **não foi compilado** no ambiente de preparação. Se algo não funcionar, comece conferindo isso.
- Um comentário em `setup()` diz que "a fala envia ~43 KB/s". Esse número é o da conta **sem** µ-law; com ele são ~21 KB/s. O comentário provavelmente é anterior à compressão.
- Não há memória de conversa no Claude: cada pergunta é independente.

---

## 14. Mapa dos arquivos

| Arquivo | Papel |
|---|---|
| `DeskBuddy/DeskBuddy.ino` | Firmware inteiro: olhos, Pomodoro, mic, alto-falante, DHT22, botão, Wi-Fi e painel |
| `Agente_PC/agente_usb.py` | Agente principal: lê a serial, orquestra voz, Claude, fala e métricas |
| `Agente_PC/voz.py` | Protocolo de captura (`Captura`), comandos fixos, apps, hora, palavra "Zé", `transcrever` (Vosk) |
| `Agente_PC/claude_resposta.py` | Chamada ao Claude (CLI ou API) e sanitização para o OLED |
| `Agente_PC/fala_local.py` | Síntese (Piper ou Windows), µ-law e envio dos quadros de áudio |
| `Agente_PC/gmail_resumo.py` | Resumo dos e-mails não lidos (Gmail API, só leitura) |
| `Agente_PC/agente_buddy.py` | Coleta CPU, RAM e temperatura; modo antigo por HTTP |
| `Agente_PC/modelos/` | Modelo Vosk em português |
| `Agente_PC/piper/` | Voz do Piper (`pt_BR-faber-medium.onnx`) e arquivos de apoio |
| `Agente_PC/test_*.py` | Testes dos módulos acima |
| `Agente_PC/*.cmd` | Instalação e inicialização no Windows |
| `LEIA_PRIMEIRO.md` | Montagem, pinagem, instalação e uso |
