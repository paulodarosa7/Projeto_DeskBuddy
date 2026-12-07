# DeskBuddy — DHT22 + voz I2S (ESP32-WROOM-32)

Esta versao preserva OLED, olhos, bips, Pomodoro, botoes e painel web com chave. Acrescenta temperatura/umidade, captura de voz e resposta falada: o PC sintetiza a resposta (voz do Windows) e envia o audio ao ESP32, que toca no MAX98357A. A resposta tambem aparece no OLED.

## 1. Montagem (desligue o USB antes de mexer)

| Modulo | Pino | ESP32 |
|---|---|---|
| OLED | SDA / SCL (ou SCK) | D21 / D22 |
| OLED | VDD / GND | 3V3 / GND (confira seu modulo) |
| Buzzer piezo compativel com 3,3 V e baixa corrente | sinal / GND | D4 / GND |
| DHT22 | DATA / VCC / GND | D27 / 3V3 / GND |
| Microfone I2S (pinagem tipo INMP441) | SCK / WS / SD | D26 / D25 / D32 |
| Microfone | VDD / GND / L/R | 3V3 / GND / GND |
| MAX98357A | BCLK / LRC / DIN | D18 / D19 / D23 |
| MAX98357A | VIN / GND | 5V (ou 3V3, conforme sua placa) / GND |
| MAX98357A | SD / GAIN | SD ligado ao 3V3 (amplificador ativo); GAIN sem ligacao (ganho padrao) |

Alto-falante de 4 a 8 ohms ligado entre OUT+ e OUT- do MAX98357A. Use fonte com GND comum com o ESP32.

Se o DHT22 for o sensor avulso de 4 pinos (frente voltada para voce), os pinos sao VCC, DATA, NC, GND, da esquerda para a direita; coloque resistor de 4,7 a 10 kOhm de DATA a 3V3. Em modulo de 3 pinos, siga as inscricoes e confira se ja possui pull-up. Remova o LED amarelo do D26. Nao alimente o microfone com 5 V. O MAX98357A recebe alimentacao de 5 V da placa (confira o datasheet do seu modulo); o alto-falante e separado do buzzer piezo.

## 2. Arduino IDE

- Em Preferencias, URL adicional: https://espressif.github.io/arduino-esp32/package_esp32_index.json
- Gerenciador de Placas: `esp32` by Espressif Systems, serie 3.x. Placa: ESP32 Dev Module.
- Gerenciador de Bibliotecas: Adafruit SSD1306, Adafruit GFX Library, Adafruit BusIO, DHT sensor library by Adafruit, Adafruit Unified Sensor. Aceite as dependencias.
- `ESP_I2S.h`, `Wire`, `WiFi`, `WebServer` e `mbedtls/base64.h` ja acompanham o pacote ESP32; nao instale bibliotecas I2S aleatorias.
- Abra `DeskBuddy/DeskBuddy.ino`. Para usar so USB, mantenha WIFI_PASSWORD vazia. Para usar o painel, preencha a configuracao Wi-Fi localmente; nao compartilhe a senha. Compile e envie.
- **Monitor Serial: 921600 baud**, Nova linha. A velocidade de upload e independente da velocidade do Monitor Serial. O boot ROM ainda pode emitir caracteres ilegíveis a 115200 ao reiniciar; isso e normal.

## 3. Teste o hardware antes de usar voz

Abra o Monitor Serial (sem o agente aberto). Aguarde 3 segundos e envie:

- `oi`: olhos e bips.
- `temp`, `umidade` ou `Como está a temperatura?`: DHT22 no OLED por 8 s e leitura no terminal. Se aparecer sem leitura, revise VCC/GND/DATA e pull-up.
- `mic`: captura local por aproximadamente 4 segundos, sem transmitir nem salvar o audio. Fale perto do microfone e veja RMS/pico no OLED e no terminal. Repita em silencio: os valores devem variar. Zero constante, nivel fixo ou saturacao indicam que e preciso conferir ligacoes/canal/ganho. O ajuste inicial `GANHO_MIC_SHIFT = 12` pode ser aumentado (menos ganho) ou diminuido (mais ganho).
- `teste`: Pomodoro 10 + 5 segundos.
- `?`: ajuda.

## 4. Agente de voz no PC Windows (USB)

1. Instale Python 3.12 de 64 bits com o launcher `py`.
2. Na pasta `Agente_PC`, execute `instalar_windows.cmd`. Instala psutil, pyserial, pywin32 e Vosk no ambiente `.venv`.
3. Baixe o modelo de portugues do Vosk: https://alphacephei.com/vosk/models/vosk-model-small-pt-0.3.zip (cerca de 31 MB).
4. Extraia a pasta `vosk-model-small-pt-0.3` dentro de `Agente_PC/modelos/`. O caminho deve conter, por exemplo, `Agente_PC/modelos/vosk-model-small-pt-0.3/am/` e `conf/`, sem uma pasta extra repetida.
5. Feche o Monitor Serial e execute `iniciar_usb.cmd`. Escolha a COM do ESP32. Aguarde a mensagem de voz pronta. Se o modelo estiver ausente, o agente ainda envia metricas, mas nao habilita a voz.
6. Segure BOOT por 1 segundo, solte quando aparecer `Ouvindo...` e fale dentro de 8 segundos: **Como esta a temperatura?**. O agente transcreve localmente e envia o comando `ambiente` de volta. A OLED mostra temperatura e umidade.
7. Experimental: a escuta da palavra "Zé" (ou "José") fica desligada por padrao. Se a pergunta vier na mesma frase, como "Zé, como está a temperatura?", o agente responde direto (se a frase couber no trecho de 2 s); se você só disser "Zé", a captura de 8 s abre e a pergunta vem depois. Para testar, rode o agente com `--escuta` e diga "Zé" seguido da pergunta. Ela reabre o microfone a cada 2 s e pode interferir no BOOT. Palavras curtas como "Zé" podem ser confundidas por reconhecimento; confira no terminal a linha `Escuta:` para ver o que foi ouvido.

Frases adicionais: `Qual e a umidade?`, `Como esta meu computador?`, `Iniciar Pomodoro`, `Pausar Pomodoro`, `Continuar Pomodoro`, `Cancelar Pomodoro`, `Boa noite`, `Oi Buddy`, `Modo silencioso`. Comandos de controle (acima) sao intencoes predefinidas e executam localmente. A voz falada usa o Piper (voz masculina `pt_BR-faber-medium`, em `Agente_PC\piper\`), com a voz do Windows como reserva. Para trocar a voz do Windows, use `DESKBUDDY_VOZ`. Qualquer outra fala reconhecida e enviada como TEXTO ao Claude pelo Claude Code instalado no PC (`claude -p`, modelo `claude-haiku-5-5`, usando sua conta Pro), e a resposta aparece no OLED e e falada. O audio nao e enviado nem gravado. Para usar a API paga em vez disso, defina `DESKBUDDY_BACKEND=api` e a variavel `ANTHROPIC_API_KEY` (nunca no codigo). O modelo pequeno do Vosk pode errar frases; teste a transcricao no terminal. Nao executa shell, aplicativos ou comandos arbitrarios vindos da resposta.

Apps por voz: "abrir o bloco de notas", "abrir calculadora", "abrir paint", "abrir explorador", "abrir navegador". Lista fixa em `voz.py` (`APPS`); a fala nunca vira comando livre.

Expressoes: feliz, triste e tonto voltam ao normal 3 s depois de cada reacao (botao ou comando); o sono nao. Quando o Claude nao entende ou falha, o Buddy mostra rosto confuso. Apos 1 minuto sem interacao (voz ou BOOT), ele dorme; voz ou BOOT o acordam.

BOOT curto: 1 clique carinho, 2 triste, 3 tonto. Pressione apenas depois da placa iniciar (BOOT e pino de strapping).

## 5. Rede, metricas e limitacoes

O agente USB atualiza as metricas sem abrir automaticamente a tela de PC, para nao interromper as respostas de voz. O agente HTTP anterior continua disponivel (`iniciar_windows.cmd`) para telemetria pela rede. O painel local ganhou dados do ambiente e o botao Mostrar no OLED; a voz requer o agente USB. Durante a captura, a placa reserva cerca de 4 segundos ao I2S; o painel pode demorar a responder e alertas do Pomodoro podem atrasar, mas o timer contabiliza o tempo decorrido. Nao exponha o painel HTTP a internet. Consulte `ip` e `chave` no Monitor Serial, nunca compartilhe a chave.

Se a captura USB ficar incompleta, teste outro cabo USB de dados, porta e conversor USB-UART. Esta versao usa 921600 baud para comportar os blocos de audio PCM em Base64. Se precisar reduzir a taxa, adapte o protocolo de audio e altere os dois lados juntos, nao apenas o Monitor Serial. Para voz mais natural e respostas faladas no futuro, podemos integrar o MAX98357A.

## 6. Validacao

Os 5 testes de telemetria originais e 3 testes novos de interpretacao/enquadramento de audio passaram. O firmware nao foi compilado no ambiente de preparacao, porque o toolchain Arduino-ESP32 nao estava instalado. Captura, ganho, reconhecimento Vosk e montagem ainda precisam ser validados na placa real e no Windows.
