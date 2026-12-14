// DeskBuddy | ESP32-WROOM-32 | Serial 921600 | OLED GM009605
// DHT22 + microfone I2S RX + MAX98357A I2S TX (fala da resposta do Claude).
// Arquivo privado: contem a senha do Wi-Fi. Nao publique.
#include <Arduino.h>
#include <atomic>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DHT.h>
#include <ESP_I2S.h>
#include <mbedtls/base64.h>
#include <math.h>
#include <esp_random.h>
#include <stdio.h>
#include <stdint.h>

// Preencha SOMENTE no seu computador. Nunca publique este arquivo com senhas.
// SSID vazio desativa a rede: olhos, bips e timer continuam pela Serial.
// Use uma rede pessoal de 2,4 GHz; esta etapa nao trata Wi-Fi corporativo/EAP.
constexpr char WIFI_SSID[] = "";  // preencha localmente
constexpr char WIFI_PASSWORD[] = "";  // preencha localmente

constexpr uint32_t FOCO_MS = 25UL * 60UL * 1000UL;
constexpr uint32_t DESCANSO_MS = 5UL * 60UL * 1000UL;
constexpr uint32_t TESTE_FOCO_MS = 10000;
constexpr uint32_t TESTE_DESCANSO_MS = 5000;

// Deixe false se preferir testar somente a OLED e o timer nesta etapa.
constexpr bool SOM_INICIAL = true;

#include <stdint.h>

// Logica pura C++: nao depende de OLED, Wi-Fi nem de Arduino.
// O loop fornece millis() para update(). Nao existe delay() nesta classe.
class Pomodoro {
public:
  enum class Fase : uint8_t { PRONTO, FOCO, DESCANSO };
  struct Eventos { bool iniciouDescanso = false; bool terminou = false; };

  bool iniciar(uint32_t agora, uint32_t foco, uint32_t descanso) {
    if (ativo() || foco == 0 || descanso == 0) return false;
    fase_ = Fase::FOCO;
    pausado_ = false;
    restante_ = foco;
    foco_ = foco;
    descanso_ = descanso;
    anterior_ = agora;
    return true;
  }

  Eventos update(uint32_t agora) {
    // Subtracao sem sinal continua funcionando quando millis() volta a zero.
    uint32_t decorrido = agora - anterior_;
    anterior_ = agora;
    Eventos eventos;
    if (!ativo() || pausado_) return eventos;

    // No maximo duas transicoes: FOCO -> DESCANSO -> PRONTO.
    // O excesso de tempo e preservado se o loop ficou ocupado por um instante.
    while (ativo() && decorrido >= restante_) {
      decorrido -= restante_;
      if (fase_ == Fase::FOCO) {
        fase_ = Fase::DESCANSO;
        restante_ = descanso_;
        eventos.iniciouDescanso = true;
      } else {
        cancelar();
        eventos.terminou = true;
      }
    }
    if (ativo()) restante_ -= decorrido;
    return eventos;
  }

  // O chamador deve executar update(agora) ANTES de pausar.
  bool pausar() {
    if (!ativo() || pausado_) return false;
    pausado_ = true;
    return true;
  }
  bool continuar(uint32_t agora) {
    if (!ativo() || !pausado_) return false;
    pausado_ = false;
    anterior_ = agora;  // Nao desconta o intervalo em que ficou pausado.
    return true;
  }
  void cancelar() { fase_ = Fase::PRONTO; pausado_ = false; restante_ = 0; }
  bool ativo() const { return fase_ != Fase::PRONTO; }
  bool pausado() const { return pausado_; }
  Fase fase() const { return fase_; }
  uint32_t restanteMs() const { return restante_; }
  uint32_t restanteSegundos() const {
    return restante_ / 1000 + (restante_ % 1000 != 0);  // Arredonda para cima.
  }
  uint32_t totalSegundos() const {
    const uint32_t ms = fase_ == Fase::FOCO ? foco_ :
                        fase_ == Fase::DESCANSO ? descanso_ : 0;
    return ms / 1000 + (ms % 1000 != 0);
  }
  const char* nomeFase() const {
    return fase_ == Fase::FOCO ? "foco" :
           fase_ == Fase::DESCANSO ? "pausa" : "pronto";
  }
private:
  Fase fase_ = Fase::PRONTO;
  bool pausado_ = false;
  uint32_t restante_ = 0, foco_ = 0, descanso_ = 0, anterior_ = 0;
};

// Olhos e Buddyes preservados da etapa anterior.
// Nao altera nem valida a parte eletrica do buzzer.
#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <ctype.h>
#include <string.h>

// 1. CONFIGURACAO E ESTADOS
const uint8_t PIN_SDA = 21;
const uint8_t PIN_SCL = 22;
const uint8_t PIN_BUZZER = 4;
constexpr uint8_t PIN_DHT = 27;
constexpr uint8_t PIN_MIC_SCK = 26, PIN_MIC_WS = 25, PIN_MIC_SD = 32;
// MAX98357A (I2S TX mono): BCLK, LRC/WS, DIN. Nao usar GPIO 12 e 15 (strapping).
constexpr uint8_t PIN_AMP_BCLK = 18, PIN_AMP_LRC = 19, PIN_AMP_DIN = 23;
constexpr uint32_t BAUD_USB = 921600;
DHT dht(PIN_DHT, DHT22);
I2SClass microfone;
I2SClass falante;
bool falandoAudio = false;
unsigned char bufferFala[320];   // quadro recebido em mu-law (20 ms)
int16_t pcmFala[320];            // mesmo quadro expandido para 16 bits
unsigned long quadrosFala = 0, falhasFala = 0;

// G.711 mu-law -> PCM 16 bits (inverso de comprimir_ulaw no agente).
int16_t ulawParaPcm(unsigned char u) {
  u = ~u;
  int t = ((u & 0x0F) << 3) + 0x84;
  t <<= (u & 0x70) >> 4;
  return static_cast<int16_t>((u & 0x80) ? (0x84 - t) : (t - 0x84));
}

Adafruit_SSD1306 tela(128, 64, &Wire, -1, 100000, 100000);
bool telaPronta = false;
bool somHabilitado = SOM_INICIAL;

enum EstadoBuddy { ESTADO_NORMAL, ESTADO_FELIZ, ESTADO_SONO, ESTADO_TONTO, ESTADO_TRISTE };
EstadoBuddy estadoAtual = ESTADO_NORMAL;
void trocarEstado(EstadoBuddy novoEstado);

const int LARGURA_OLHO = 30;
const int ALTURA_OLHO = 32;
const int ESPACO_ENTRE_OLHOS = 16;
const int POSICOES_OLHAR[] = {0, -10, 0, 10};
const uint32_t INTERVALO_OLHAR_MS = 1800;
const uint32_t INTERVALO_PISCADA_MS = 3500;
const uint32_t DURACAO_PISCADA_MS = 160;
int indiceOlhar = 0;
bool olhosFechados = false;
uint32_t ultimoOlhar = 0, ultimaPiscada = 0, inicioPiscada = 0;
uint32_t ultimoAvisoErro = 0;

// 2. VOCABULARIO: cada passo tem {frequencia em Hz, duracao em ms}.
// Frequencia zero significa silencio. Ritmos diferentes tambem ajudam
// caso o modulo nao consiga reproduzir alturas diferentes.
struct PassoSom { uint16_t frequencia; uint16_t duracaoMs; };
void iniciarFala(const PassoSom* passos, size_t quantidade);
bool podeTocarFalante();  // definida depois das variaveis de captura

const PassoSom FALA_OI[] = {
  {1000, 100}, {0, 100}, {1400, 150}
};
const PassoSom FALA_ENTENDI[] = {
  {700, 90}, {0, 70}, {1000, 90}, {0, 70}, {1400, 140}
};
const PassoSom FALA_FELIZ[] = {
  {1100, 70}, {0, 60}, {1500, 70}, {0, 60},
  {1300, 70}, {0, 60}, {1800, 180}
};
const PassoSom FALA_SONO[] = {
  {1200, 180}, {0, 90}, {900, 240}, {0, 90}, {650, 320}
};
const PassoSom FALA_TONTO[] = {
  {800, 100}, {0, 70}, {1300, 100}, {0, 70},
  {800, 100}, {0, 70}, {1300, 180}
};
const PassoSom FALA_ERRO[] = {
  {600, 250}, {0, 160}, {500, 250}
};

const PassoSom* falaAtual = nullptr;
size_t quantidadePassos = 0, indicePasso = 0;
uint32_t inicioPasso = 0;
bool falaEmAndamento = false;
bool emitindoNota = false;

void pararFala() {
  if (emitindoNota) noTone(PIN_BUZZER);
  emitindoNota = false;
  falaEmAndamento = false;
}

void aplicarPasso(uint32_t agora) {
  const PassoSom& passo = falaAtual[indicePasso];
  if (passo.frequencia == 0) {
    if (emitindoNota) noTone(PIN_BUZZER);
    emitindoNota = false;
  } else {
    // Sem duracao aqui: atualizarFala() decide quando trocar ou parar.
    tone(PIN_BUZZER, passo.frequencia);
    emitindoNota = true;
  }
  inicioPasso = agora;
}

// Bipes pelo MAX98357A (mesmo alto-falante da voz), porque o piezo do D4 nao esta mais ligado.
// Bloqueia enquanto toca (~1 s). Nao toca durante captura de microfone ou fala do Claude.
void iniciarFala(const PassoSom* passos, size_t quantidade) {
  if (!somHabilitado || quantidade == 0) return;
  if (!podeTocarFalante()) return;
  falante.setPins(PIN_AMP_BCLK, PIN_AMP_LRC, PIN_AMP_DIN, -1);
  if (!falante.begin(I2S_MODE_STD, 16000, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO)) return;
  int16_t bloco[160];
  uint32_t amostra = 0;
  for (size_t p = 0; p < quantidade; p++) {
    const uint32_t total = static_cast<uint32_t>(passos[p].duracaoMs) * 16; // 16 kHz: 16 amostras por ms
    const uint32_t freq = passos[p].frequencia;
    for (uint32_t i = 0; i < total; i += 160) {
      for (uint32_t k = 0; k < 160; k++) {
        int16_t valor = 0;
        if (freq > 0 && i + k < total) {
          valor = (((amostra + k) * freq * 2 / 16000) % 2) ? 6000 : -6000; // onda quadrada
        }
        bloco[k] = valor;
      }
      falante.write(reinterpret_cast<const uint8_t*>(bloco), sizeof(bloco));
      amostra += 160;
    }
  }
  falante.end();
}

void atualizarFala(uint32_t agora) {
  if (!falaEmAndamento) return;
  if (agora - inicioPasso < falaAtual[indicePasso].duracaoMs) return;
  indicePasso++;
  if (indicePasso == quantidadePassos) {
    pararFala();
  } else {
    aplicarPasso(agora);
  }
  // Nao usamos delay() para esperar notas. Mesmo dormindo visualmente,
  // o Buddy continua lendo a Serial e atualizando o som.
}

// 3. EXPRESSOES: mantivemos o desenho dos olhos do seu codigo anterior.
const char* nomeEstado() {
  switch (estadoAtual) {
    case ESTADO_NORMAL: return "normal";
    case ESTADO_FELIZ: return "feliz";
    case ESTADO_SONO: return "sono";
    case ESTADO_TONTO: return "tonto";
    case ESTADO_TRISTE: return "triste";
  }
  return "desconhecido";
}

// Brincadeiras quando ninguem interage (so em NORMAL, sem fala nem captura).
constexpr uint32_t TEMPO_OCIOSO_MS = 20000;
enum Brincadeira : uint8_t { BRINCA_NENHUMA, BRINCA_ESCONDER, BRINCA_SORRISO, BRINCA_ASSOVIO, BRINCA_OLHAR_LADO, BRINCA_PULINHO, BRINCA_BOCEJO };
Brincadeira brincadeira = BRINCA_NENHUMA;
uint32_t fimBrincadeira = 0, proximaBrincadeira = 0;
bool ociosoAgora = false;
bool sonolento = false; // perto de dormir: olhos cansados e bocejo
const PassoSom MELODIA_ASSOBIO[] = {{880, 180}, {0, 60}, {988, 180}, {0, 60}, {1175, 240}, {0, 80}, {988, 160}, {0, 60}, {1319, 360}};

void desenharOlhos() {
  tela.clearDisplay();
  const bool fechar = olhosFechados || estadoAtual == ESTADO_SONO;
  const int larguraTotal = 2 * LARGURA_OLHO + ESPACO_ENTRE_OLHOS;
  // ESCONDER: olhos no canto direito, cortados pela borda. ASSOVIO: olhar para cima.
  const int xInicial = brincadeira == BRINCA_ESCONDER ? 104 : brincadeira == BRINCA_OLHAR_LADO ? 50 : (128 - larguraTotal) / 2 + POSICOES_OLHAR[indiceOlhar];
  const int yNormal = (64 - ALTURA_OLHO) / 2 - (brincadeira == BRINCA_ASSOVIO ? 6 : 0) - (brincadeira == BRINCA_PULINHO && (millis() / 300) % 2 ? 6 : 0);

  for (int olho = 0; olho < 2; olho++) {
    const int x = xInicial + olho * (LARGURA_OLHO + ESPACO_ENTRE_OLHOS);
    if (fechar) {
      tela.fillRoundRect(x, 30, LARGURA_OLHO, 3, 1, SSD1306_WHITE);
    } else if (estadoAtual == ESTADO_FELIZ) {
      for (int e = 0; e < 3; e++) {
        tela.drawLine(x, 32 + e, x + 15, 22 + e, SSD1306_WHITE);
        tela.drawLine(x + 15, 22 + e, x + 29, 32 + e, SSD1306_WHITE);
      }
    } else if (estadoAtual == ESTADO_TRISTE) {
      // Cantos internos altos e externos caidos, com uma pequena lagrima.
      int a = olho == 0 ? 32 : 24;
      int b = olho == 0 ? 24 : 32;
      for (int e = 0; e < 3; ++e)
        tela.drawLine(x, a + e, x + 29, b + e, SSD1306_WHITE);
      if (olho == 1) tela.fillRoundRect(x + 23, 37, 3, 6, 1, SSD1306_WHITE);
    } else if (estadoAtual == ESTADO_TONTO) {
      for (int e = 0; e < 2; e++) {
        tela.drawLine(x, 20 + e, x + 29, 43 + e, SSD1306_WHITE);
        tela.drawLine(x, 43 + e, x + 29, 20 + e, SSD1306_WHITE);
      }
    } else {
      tela.fillRoundRect(x, yNormal, LARGURA_OLHO, ALTURA_OLHO, 8, SSD1306_WHITE);
      if (sonolento || brincadeira == BRINCA_BOCEJO) tela.fillRect(x - 1, yNormal - 1, LARGURA_OLHO + 2, 14, SSD1306_BLACK); // palpebra caida
    }
  }
  // Boquinha desenhada por ultimo, para sobrepor a curva dos olhos.
  if (brincadeira == BRINCA_SORRISO) {
    for (int dx = -12; dx <= 12; dx++) { // sorrisinho: arco com as pontas para baixo
      const int y = 52 + dx * dx / 18;
      tela.drawPixel(64 + dx, y, SSD1306_WHITE);
      tela.drawPixel(64 + dx, y + 1, SSD1306_WHITE);
    }
  } else if (brincadeira == BRINCA_ASSOVIO) {
    tela.drawCircle(64, 55, 3, SSD1306_WHITE); // bocao de assobio
  } else if (brincadeira == BRINCA_BOCEJO) {
    tela.drawCircle(64, 54, 5, SSD1306_WHITE); // bocejo
  }
  if (sonolento) { tela.setTextSize(1); tela.setCursor(96, 4); tela.print("zZ"); }
  tela.setTextColor(SSD1306_WHITE);
  tela.setTextSize(1);
  if (estadoAtual == ESTADO_SONO) {
    tela.setCursor(90, 8);
    tela.print("z Z");
  }
}

constexpr uint32_t DURACAO_OI_MS = 3000;
constexpr uint32_t DURACAO_REACAO_MS = 3000; // feliz/triste/tonto voltam ao normal depois disso (sono nao)
bool oiTemporario = false;
uint32_t inicioOi = 0;
uint32_t inicioEstado = 0; // quando a expressao atual foi definida
void trocarEstado(EstadoBuddy novoEstado) {
  oiTemporario = false;  // Um gesto ou comando mais recente ganha prioridade.
  inicioEstado = millis();
  estadoAtual = novoEstado;
  indiceOlhar = 0;
  olhosFechados = false;
  ultimoOlhar = millis();
  ultimaPiscada = ultimoOlhar;
  inicioPiscada = ultimoOlhar;
}

#include <Arduino.h>

// Pagina enviada pelo ESP32. Tudo e local: sem fontes, bibliotecas ou CDNs.
const char PAGINA_PAINEL[] PROGMEM = "\n"
"<!doctype html>\n"
"<html lang=\"pt-BR\"><head>\n"
"<meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n"
"<meta name=\"color-scheme\" content=\"dark\"><title>DeskBuddy · Foco</title>\n"
"<style>\n"
":root{--bg:#10191a;--card:#192527;--line:#314244;--ink:#f1f6ef;--muted:#a4b7b2;--mint:#b8f09c;--peach:#ffd4a3}\n"
"*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--ink);font:16px/1.5 system-ui,sans-serif}\n"
"main{max-width:920px;margin:auto;padding:28px 20px 44px}header{display:flex;justify-content:space-between;align-items:center;gap:14px;flex-wrap:wrap}\n"
".brand{font-weight:800;letter-spacing:-.04em;font-size:25px}.brand span{color:var(--mint)}\n"
".badge{font-size:13px;padding:7px 12px;border:1px solid var(--line);border-radius:99px;color:var(--muted)}\n"
"h1{font-size:clamp(28px,5vw,43px);line-height:1.15;letter-spacing:-.04em;margin:36px 0 10px;max-width:650px}\n"
"p{margin:0;color:var(--muted)}.grid{display:grid;grid-template-columns:1.2fr 1fr;gap:18px;margin-top:24px}\n"
".card{background:var(--card);border:1px solid var(--line);border-radius:24px;padding:26px}\n"
"h2{font-size:18px;margin:0 0 14px}.eyebrow{text-transform:uppercase;letter-spacing:.12em;font-size:12px;color:var(--mint)}\n"
".eyes{display:flex;justify-content:center;gap:24px;height:68px;align-items:center;margin:16px 0 8px}\n"
".eye{width:36px;height:42px;background:var(--mint);border-radius:12px}\n"
".eyes[data-emotion=\"feliz\"] .eye{height:22px;border-radius:50% 50% 0 0}\n"
".eyes[data-emotion=\"sono\"] .eye{height:5px;border-radius:3px}\n"
".eyes[data-emotion=\"triste\"] .eye{height:7px;transform:rotate(-18deg)}\n"
".eyes[data-emotion=\"triste\"] .eye:last-child{transform:rotate(18deg)}\n"
".eyes[data-emotion=\"tonto\"] .eye{height:auto;width:auto;background:none;color:var(--peach);font-size:42px}\n"
".eyes[data-emotion=\"tonto\"] .eye::after{content:\"×\"}\n"
".clock{font-variant-numeric:tabular-nums;font-size:clamp(64px,10vw,90px);font-weight:750;letter-spacing:-.06em;text-align:center;line-height:1.2}\n"
".stage{text-align:center;color:var(--muted);margin-bottom:16px}.track{height:6px;border-radius:9px;background:#344143;overflow:hidden;margin-bottom:22px}\n"
".fill{width:0;height:100%;background:var(--mint);transition:width .4s}\n"
".buttons{display:flex;flex-wrap:wrap;gap:10px}button,input{font:inherit;border-radius:12px}\n"
"button{border:1px solid var(--line);padding:11px 15px;background:#253436;color:var(--ink);cursor:pointer}\n"
"button.primary{background:var(--mint);color:#182b18;border-color:var(--mint);font-weight:700}\n"
"button.danger{color:var(--peach)}button:hover:not(:disabled){filter:brightness(1.12)}button:disabled{opacity:.4;cursor:not-allowed}\n"
"button:focus-visible,input:focus-visible{outline:3px solid var(--peach);outline-offset:3px}\n"
"label{font-size:14px;display:block;margin:12px 0 6px}\n"
"input{width:100%;background:var(--bg);border:1px solid var(--line);color:var(--ink);padding:11px 12px;margin-bottom:10px}\n"
".small{font-size:13px;color:var(--muted)}.gap{margin-top:24px}.notice{min-height:48px;border-left:3px solid var(--mint);padding-left:12px;margin:20px 0 0;color:var(--ink)}\n"
".state{display:flex;gap:8px;flex-wrap:wrap;margin:16px 0}.state span{font-size:12px;background:var(--bg);padding:5px 9px;border-radius:7px}\n"
"footer{margin-top:20px;color:var(--muted);font-size:12px}\n"
"@media(max-width:650px){.grid{grid-template-columns:1fr}main{padding:20px 14px}.card{padding:22px}h1{margin-top:28px}}\n"
"</style></head><body><main>\n"
"<header><div class=\"brand\">desk<span>buddy</span> / foco</div><span class=\"badge\" id=\"connection\">Aguardando chave</span></header>\n"
"<h1>Um pouco de foco.<br>Um Buddy do seu lado.</h1>\n"
"<p>Seu companheiro de mesa, agora com Pomodoro e controle local.</p>\n"
"<div class=\"grid\">\n"
"<section class=\"card\" aria-labelledby=\"timer-title\">\n"
"<div class=\"eyebrow\" id=\"timer-title\">Uma coisa de cada vez</div>\n"
"<div class=\"eyes\" id=\"eyes\" data-emotion=\"normal\" aria-hidden=\"true\"><span class=\"eye\"></span><span class=\"eye\"></span></div>\n"
"<div class=\"clock\" id=\"clock\">25:00</div>\n"
"<div class=\"stage\" id=\"stage\">Pronto para começar</div>\n"
"<div class=\"track\" role=\"progressbar\" aria-label=\"Progresso da etapa\" aria-valuemin=\"0\" aria-valuemax=\"100\" aria-valuenow=\"0\" id=\"progress\"><div class=\"fill\" id=\"fill\"></div></div>\n"
"<div class=\"buttons\">\n"
"<button class=\"primary\" data-cmd=\"pomodoro\" id=\"start\" disabled>Iniciar 25 + 5 min</button>\n"
"<button data-cmd=\"teste\" id=\"test\" disabled>Teste 10 + 5 s</button>\n"
"<button data-cmd=\"pausar\" id=\"pause\" disabled>Pausar</button>\n"
"<button data-cmd=\"continuar\" id=\"resume\" disabled>Continuar</button>\n"
"<button class=\"danger\" data-cmd=\"cancelar\" id=\"cancel\" disabled>Cancelar</button>\n"
"</div>\n"
"<div class=\"notice\" id=\"message\" role=\"status\" aria-live=\"polite\">Informe a chave para controlar o Buddy.</div>\n"
"<p class=\"small gap\">O foco entra na pausa automaticamente. Ao fim da pausa, o ciclo termina; outro ciclo só começa quando você pedir.</p>\n"
"</section>\n"
"<section class=\"card\" aria-labelledby=\"controls-title\">\n"
"<h2 id=\"controls-title\">Conecte-se ao seu Buddy</h2>\n"
"<p class=\"small\">No Monitor Serial, digite <strong>chave</strong> e pressione Enter. A chave muda quando o ESP32 reinicia.</p>\n"
"<form id=\"pair-form\">\n"
"<label for=\"token\">Chave de controle · 32 caracteres</label>\n"
"<input type=\"password\" id=\"token\" maxlength=\"32\" autocomplete=\"off\" spellcheck=\"false\" placeholder=\"Cole a chave da Serial\" required>\n"
"<div class=\"buttons\"><button type=\"submit\" class=\"primary\">Conectar</button><button type=\"button\" id=\"forget\">Esquecer chave</button></div>\n"
"</form>\n"
"<div class=\"state\"><span id=\"emotion\">Expressão: —</span><span id=\"sound\">Som: —</span></div>\n"
"<h2 class=\"gap\">Personalidade</h2>\n"
"<div class=\"buttons\">\n"
"<button data-cmd=\"oi\" disabled>Oi, Buddy!</button><button data-cmd=\"n\" disabled>Normal</button>\n"
"<button data-cmd=\"f\" disabled>Feliz</button><button data-cmd=\"s\" disabled>Sono</button><button data-cmd=\"t\" disabled>Tonto</button>\n"
"</div>\n"
"<h2 class=\"gap\">Som</h2><div class=\"buttons\"><button data-cmd=\"mudo\" disabled>Mudo</button><button data-cmd=\"som\" disabled>Ativar bips</button></div>\n"
"<p class=\"small gap\">Usar “sono” muda apenas a expressão. O timer e o Wi-Fi continuam funcionando.</p>\n"
"</section>\n"
"<section class=\"card\" style=\"grid-column:1/-1\">\n"
"<h2>Seu computador</h2>\n"
"<p class=\"small\" id=\"pc-status\">Agente desconectado. Os olhos continuam em destaque na OLED.</p>\n"
"<div class=\"state\"><span id=\"pc-cpu\">CPU: —</span><span id=\"pc-ram\">RAM: —</span><span id=\"pc-memory\">Memória: —</span></div>\n"
"<div class=\"buttons\"><button data-cmd=\"pc\" disabled>Ver no Buddy por 5 s</button></div>\n"
"<p id=\"pc-temp\">Temperatura da CPU: —</p>\n"
"<h2 class=\"gap\">Ambiente · DHT22</h2><p id=\"ambient-temp\">Temperatura: —</p><p id=\"ambient-hum\">Umidade: —</p>\n"
"<div class=\"buttons\"><button data-cmd=\"ambiente\" disabled>Mostrar no OLED</button></div>\n"
"<form id=\"pergunta-form\"><label for=\"pergunta\">Fale ou digite para o Buddy</label>\n"
"<input id=\"pergunta\" maxlength=\"100\" placeholder=\"Ex.: que horas são? tem email novo?\">\n"
"<div class=\"buttons\"><button id=\"enviar-pergunta\" type=\"submit\" disabled>Enviar</button><button type=\"button\" data-cmd=\"voz\" disabled>Ativar microfone</button></div></form>\n"
"<div class=\"buttons gap\"><button type=\"button\" data-texto=\"que horas sao\" disabled>Hora</button><button type=\"button\" data-texto=\"que dia e hoje\" disabled>Data</button><button type=\"button\" data-texto=\"tem email novo\" disabled>Gmail</button><button type=\"button\" data-texto=\"abrir o navegador\" disabled>Abrir navegador</button><button type=\"button\" data-texto=\"como esta meu computador\" disabled>Saúde do PC</button></div>\n"
"<p id=\"resposta-pergunta\" role=\"status\"></p>\n"
"<p class=\"small gap\">Dados enviados pelo agente no PC a cada 2 segundos. Não são os recursos do ESP32.</p>\n"
"</section></div>\n"
"<footer>Rede local confiável · Sem nuvem · HTTP sem criptografia: não exponha esta porta à internet nem use em Wi-Fi público.</footer>\n"
"</main><script>\n"
"'use strict';\n"
"const el = id => document.getElementById(id);\n"
"const buttons = Array.from(document.querySelectorAll('[data-cmd]'));\n"
"const textoButtons = Array.from(document.querySelectorAll('[data-texto]'));\n"
"let token = '';\n"
"try { token = sessionStorage.getItem('buddy.token') || ''; } catch (_) {}\n"
"let state = null, busy = false, reading = false, online = false;\n"
"const time = seconds => String(Math.floor(seconds/60)).padStart(2,'0') + ':' + String(seconds%60).padStart(2,'0');\n"
"function controls() {\n"
"  el('enviar-pergunta').disabled = !online || busy;\n"
"  buttons.forEach(b => b.disabled = !online || busy);\n"
"  textoButtons.forEach(b => b.disabled = !online || busy);\n"
"  if (!online || !state) return;\n"
"  el('start').disabled = busy || state.active;\n"
"  el('test').disabled = busy || state.active;\n"
"  el('pause').disabled = busy || !state.active || state.paused;\n"
"  el('resume').disabled = busy || !state.active || !state.paused;\n"
"  el('cancel').disabled = busy || !state.active;\n"
"}\n"
"function disconnect(message) {\n"
"  online = false;\n"
"  el('pc-status').textContent = 'Sem conexão com o Buddy; dados do PC indisponíveis.';\n"
"  el('pc-cpu').textContent = 'CPU: —';\n"
"  el('pc-ram').textContent = 'RAM: —';\n"
"  el('pc-memory').textContent = 'Memória: —';\n"
"  el('pc-temp').textContent = 'Temperatura da CPU: —';\n"
"  el('ambient-temp').textContent = 'Temperatura: —'; el('ambient-hum').textContent = 'Umidade: —';\n"
"  el('resposta-pergunta').textContent = '';\n"
"  el('connection').textContent = 'Sem conexão';\n"
"  el('message').textContent = message;\n"
"  controls();\n"
"}\n"
"function forget() {\n"
"  token = '';\n"
"  try { sessionStorage.removeItem('buddy.token'); } catch (_) {}\n"
"  el('token').value = '';\n"
"  disconnect('Cole a chave atual da Serial para conectar.');\n"
"}\n"
"async function api(path, command) {\n"
"  const abort = new AbortController();\n"
"  const timeout = setTimeout(() => abort.abort(), 7000);\n"
"  try {\n"
"    const options = {method:command ? 'POST':'GET', headers:{'X-Buddy-Token':token}, cache:'no-store', credentials:'omit', signal:abort.signal};\n"
"    if (command) {\n"
"      options.headers['Content-Type'] = 'application/x-www-form-urlencoded';\n"
"      options.body = new URLSearchParams({cmd:command}).toString();\n"
"    }\n"
"    const response = await fetch(path, options);\n"
"    if (response.status === 401) { forget(); throw new Error('Chave inválida. Confira a chave atual na Serial.'); }\n"
"    const result = await response.json();\n"
"    if (!response.ok) throw new Error(result.message || 'O Buddy recusou o comando.');\n"
"    return result;\n"
"  } finally { clearTimeout(timeout); }\n"
"}\n"
"function render(next) {\n"
"  state = next; online = true;\n"
"  const pc = next.pc || {online:false};\n"
"  const env = next.environment || {};\n"
"  el('ambient-temp').textContent = 'Temperatura: ' + (Number.isFinite(env.temp_c) ? env.temp_c.toFixed(1) + ' °C' : 'sem leitura');\n"
"  el('ambient-hum').textContent = 'Umidade: ' + (Number.isFinite(env.humidity) ? env.humidity.toFixed(1) + '%' : 'sem leitura');\n"
"  el('pc-temp').textContent = 'Temperatura da CPU: ' + (!pc.online ? '—' :\n"
"      Number.isFinite(pc.temp_c) ? pc.temp_c.toFixed(1) + ' °C' : 'sem sensor');\n"
"  el('pc-status').textContent = pc.online ? 'Agente conectado · dados recentes' : 'Sem dados recentes do PC. Inicie ou reconecte o agente.';\n"
"  el('pc-cpu').textContent = 'CPU: ' + (pc.online ? pc.cpu.toFixed(1) + '%' : '—');\n"
"  el('pc-ram').textContent = 'RAM: ' + (pc.online ? pc.ram.toFixed(1) + '%' : '—');\n"
"  el('pc-memory').textContent = pc.online ? 'Em uso: ' + (pc.used_mib/1024).toFixed(1) + ' / ' + (pc.total_mib/1024).toFixed(1) + ' GiB' : 'Memória: —';\n"
"  el('connection').textContent = 'Conectado · ' + next.ip;\n"
"  el('clock').textContent = time(next.active ? next.remaining : next.focus_default);\n"
"  el('stage').textContent = next.active ? (next.phase === 'foco' ? 'Hora de focar' : 'Hora de descansar') + (next.paused ? ' · pausado' : '') : 'Pronto para começar';\n"
"  el('emotion').textContent = 'Expressão: ' + next.emotion;\n"
"  el('sound').textContent = 'Som: ' + (next.sound ? 'ligado':'mudo');\n"
"  el('eyes').dataset.emotion = next.emotion;\n"
"  if (next.message && el('message').textContent !== next.message) el('message').textContent = next.message;\n"
"  el('start').textContent = 'Iniciar ' + Math.floor(next.focus_default/60) + ' + ' + Math.floor(next.break_default/60) + ' min';\n"
"  const percent = next.total ? Math.max(0,Math.min(100,Math.round(100*(1-next.remaining/next.total)))) : 0;\n"
"  el('fill').style.width = percent + '%';\n"
"  el('progress').setAttribute('aria-valuenow', String(percent));\n"
"  controls();\n"
"}\n"
"async function refresh() {\n"
"  if (!token || reading || busy) return;\n"
"  reading = true;\n"
"  try { render(await api('/api/status')); }\n"
"  catch (error) { disconnect(error.message || 'Sem resposta do Buddy.'); }\n"
"  finally { reading = false; }\n"
"}\n"
"el('pair-form').addEventListener('submit', async event => {\n"
"  event.preventDefault();\n"
"  const candidate = el('token').value.trim();\n"
"  if (!/^[0-9a-f]{32}$/i.test(candidate)) { el('message').textContent = 'A chave deve ter 32 caracteres hexadecimais.'; return; }\n"
"  token = candidate.toLowerCase();\n"
"  try { sessionStorage.setItem('buddy.token', token); } catch (_) {}\n"
"  el('message').textContent = 'Conectando ao Buddy…';\n"
"  await refresh();\n"
"  if (online) { el('token').value = ''; el('message').textContent = 'Conectado! Escolha o teste rápido para começar.'; }\n"
"});\n"
"el('forget').addEventListener('click', forget);\n"
"el('pergunta-form').addEventListener('submit', event => {\n"
"  event.preventDefault();\n"
"  enviarTexto(el('pergunta').value);\n"
"});\n"
"textoButtons.forEach(button => button.addEventListener('click', () => enviarTexto(button.dataset.texto)));\n"
"async function enviarTexto(texto) {\n"
"  texto = (texto || '').trim();\n"
"  if (!texto || !online || busy) return;\n"
"  busy = true; controls();\n"
"  el('resposta-pergunta').textContent = 'Enviando...';\n"
"  try {\n"
"    const response = await fetch('/api/texto', {method:'POST', headers:{'X-Buddy-Token':token, 'Content-Type':'application/x-www-form-urlencoded'}, cache:'no-store', credentials:'omit', body:new URLSearchParams({texto:texto}).toString()});\n"
"    if (response.status === 401) { forget(); throw new Error('Chave inválida. Confira a chave atual na Serial.'); }\n"
"    const result = await response.json();\n"
"    if (!response.ok) throw new Error(result.message || 'O Buddy não aceitou o texto.');\n"
"    el('resposta-pergunta').textContent = result.message;\n"
"  } catch (err) { el('resposta-pergunta').textContent = err.message; }\n"
"  finally { busy = false; controls(); }\n"
"}\n"
"buttons.forEach(button => button.addEventListener('click', async () => {\n"
"  const cmd = button.dataset.cmd;\n"
"  if (busy || !online || (cmd === 'cancelar' && !confirm('Cancelar o ciclo atual?'))) return;\n"
"  busy = true; controls();\n"
"  try {\n"
"    const result = await api('/api/command', cmd);\n"
"    el('message').textContent = result.message;\n"
"    render(await api('/api/status'));\n"
"  } catch (error) { el('message').textContent = error.message; }\n"
"  finally { busy = false; controls(); }\n"
"}));\n"
"refresh();\n"
"setInterval(refresh, 1000); // O ESP32 e a fonte do tempo, nao o navegador.\n"
"</script></body></html>\n";

#include <stdint.h>
#include <stddef.h>

// Valores em decimos de porcentagem: 123 significa 12,3%.
// Nenhum texto de nome do PC, processo, arquivo ou usuario e armazenado.
class TelemetriaPC {
public:
  uint16_t cpu = 0, ram = 0;
  uint32_t usadaMiB = 0, totalMiB = 0, atualizadaEm = 0;
  bool recebeu = false;
  int tempDecimos = -1; // -1: sem leitura nesta amostra
  static constexpr uint32_t VALIDADE_MS = 10000;
  bool online(uint32_t agora) const {
    return recebeu && agora - atualizadaEm < VALIDADE_MS;
  }
  static bool inteiro(const char* texto, uint32_t limite, uint32_t& resultado) {
    if (!texto || !*texto) return false;
    uint32_t valor = 0;
    for (size_t i = 0; texto[i]; i++) {
      if (i >= 8 || texto[i] < '0' || texto[i] > '9') return false;
      const uint32_t digito = texto[i] - '0';
      if (digito > limite || valor > (limite - digito) / 10) return false;
      valor = valor * 10 + digito;
    }
    resultado = valor;
    return true;
  }
  bool atualizar(const char* cpuTexto, const char* ramTexto,
                 const char* usadaTexto, const char* totalTexto, uint32_t agora,
                 const char* temperatura = "") {
    uint32_t c, r, usada, total;
    uint32_t temp = 0;
    if (*temperatura && !inteiro(temperatura, 1500, temp)) return false;
    if (!inteiro(cpuTexto, 1000, c) || !inteiro(ramTexto, 1000, r) ||
        !inteiro(usadaTexto, 16777216, usada) ||
        !inteiro(totalTexto, 16777216, total) || total == 0 || usada > total) return false;
    cpu = static_cast<uint16_t>(c); ram = static_cast<uint16_t>(r);
    tempDecimos = *temperatura ? static_cast<int>(temp) : -1;
    usadaMiB = usada; totalMiB = total; atualizadaEm = agora; recebeu = true;
    return true;
  }
};


static_assert(FOCO_MS > 0 && DESCANSO_MS > 0, "Duracoes devem ser positivas.");
static_assert(FOCO_MS <= 180UL * 60000UL && DESCANSO_MS <= 60UL * 60000UL,
              "Use no maximo 180 min de foco e 60 min de descanso.");

Pomodoro pomodoro;
TelemetriaPC pc;
bool mostrandoPC = false;
uint32_t inicioPC = 0;
WebServer servidor(80);
bool wifiConfigurado = false, wifiConectado = false, servidorAtivo = false;
bool telaSuja = true, chavePronta = false, recebeuComandoWeb = false;

// Sem interacao por 1 minuto, o Buddy dorme (visual); qualquer interacao acorda.
uint32_t ultimaInteracao = 0;
constexpr uint32_t TEMPO_SONO_MS = 60000;
void marcarInteracao(uint32_t agora) {
  ultimaInteracao = agora;
  if (estadoAtual == ESTADO_SONO) { trocarEstado(ESTADO_NORMAL); telaSuja = true; }
}
bool mostrandoConfuso = false;
uint32_t inicioConfuso = 0;
const uint32_t DURACAO_CONFUSO_MS = 1800;
char chavePainel[33] = "";
const char* ultimaResposta = "Buddy pronto.";
uint32_t ultimoComandoWeb = 0;
// DHT22: intervalo minimo de 2 s, nunca confundir com a temperatura da CPU.
float tempAmbiente = NAN, umidadeAmbiente = NAN;
uint32_t ultimaLeituraDHT = 0, inicioAmbiente = 0;
bool mostrandoAmbiente = false;
char resumoAmbiente[100];
void atualizarDHT(uint32_t agora) {
  if (agora - ultimaLeituraDHT < 2500) return;
  ultimaLeituraDHT = agora;
  const float t = dht.readTemperature(), h = dht.readHumidity();
  const bool valido = isfinite(t) && isfinite(h) && t >= -40 && t <= 80 && h >= 0 && h <= 100;
  tempAmbiente = valido ? t : NAN;
  umidadeAmbiente = valido ? h : NAN;
  if (mostrandoAmbiente) telaSuja = true;
}

// Captura pontual: 16 kHz, I2S 32 bits stereo (L/R do mic no GND),
// PCM mono 16 bits via linhas Base64 numeradas. Nao escuta continuamente.
constexpr uint32_t TAXA_MIC = 16000;
constexpr size_t AMOSTRAS_BLOCO = 320;
constexpr unsigned TOTAL_BLOCOS = 400; // 8 segundos (deve bater com BLOCOS em voz.py)
// Escuta continua: trechos de 2 s enviados ao agente para procurar a palavra "Zé" (tratada no agente).
bool escutaAtiva = false, iniciandoEscuta = false, capturaEscuta = false; // desligada por padrao: a escuta reabre o I2S a cada 2 s e atrapalha o BOOT; ligue com "escuta on"
constexpr unsigned BLOCOS_ESCUTA = 100; // 2 s
unsigned blocosAlvo = TOTAL_BLOCOS;
constexpr unsigned DESCARTAR_BLOCOS = 8; // estabilizacao inicial (~160 ms); o filtro de DC roda durante o descarte
constexpr int GANHO_MIC_SHIFT = 13; // ganho de 8x (era 16x, que saturava com o microfone perto do alto-falante); aumente o shift para reduzir mais
bool capturandoMic = false, testeMic = false, aguardandoVoz = false;
bool podeTocarFalante() { return !capturandoMic && !aguardandoVoz && !falandoAudio; }
bool agenteVozVisto = false, mostrandoNivelMic = false, mostrandoAvisoVoz = false;
uint32_t ultimoAgenteVoz = 0, inicioEsperaVoz = 0, inicioNivelMic = 0, inicioAvisoVoz = 0;
bool mostrandoResposta = false; // resposta do Claude enviada pelo agente (linha vozresp)
uint32_t inicioResposta = 0;
char textoResposta[121];
unsigned blocosMic = 0, descarteMic = 0;
uint32_t picoMic = 0, nivelMic = 0;
uint64_t energiaMic = 0;
int32_t bufferI2S[AMOSTRAS_BLOCO * 2];
int32_t dcEntradaAnt = 0, dcSaidaAnt = 0; // estado do filtro de DC do microfone
int16_t bufferPCM[AMOSTRAS_BLOCO];
unsigned char bufferB64[4 * ((sizeof(bufferPCM) + 2) / 3) + 1];
char linhaAudio[sizeof(bufferB64) + 32];
void atualizarTela();
void avisoVoz(const char* mensagem) {
  mostrandoAvisoVoz = true; inicioAvisoVoz = millis();
  mostrandoAmbiente = mostrandoPC = mostrandoNivelMic = mostrandoConfuso = false;
  ultimaResposta = mensagem;
  telaSuja = true;
  Serial.println(mensagem);
}

bool iniciarMicrofone(bool teste) {
  const bool escuta = iniciandoEscuta;
  if (capturandoMic && capturaEscuta && !escuta) { // BOOT ou "voz" interrompe o trecho de escuta
    microfone.end(); capturandoMic = false; capturaEscuta = false;
  }
  if (capturandoMic || aguardandoVoz) { ultimaResposta = "Microfone ocupado."; return false; }
  if (escuta && !agenteVozVisto) return false;
  if (!teste && !escuta && (!agenteVozVisto || millis() - ultimoAgenteVoz > 10000)) {
    avisoVoz("Inicie o agente USB com modelo de voz."); return false;
  }
  if (!escuta) {
    pararFala();
    mostrandoPC = mostrandoAmbiente = mostrandoConfuso = mostrandoNivelMic = mostrandoAvisoVoz = mostrandoResposta = false;
  }
  microfone.setPins(PIN_MIC_SCK, PIN_MIC_WS, -1, PIN_MIC_SD);
  microfone.setTimeout(150);
  if (!microfone.begin(I2S_MODE_STD, TAXA_MIC, I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO)) {
    microfone.end(); avisoVoz("Falha ao iniciar I2S."); return false;
  }
  capturandoMic = true; testeMic = teste; capturaEscuta = escuta;
  blocosAlvo = escuta ? BLOCOS_ESCUTA : TOTAL_BLOCOS;
  if (!escuta) marcarInteracao(millis());
  blocosMic = 0; descarteMic = DESCARTAR_BLOCOS; picoMic = 0; energiaMic = 0;
  dcEntradaAnt = 0; dcSaidaAnt = 0;
  // OLED nao e desenhado com o I2S ativo na escuta (transferencia I2C pode corromper a tela).
  if (!escuta) { telaSuja = true; atualizarTela(); }
  if (escuta) Serial.println("@ESCUTA_BEGIN 16000 100");
  else Serial.println(teste ? "@MIC_BEGIN" : "@VOICE_BEGIN 16000 400");
  return true;
}

void terminarMicrofone(bool ok) {
  if (capturaEscuta) { // trecho de escuta: nao espera resposta do agente
    microfone.end(); capturandoMic = false; capturaEscuta = false;
    if (ok) Serial.printf("@ESCUTA_END %u\n", blocosMic);
    else Serial.println("@ESCUTA_ABORT");
    return;
  }
  microfone.end(); capturandoMic = false; telaSuja = true;
  if (!ok) {
    Serial.println(testeMic ? "@MIC_ABORT" : "@VOICE_ABORT");
    avisoVoz("Falha na captura I2S/USB."); return;
  }
  if (testeMic) {
    nivelMic = static_cast<uint32_t>(sqrt(static_cast<double>(energiaMic) / (blocosMic * AMOSTRAS_BLOCO)));
    mostrandoNivelMic = true; inicioNivelMic = millis();
    Serial.printf("Microfone RMS=%lu pico=%lu (max 32768)\n", (unsigned long)nivelMic, (unsigned long)picoMic);
    Serial.println("@MIC_END");
  } else {
    aguardandoVoz = true; inicioEsperaVoz = millis();
    Serial.printf("@VOICE_END %u\n", blocosMic);
  }
}

void capturarBlocoMic() {
  const size_t lidos = microfone.readBytes(reinterpret_cast<char*>(bufferI2S), sizeof(bufferI2S));
  if (lidos != sizeof(bufferI2S)) { terminarMicrofone(false); return; }
  if (descarteMic) {
    // Ainda assim alimenta o filtro de DC, para ele estabilizar antes do audio util.
    for (size_t i = 0; i < AMOSTRAS_BLOCO; ++i) {
      const int32_t v = bufferI2S[2 * i] >> GANHO_MIC_SHIFT;
      dcSaidaAnt = (v - dcEntradaAnt) + ((dcSaidaAnt * 255) >> 8);
      dcEntradaAnt = v;
    }
    --descarteMic;
    return;
  }
  if (testeMic && blocosMic == 20) { // diagnostico: 6 amostras cruas do canal esquerdo (32 bits)
    for (size_t i = 0; i < 6; i++) Serial.printf("%08lX ", (unsigned long)bufferI2S[2 * i]);
    Serial.println();
  }
  for (size_t i = 0; i < AMOSTRAS_BLOCO; ++i) {
    // INMP441: amostra de 24 bits alinhada no topo do slot de 32 bits.
    int32_t valor = bufferI2S[2 * i] >> GANHO_MIC_SHIFT;
    // Filtro passa-alta (remove o deslocamento de DC que anda do microfone): y = x - x[n-1] + 0,996*y[n-1]
    // DESLOCAMENTO CONSTANTE
    const int32_t saidaDc = (valor - dcEntradaAnt) + ((dcSaidaAnt * 255) >> 8);
    dcEntradaAnt = valor; dcSaidaAnt = saidaDc;
    valor = saidaDc;
    if (valor > 32767) valor = 32767;
    if (valor < -32768) valor = -32768;
    bufferPCM[i] = static_cast<int16_t>(valor);
    uint32_t absValor = valor < 0 ? -valor : valor;
    if (absValor > picoMic) picoMic = absValor;
    energiaMic += static_cast<int64_t>(valor) * valor;
  }
  if (!testeMic) {
    size_t len = 0;
    if (mbedtls_base64_encode(bufferB64, sizeof(bufferB64), &len,
          reinterpret_cast<const unsigned char*>(bufferPCM), sizeof(bufferPCM)) != 0) {
      terminarMicrofone(false); return;
    }
    const int n = snprintf(linhaAudio, sizeof(linhaAudio), "@AUDIO %u %.*s\n", blocosMic, (int)len, (const char*)bufferB64);
    if (n <= 0 || n >= (int)sizeof(linhaAudio) || Serial.write((const uint8_t*)linhaAudio, n) != (size_t)n) {
      terminarMicrofone(false); return;
    }
  }
  if (++blocosMic >= blocosAlvo) terminarMicrofone(true);
}

// O callback do radio e o loop rodam em tarefas distintas.
// 0 = iniciando; -1 = associado sem IP; -2 = obteve IP; positivo = motivo.
std::atomic<int> etapaRadio{0};

const PassoSom FALA_PAUSA[] = {
  {1100, 140}, {0, 100}, {1500, 140}, {0, 100}, {1800, 260}
};
const PassoSom FALA_FIM[] = {
  {1400, 100}, {0, 100}, {1400, 100}, {0, 100}, {1800, 300}
};

// Sobreposicao temporaria: nao muda a expressao nem o timer.
void reagirConfuso() {
  mostrandoPC = false;
  mostrandoConfuso = true;
  inicioConfuso = millis();
  telaSuja = true;
  iniciarFala(FALA_TONTO, sizeof(FALA_TONTO) / sizeof(FALA_TONTO[0]));
}

void atualizarConfuso(uint32_t agora) {
  if (mostrandoConfuso && agora - inicioConfuso >= DURACAO_CONFUSO_MS) {
    mostrandoConfuso = false;
    telaSuja = true;
  }
}

// Atualizar antes de comandos evita perder o tempo desde o ultimo loop.
void atualizarPomodoro(uint32_t agora) {
  const Pomodoro::Eventos eventos = pomodoro.update(agora);
  if (eventos.terminou) {
    trocarEstado(ESTADO_FELIZ);
    iniciarFala(FALA_FIM, sizeof(FALA_FIM) / sizeof(FALA_FIM[0]));
    ultimaResposta = "Ciclo concluido! Pronto para outro quando voce quiser.";
    Serial.println(ultimaResposta);
    telaSuja = true;
  } else if (eventos.iniciouDescanso) {
    trocarEstado(ESTADO_FELIZ);
    iniciarFala(FALA_PAUSA, sizeof(FALA_PAUSA) / sizeof(FALA_PAUSA[0]));
    ultimaResposta = "Foco concluido! Hora de descansar um pouco.";
    Serial.println(ultimaResposta);
    telaSuja = true;
  }
}

void mostrarRede() {
  if (!wifiConfigurado) {
    Serial.println("Wi-Fi desligado: confira WIFI_SSID no inicio deste .ino.");
  } else if (!wifiConectado) {
    const int fase = etapaRadio.load();
    if (fase == -1) Serial.println("[WiFi] Associado; aguardando IPv4 por DHCP.");
    else if (fase > 0) {
      Serial.print("[WiFi] Ainda sem IP. Ultimo motivo de desconexao: ");
      Serial.println(fase);
    } else Serial.println("[WiFi] Iniciando conexao; painel ainda indisponivel.");
  } else {
    Serial.print("Painel: http://");
    Serial.println(WiFi.localIP());
  }
}

void mostrarChave() {
  if (!chavePronta) { Serial.println("A chave aparece depois de conectar ao Wi-Fi."); return; }
  Serial.print("Chave do painel: ");
  Serial.println(chavePainel);
  Serial.println("Copie so os 32 caracteres. Nao publique essa chave.");
}

void mostrarStatus() {
  Serial.print("Estado: "); Serial.print(nomeEstado());
  Serial.print(" | Som: "); Serial.print(somHabilitado ? "ligado" : "mudo");
  Serial.print(" | Pomodoro: "); Serial.print(pomodoro.nomeFase());
  Serial.print(pomodoro.pausado() ? " (pausado)" : "");
  Serial.print(" | Segundos restantes: "); Serial.println(pomodoro.restanteSegundos());
}

void mostrarAjuda() {
  Serial.println("BOOT: 1 clique = carinho, 2 = triste, 3 = tonto; segurar 1 s = voz.");
  Serial.println("DeskBuddy: um comando por linha, 921600 baud, New Line.");
  Serial.println("temp / umidade / ambiente = DHT22 | mic = teste de nivel | voz = capturar com agente USB");
  Serial.println("pomodoro = foco 25 min + pausa 5 min | teste = 10 s + 5 s");
  Serial.println("pausar | continuar | cancelar | status | ip | chave");
  Serial.println("pc = CPU/RAM na OLED por 5 segundos");
  Serial.println("n = normal | f = feliz | s = sono | t = tonto | oi | mudo | som | ?");
  Serial.println("Sono e apenas visual; o timer continua. Reiniciar cancela o ciclo.");
}

// Aceita frases conhecidas; nao envia texto a uma IA ou a um shell.
bool perguntaSaude(const String& cmd) {
  char frase[80];
  if (cmd.length() >= sizeof(frase)) return false;
  strcpy(frase, cmd.c_str());
  size_t n = strlen(frase);
  while (n && strchr(" ?!.", frase[n-1])) frase[--n] = 0;
  const char* p = frase;
  if (!strncmp(p,"buddy, ",7)) p += 7;
  else if (!strncmp(p,"buddy ",6)) p += 6;
  return !strcmp(p,"qual a saúde do meu computador") || !strcmp(p,"qual a saude do meu computador")
      || !strcmp(p,"qual é a saúde do meu computador") || !strcmp(p,"qual e a saude do meu computador")
      || !strcmp(p,"saude") || !strcmp(p,"saúde");
}

bool perguntaAmbiente(const String& cmd) {
  String frase = cmd;
  frase.replace("á", "a"); frase.replace("é", "e");
  frase.replace("ã", "a"); frase.replace("ç", "c");
  if (frase.startsWith("buddy, ")) frase.remove(0, 7);
  else if (frase.startsWith("buddy ")) frase.remove(0, 6);
  while (frase.length() && strchr(" ?!.", frase[frase.length()-1])) frase.remove(frase.length()-1);
  return frase == "temp" || frase == "temperatura" || frase == "umidade" || frase == "ambiente" ||
         frase == "como esta a temperatura" || frase == "qual a temperatura" ||
         frase == "qual e a temperatura" || frase == "qual a temperatura ambiente" ||
         frase == "como esta a umidade" || frase == "qual a umidade" ||
         frase == "qual e a umidade" || frase == "esta calor aqui";
}

char resumoSaude[116];
// A Serial e o painel chamam a mesma funcao.
bool executarComando(String comando) {
  atualizarPomodoro(millis());
  comando.trim();
  comando.toLowerCase();
  if (perguntaSaude(comando)) comando = "pc";
  if (perguntaAmbiente(comando)) comando = "ambiente";
  if (comando == "?") { mostrarAjuda(); ultimaResposta = "Ajuda exibida na Serial."; return true; }
  if (comando == "status") { mostrarStatus(); return true; }
  if (comando == "ip") { mostrarRede(); return true; }
  if (comando == "chave") { mostrarChave(); return true; }  // Bloqueado na API.

  if (comando == "ambiente") {
    mostrandoAmbiente = true; inicioAmbiente = millis();
    atualizarDHT(millis());
    if (isfinite(tempAmbiente) && isfinite(umidadeAmbiente)) {
      snprintf(resumoAmbiente, sizeof(resumoAmbiente), "Ambiente: %.1f C | Umidade: %.1f%%", tempAmbiente, umidadeAmbiente);
      ultimaResposta = resumoAmbiente;
      Serial.printf("@AMBIENTE %.1f %.1f\n", tempAmbiente, umidadeAmbiente); // o agente fala a leitura
    } else {
      ultimaResposta = "DHT22 sem leitura valida. Confira a ligacao no D27.";
      Serial.println("@AMBIENTE erro");
    }
  } else if (comando == "pc") {
    mostrandoPC = true;
    inicioPC = millis();
    if (pc.online(millis())) {
      char temp[24] = "sem sensor";
      if (pc.tempDecimos >= 0) snprintf(temp, sizeof(temp), "%d.%d C", pc.tempDecimos/10, pc.tempDecimos%10);
      snprintf(resumoSaude, sizeof(resumoSaude), "CPU %u.%u%% | RAM %u.%u%% | Temp. CPU: %s",
               pc.cpu/10, pc.cpu%10, pc.ram/10, pc.ram%10, temp);
      ultimaResposta = resumoSaude;
    } else ultimaResposta = "PC sem dados recentes. Inicie o agente no computador.";
  } else if (comando == "pomodoro" || comando == "teste") {
    const bool teste = comando == "teste";
    if (!pomodoro.iniciar(millis(), teste ? TESTE_FOCO_MS : FOCO_MS,
                          teste ? TESTE_DESCANSO_MS : DESCANSO_MS)) {
      ultimaResposta = "Ja existe um ciclo. Pause, continue ou cancele antes de iniciar outro.";
      return false;
    }
    trocarEstado(ESTADO_NORMAL);
    iniciarFala(FALA_ENTENDI, sizeof(FALA_ENTENDI) / sizeof(FALA_ENTENDI[0]));
    ultimaResposta = teste ? "Teste iniciado: foco 10 s, depois pausa 5 s." : "Pomodoro iniciado. Acompanhe o tempo na tela.";
  } else if (comando == "pausar") {
    if (!pomodoro.pausar()) { ultimaResposta = "Nao ha um timer rodando para pausar."; return false; }
    ultimaResposta = "Timer pausado.";
  } else if (comando == "continuar") {
    if (!pomodoro.continuar(millis())) { ultimaResposta = "Nao ha um timer pausado para continuar."; return false; }
    ultimaResposta = "Timer retomado.";
  } else if (comando == "cancelar") {
    if (!pomodoro.ativo()) { ultimaResposta = "Nenhum ciclo ativo para cancelar."; return false; }
    pomodoro.cancelar(); pararFala(); trocarEstado(ESTADO_NORMAL);
    ultimaResposta = "Ciclo cancelado.";
  } else if (comando == "mudo") {
    somHabilitado = false; pararFala(); ultimaResposta = "Som desligado, inclusive alertas do timer.";
  } else if (comando == "som") {
    somHabilitado = true;
    iniciarFala(FALA_OI, sizeof(FALA_OI) / sizeof(FALA_OI[0]));
    ultimaResposta = "Som ligado.";
  } else if (comando == "oi") {
    trocarEstado(ESTADO_FELIZ);
    inicioOi = millis();
    oiTemporario = true;
    iniciarFala(FALA_OI, sizeof(FALA_OI) / sizeof(FALA_OI[0]));
    ultimaResposta = "Oi! Buddy feliz por 3 segundos.";
  } else if (comando == "n") {
    trocarEstado(ESTADO_NORMAL);
    iniciarFala(FALA_ENTENDI, sizeof(FALA_ENTENDI) / sizeof(FALA_ENTENDI[0]));
    ultimaResposta = "Expressao normal.";
  } else if (comando == "f") {
    trocarEstado(ESTADO_FELIZ);
    iniciarFala(FALA_FELIZ, sizeof(FALA_FELIZ) / sizeof(FALA_FELIZ[0]));
    ultimaResposta = "Buddy feliz!";
  } else if (comando == "s") {
    trocarEstado(ESTADO_SONO);
    iniciarFala(FALA_SONO, sizeof(FALA_SONO) / sizeof(FALA_SONO[0]));
    ultimaResposta = "Sono visual: timer e rede continuam ligados.";
  } else if (comando == "t") {
    trocarEstado(ESTADO_TONTO);
    iniciarFala(FALA_TONTO, sizeof(FALA_TONTO) / sizeof(FALA_TONTO[0]));
    ultimaResposta = "Buddy tonto!";
  } else {
    reagirConfuso();
    ultimaResposta = "Comando desconhecido. Use ? na Serial.";
    return false;
  }
  if (comando != "pc") mostrandoPC = false;
  if (comando != "ambiente") mostrandoAmbiente = false;
  mostrandoNivelMic = mostrandoAvisoVoz = false;
  mostrandoConfuso = false; // Uma nova acao reconhecida remove a interrogacao.
  mostrandoResposta = false;
  telaSuja = true;
  Serial.println(ultimaResposta);
  return true;
}

// Diagnostico: 1 kHz por 2 s direto no I2S, sem serial. Se sair limpo, o amplificador e a fiacao estao certos.
void tocarTesteAmp() {
  if (capturandoMic || aguardandoVoz) { Serial.println("Microfone ocupado."); return; }
  falante.setPins(PIN_AMP_BCLK, PIN_AMP_LRC, PIN_AMP_DIN, -1);
  if (!falante.begin(I2S_MODE_STD, 16000, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO)) {
    Serial.println("Falha ao iniciar I2S de saida (teste).");
    return;
  }
  int16_t bloco[160];
  for (int b = 0; b < 200; b++) { // 200 blocos x 160 amostras = 2 s
    for (int i = 0; i < 160; i++) {
      const float t = (b * 160 + i) / 16000.0f;
      bloco[i] = static_cast<int16_t>(8000.0f * sinf(2.0f * 3.14159265f * 1000.0f * t));
    }
    falante.write(reinterpret_cast<const uint8_t*>(bloco), sizeof(bloco));
  }
  falante.end();
  Serial.println("Teste de amplificador concluido.");
}

// Teste do OLED ("tela teste"): borda, diagonais e blocos, sem linhas horizontais.
// Se aparecerem riscos horizontais aqui, o problema e o display/fiacao, nao o desenho dos olhos.
bool pedidoTesteTela = false;
uint32_t fimTesteTela = 0;
void desenharTesteTela() {
  tela.clearDisplay();
  tela.drawRect(0, 0, 128, 64, SSD1306_WHITE);
  tela.drawLine(0, 0, 127, 63, SSD1306_WHITE);
  tela.drawLine(0, 63, 127, 0, SSD1306_WHITE);
  tela.fillRect(2, 2, 10, 10, SSD1306_WHITE);
  tela.fillRect(116, 52, 10, 10, SSD1306_WHITE);
  tela.display();
}

void lerComandos() {
  static char linha[480];
  static size_t tamanho = 0;
  static bool descartar = false;
  // Durante a fala o PC envia um quadro a cada 10 ms: precisa de leitura mais larga para nao perder bytes.
  // Le tambem durante a escuta: senao o comando "voz" fica preso atras da fila de linhas.
  const int limiteBytes = falandoAudio ? 4096 : 512;
  for (int bytes = 0; bytes < limiteBytes && Serial.available() > 0; bytes++) {
    const char c = static_cast<char>(Serial.read());
    if (c == '\r') continue;
    if (c == '\n') {
      if (descartar) Serial.println("Linha longa demais: maximo 479 bytes.");
      else if (tamanho > 0) {
        linha[tamanho] = '\0';
        if (strncmp(linha, "usb ", 4) == 0) {
          char c[10], r[10], u[10], t[10], temp[10] = "", extra[2];
          int n = sscanf(linha + 4, "%9s %9s %9s %9s %9s %1s", c,r,u,t,temp,extra);
          if ((n != 4 && n != 5) || !pc.atualizar(c,r,u,t,millis(),temp))
            Serial.println("Amostra USB invalida.");
        } else if (!strcmp(linha, "agente_voz")) {
          agenteVozVisto = true; ultimoAgenteVoz = millis();
        } else if (!strcmp(linha, "mic")) {
          if (!iniciarMicrofone(true)) Serial.println(ultimaResposta);
        } else if (!strcmp(linha, "escuta on")) {
          escutaAtiva = true;
        } else if (!strcmp(linha, "escuta off")) {
          escutaAtiva = false;
        } else if (!strcmp(linha, "chamou")) {
          // "Zé" veio com a pergunta na mesma frase: o agente responde sem nova captura.
          if (capturandoMic && capturaEscuta) { microfone.end(); capturandoMic = false; capturaEscuta = false; }
          if (!capturandoMic) {
            aguardandoVoz = true; inicioEsperaVoz = millis();
            marcarInteracao(millis());
          }
        } else if (!strcmp(linha, "tela teste")) {
          pedidoTesteTela = true;
          Serial.println("Teste de tela por 8 s: confira a borda, as diagonais e os blocos.");
        } else if (!strcmp(linha, "voz")) {
          if (!iniciarMicrofone(false)) Serial.println(ultimaResposta);
        } else if (!strcmp(linha, "@SPEAK_BEGIN")) {
          // A escuta pode ter reaberto o microfone entre vozresp e esta linha: encerra antes de tocar.
          if (capturandoMic && capturaEscuta) { microfone.end(); capturandoMic = false; capturaEscuta = false; }
          // O I2S e compartilhado sequencialmente.
          if (!capturandoMic && !aguardandoVoz) {
            falante.setPins(PIN_AMP_BCLK, PIN_AMP_LRC, PIN_AMP_DIN, -1);
            falandoAudio = falante.begin(I2S_MODE_STD, 16000, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
            quadrosFala = falhasFala = 0;
            if (!falandoAudio) Serial.println("Falha ao iniciar I2S de saida.");
          }
        } else if (!strncmp(linha, "@SPEAK_AUDIO ", 13)) {
          if (falandoAudio) {
            size_t n = 0;
            const size_t entrada = strlen(linha + 13);
            quadrosFala++;
            if (mbedtls_base64_decode(bufferFala, sizeof(bufferFala), &n,
                                      reinterpret_cast<const unsigned char*>(linha + 13), entrada) == 0 && n > 0) {
              for (size_t i = 0; i < n; i++) pcmFala[i] = ulawParaPcm(bufferFala[i]);
              falante.write(reinterpret_cast<const uint8_t*>(pcmFala), n * sizeof(int16_t));
            } else {
              falhasFala++;
            }
          }
        } else if (!strcmp(linha, "@SPEAK_END")) {
          if (falandoAudio) {
            falante.end(); falandoAudio = false;
            Serial.printf("Fala: %lu quadros, %lu falhas\n", quadrosFala, falhasFala);
          }
        } else if (!strcmp(linha, "teste_amp")) {
          tocarTesteAmp();
        } else if (!strncmp(linha, "vozresp ", 8)) {
          // Resposta do Claude vinda do agente PC; so aceita durante uma captura pendente.
          if (aguardandoVoz) {
            aguardandoVoz = false;
            marcarInteracao(millis());
            trocarEstado(ESTADO_FELIZ); // respondeu: expressao feliz
            strncpy(textoResposta, linha + 8, sizeof(textoResposta) - 1);
            textoResposta[sizeof(textoResposta) - 1] = '\0';
            mostrandoResposta = true; inicioResposta = millis();
            mostrandoAmbiente = mostrandoPC = mostrandoConfuso = mostrandoNivelMic = mostrandoAvisoVoz = false;
            telaSuja = true;
            Serial.println(textoResposta);
          }
        } else if (!strcmp(linha, "vozfim")) {
          // Silencio ou nada entendido na conversa: encerra a captura sem expressao de erro.
          if (aguardandoVoz) { aguardandoVoz = false; telaSuja = true; marcarInteracao(millis()); }
        } else if (!strncmp(linha, "vozcmd ", 7)) {
          // Apenas resposta a uma captura iniciada nesta placa; lista fechada.
          if (aguardandoVoz) {
            aguardandoVoz = false; telaSuja = true;
            const String cmd = linha + 7;
            const char* permitidos[] = {"ambiente", "pc", "oi", "n", "f", "s", "t", "pomodoro", "pausar", "continuar", "cancelar", "mudo", "som"};
            bool permitido = false;
            for (const char* item : permitidos) if (cmd == item) permitido = true;
            marcarInteracao(millis());
            if (permitido) {
              if (!executarComando(cmd)) Serial.println(ultimaResposta);
            } else {
              // Nao entendeu ou o Claude falhou: expressao de confusao, sem tela de erro.
              reagirConfuso();
              Serial.println("Nao entendi a pergunta.");
            }
          }
        } else if (!executarComando(String(linha))) Serial.println(ultimaResposta);
      }
      tamanho = 0; descartar = false;
      if (!falandoAudio) return; // na fala, continua lendo as proximas linhas nesta passada
      continue;
    }
    if (descartar) continue;
    if (tamanho < sizeof(linha) - 1) linha[tamanho++] = c;
    else descartar = true;
  }
}

// HTTP: a pagina nao contem segredos. Leitura e controle exigem chave.
void cabecalhosHTTP() {
  servidor.sendHeader("Cache-Control", "no-store");
  servidor.sendHeader("X-Content-Type-Options", "nosniff");
  servidor.sendHeader("X-Frame-Options", "DENY");
  servidor.sendHeader("Referrer-Policy", "no-referrer");
  servidor.sendHeader("Content-Security-Policy",
    "default-src 'self'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
    "connect-src 'self'; img-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action 'self'");
}

bool autorizarHTTP() {
  const String recebida = servidor.header("X-Buddy-Token");
  bool autorizada = chavePronta && recebida.length() == 32;
  if (autorizada) {
    uint8_t diferenca = 0;
    for (size_t i = 0; i < 32; i++) diferenca |= recebida[i] ^ chavePainel[i];
    autorizada = diferenca == 0;
  }
  if (!autorizada) servidor.send(401, "application/json", "{\"message\":\"Chave invalida. Consulte a Serial.\"}");
  return autorizada;
}

void responderStatusHTTP() {
  cabecalhosHTTP();
  if (!autorizarHTTP()) return;
  atualizarPomodoro(millis());
  char json[768];
  char dadosPC[160];
  char dadosAmbiente[96];
  if (isfinite(tempAmbiente) && isfinite(umidadeAmbiente))
    snprintf(dadosAmbiente, sizeof(dadosAmbiente), "{\"temp_c\":%.1f,\"humidity\":%.1f}", tempAmbiente, umidadeAmbiente);
  else snprintf(dadosAmbiente, sizeof(dadosAmbiente), "{\"temp_c\":null,\"humidity\":null}");
  if (pc.online(millis())) {
    char tempJSON[16] = "null";
    if (pc.tempDecimos >= 0) snprintf(tempJSON,sizeof(tempJSON),"%d.%d",pc.tempDecimos/10,pc.tempDecimos%10);
    snprintf(dadosPC, sizeof(dadosPC), "{\"online\":true,\"cpu\":%u.%u,\"ram\":%u.%u,\"used_mib\":%lu,\"total_mib\":%lu,\"temp_c\":%s}",
      pc.cpu / 10, pc.cpu % 10, pc.ram / 10, pc.ram % 10,
      static_cast<unsigned long>(pc.usadaMiB), static_cast<unsigned long>(pc.totalMiB), tempJSON);
  } else snprintf(dadosPC, sizeof(dadosPC), "{\"online\":false}");
  const String ip = WiFi.localIP().toString();
  snprintf(json, sizeof(json),
    "{\"phase\":\"%s\",\"active\":%s,\"paused\":%s,\"remaining\":%lu,"
    "\"total\":%lu,\"emotion\":\"%s\",\"sound\":%s,\"ip\":\"%s\","
    "\"focus_default\":%lu,\"break_default\":%lu,\"message\":\"%s\",\"pc\":%s,\"environment\":%s}",
    pomodoro.nomeFase(), pomodoro.ativo() ? "true" : "false",
    pomodoro.pausado() ? "true" : "false",
    static_cast<unsigned long>(pomodoro.restanteSegundos()),
    static_cast<unsigned long>(pomodoro.totalSegundos()),
    nomeEstado(), somHabilitado ? "true" : "false", ip.c_str(),
    static_cast<unsigned long>(FOCO_MS / 1000),
    static_cast<unsigned long>(DESCANSO_MS / 1000), ultimaResposta, dadosPC, dadosAmbiente);
  servidor.send(200, "application/json", json);
}

void responderComandoHTTP() {
  cabecalhosHTTP();
  if (!autorizarHTTP()) return;
  const uint32_t agora = millis();
  if (recebeuComandoWeb && agora - ultimoComandoWeb < 250) {
    servidor.send(429, "application/json", "{\"message\":\"Aguarde um instante entre os comandos.\"}");
    return;
  }
  recebeuComandoWeb = true;
  ultimoComandoWeb = agora;
  String comando = servidor.arg("cmd");
  comando.trim();
  comando.toLowerCase();
  // Lista fechada. Nunca executa texto arbitrario, shell, URL ou programa.
  if (perguntaSaude(comando)) comando = "pc";
  if (perguntaAmbiente(comando)) comando = "ambiente";
  const char* permitidos[] = {
    "pomodoro", "teste", "pausar", "continuar", "cancelar",
    "n", "f", "s", "t", "oi", "mudo", "som", "pc", "ambiente", "voz"
  };
  bool permitido = false;
  if (comando.length() <= 31) {
    for (const char* item : permitidos) if (comando == item) permitido = true;
  }
  if (!permitido) {
    reagirConfuso();
    servidor.send(400, "application/json", "{\"message\":\"Comando nao permitido no painel.\"}");
    return;
  }
  bool ok;
  if (comando == "voz") {  // microfone pelo painel: mesmo fluxo do BOOT
    ok = iniciarMicrofone(false);
    if (ok) ultimaResposta = "Ouvindo: fale agora.";
  } else {
    ok = executarComando(comando);
  }
  char json[256];
  // ultimaResposta e sempre um literal nosso, nunca texto enviado pelo cliente.
  snprintf(json, sizeof(json), "{\"message\":\"%s\"}", ultimaResposta);
  servidor.send(ok ? 200 : 409, "application/json", json);
}

// Texto digitado no painel: vai ao agente do PC pela serial (hora, Pomodoro, Gmail, apps, Claude...).
void responderTextoHTTP() {
  cabecalhosHTTP();
  if (!autorizarHTTP()) return;
  if (!agenteVozVisto || millis() - ultimoAgenteVoz > 10000) {
    servidor.send(409, "application/json", "{\"message\":\"Agente do PC nao esta conectado.\"}");
    return;
  }
  if (capturandoMic || aguardandoVoz) {
    servidor.send(409, "application/json", "{\"message\":\"O Buddy esta ocupado. Tente de novo.\"}");
    return;
  }
  String texto = servidor.arg("texto");
  texto.trim();
  String limpo;
  for (size_t i = 0; i < texto.length() && limpo.length() < 100; i++) {
    const unsigned char c = static_cast<unsigned char>(texto[i]);
    if (c >= 32 && c != 127) limpo += static_cast<char>(c);  // mantem UTF-8 (acentos); tira quebras e controles
  }
  if (limpo.length() == 0) {
    servidor.send(400, "application/json", "{\"message\":\"Digite algo para o Buddy.\"}");
    return;
  }
  marcarInteracao(millis());
  aguardandoVoz = true; inicioEsperaVoz = millis();  // o agente responde com vozcmd/vozresp, como na voz
  telaSuja = true;
  Serial.print("@TEXTO "); Serial.println(limpo);
  servidor.send(202, "application/json", "{\"message\":\"Enviado ao agente do PC.\"}");
}

void receberPC() {
  cabecalhosHTTP();
  if (!autorizarHTTP()) return;
  const uint32_t agora = millis();
  if (pc.recebeu && agora - pc.atualizadaEm < 1000) {
    servidor.send(429, "application/json", "{\"message\":\"Envie no maximo uma amostra por segundo.\"}");
    return;
  }
  const String cpu = servidor.arg("cpu"), ram = servidor.arg("ram");
  const String usada = servidor.arg("used_mib"), total = servidor.arg("total_mib");
  const String temp = servidor.arg("temp_dc");
  if (!pc.atualizar(cpu.c_str(), ram.c_str(), usada.c_str(), total.c_str(), agora, temp.c_str())) {
    servidor.send(400, "application/json", "{\"message\":\"Metricas invalidas.\"}");
    return;
  }
  if (mostrandoPC) telaSuja = true;
  servidor.send(200, "application/json", "{\"message\":\"Metricas recebidas.\"}");
}

void configurarRotas() {
  const char* cabecalhos[] = {"X-Buddy-Token"};
  servidor.collectHeaders(cabecalhos, 1);
  servidor.on("/", HTTP_GET, []() {
    cabecalhosHTTP();
    servidor.send_P(200, "text/html; charset=utf-8", PAGINA_PAINEL);
  });
  servidor.on("/api/status", HTTP_GET, responderStatusHTTP);
  servidor.on("/api/pc", HTTP_POST, receberPC);
  servidor.on("/api/command", HTTP_POST, responderComandoHTTP);
  servidor.on("/api/texto", HTTP_POST, responderTextoHTTP);
  servidor.onNotFound([]() {
    cabecalhosHTTP();
    servidor.send(404, "application/json", "{\"message\":\"Rota ou metodo nao disponivel.\"}");
  });
}

void iniciarWiFi() {
  wifiConfigurado = strlen(WIFI_SSID) > 0 && strlen(WIFI_PASSWORD) > 0;
  configurarRotas();
  if (!wifiConfigurado) { WiFi.mode(WIFI_OFF); mostrarRede(); return; }
  WiFi.onEvent([](WiFiEvent_t evento, WiFiEventInfo_t info) {
    if (evento == ARDUINO_EVENT_WIFI_STA_CONNECTED) {
      etapaRadio.store(-1);
      Serial.println("[WiFi] Associado ao AP de 2,4 GHz; aguardando IPv4.");
    } else if (evento == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
      etapaRadio.store(-2);
      Serial.println("[WiFi] IPv4 recebido.");
    } else if (evento == ARDUINO_EVENT_WIFI_STA_LOST_IP) {
      etapaRadio.store(-1);
      Serial.println("[WiFi] Perdeu o IPv4.");
    } else if (evento == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
      const int motivo = info.wifi_sta_disconnected.reason;
      etapaRadio.store(motivo);
      Serial.print("[WiFi] Desconectou. Motivo: "); Serial.println(motivo);
      if (motivo == 15 || motivo == 204)
        Serial.println("[WiFi] Timeout na negociacao das chaves WPA; ainda nao e DHCP.");
    }
  });
  WiFi.mode(WIFI_STA);  // Nao cria access point aberto nem rede de fallback.
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.println("Conectando ao Wi-Fi sem esperar em um while...");
}

void atualizarWiFi() {
  if (!wifiConfigurado) return;
  const bool conectado = etapaRadio.load() == -2 && WiFi.status() == WL_CONNECTED;
  if (conectado != wifiConectado) {
    wifiConectado = conectado;
    telaSuja = true;
    if (conectado) {
      // Gera depois de o radio Wi-Fi estar ativo, fonte de entropia do ESP32.
      if (!chavePronta) {
        for (size_t i = 0; i < 4; i++) {
          snprintf(chavePainel + i * 8, 9, "%08lx",
                   static_cast<unsigned long>(esp_random()));
        }
        chavePronta = true;
      }
      servidor.begin();
      servidorAtivo = true;
      mostrarRede();
      mostrarChave();
    } else {
      if (servidorAtivo) servidor.stop();
      servidorAtivo = false;
      Serial.println("Wi-Fi caiu; o Pomodoro continua. Tentaremos reconectar.");
    }
  }
  // O driver cuida da reconexao. Nao derrubar associacao enquanto espera DHCP.
}

void atualizarBrincadeiras(uint32_t agora) {
  const bool ocioso = estadoAtual == ESTADO_NORMAL && !falaEmAndamento && !falandoAudio &&
                      !capturandoMic && !aguardandoVoz && agora - ultimaInteracao >= TEMPO_OCIOSO_MS;
  ociosoAgora = ocioso;
  sonolento = ocioso && agora - ultimaInteracao >= TEMPO_OCIOSO_MS + 25000; // ~45 s; dorme aos 60 s
  if (!ocioso) {
    if (brincadeira != BRINCA_NENHUMA) { brincadeira = BRINCA_NENHUMA; telaSuja = true; }
    return;
  }
  if (sonolento) {
    if (brincadeira != BRINCA_BOCEJO) { brincadeira = BRINCA_BOCEJO; telaSuja = true; }
    return;
  }
  if (brincadeira == BRINCA_BOCEJO) { brincadeira = BRINCA_NENHUMA; telaSuja = true; }
  if (brincadeira != BRINCA_NENHUMA && agora >= fimBrincadeira) {
    brincadeira = BRINCA_NENHUMA; telaSuja = true;
    proximaBrincadeira = agora + 8000 + random(0, 8000);
  }
  if (brincadeira == BRINCA_NENHUMA && agora >= proximaBrincadeira) {
    brincadeira = static_cast<Brincadeira>(1 + random(5)); // esconder, sorriso, assobio, olhar de lado ou pulinho
    fimBrincadeira = agora + 3000;
    if (brincadeira == BRINCA_ASSOVIO) iniciarFala(MELODIA_ASSOBIO, sizeof(MELODIA_ASSOBIO) / sizeof(MELODIA_ASSOBIO[0]));
    telaSuja = true;
  }
}

void atualizarOlhos(uint32_t agora) {
  if (estadoAtual == ESTADO_SONO) return;  // Nao e deep sleep.
  atualizarBrincadeiras(agora);
  if (agora - ultimoOlhar >= (ociosoAgora ? 900 : INTERVALO_OLHAR_MS)) { // ocioso: olhar mais rapido
    ultimoOlhar = agora;
    indiceOlhar = (indiceOlhar + 1) % 4;
    telaSuja = true;
  }
  if (!olhosFechados && agora - ultimaPiscada >= INTERVALO_PISCADA_MS) {
    olhosFechados = true;
    inicioPiscada = agora;
    ultimaPiscada = agora;
    telaSuja = true;
  } else if (olhosFechados && agora - inicioPiscada >= DURACAO_PISCADA_MS) {
    olhosFechados = false;
    telaSuja = true;
  }
}

void atualizarTela() {
  static uint32_t segundosAnteriores = UINT32_MAX;
  const uint32_t segundos = pomodoro.restanteSegundos();
  if (segundos != segundosAnteriores) {
    segundosAnteriores = segundos;
    telaSuja = true;
  }
  if (!telaSuja) return;
  if ((capturandoMic && !capturaEscuta) || aguardandoVoz) {
    tela.clearDisplay(); tela.setTextColor(SSD1306_WHITE); tela.setTextSize(1);
    tela.setCursor(16, 8); tela.print(capturandoMic ? "Ouvindo..." : "Processando...");
    tela.drawRoundRect(54, 20, 20, 20, 7, SSD1306_WHITE);
    tela.drawLine(64, 40, 64, 47, SSD1306_WHITE);
    tela.drawLine(57, 47, 71, 47, SSD1306_WHITE);
    tela.setCursor(12, 50); if (!pomodoro.ativo()) tela.print(capturandoMic ? "Fale agora" : "Aguarde o agente");
  } else if (mostrandoResposta) {
    // Linhas de 21 caracteres, ate 6 linhas (texto limitado a 120 pelo agente).
    tela.clearDisplay(); tela.setTextColor(SSD1306_WHITE); tela.setTextSize(1);
    for (int i = 0; i < 6; i++) {
      char bloco[22] = "";
      strncpy(bloco, textoResposta + i * 21, 21);
      bloco[21] = '\0';
      if (!bloco[0]) break;
      tela.setCursor(2, 2 + i * 10); tela.print(bloco);
    }
  } else if (mostrandoAvisoVoz || mostrandoNivelMic || mostrandoAmbiente) {
    tela.clearDisplay(); tela.setTextColor(SSD1306_WHITE); tela.setTextSize(1);
    if (mostrandoAvisoVoz) {
      tela.setCursor(4, 12); tela.print("Voz indisponivel");
      tela.setCursor(4, 28); tela.print("Confira o agente");
      tela.setCursor(4, 40); tela.print("ou teste: mic");
    } else if (mostrandoNivelMic) {
      tela.setCursor(4, 4); tela.print("MIC I2S - TESTE");
      tela.setCursor(4, 20); tela.print("RMS: "); tela.print(nivelMic);
      tela.setCursor(4, 34); tela.print("Pico: "); tela.print(picoMic);
      tela.drawRect(4, 47, 120, 7, SSD1306_WHITE);
      tela.fillRect(5, 48, min(118UL, (unsigned long)(picoMic * 118UL / 32768UL)), 5, SSD1306_WHITE);
    } else {
      tela.setCursor(4, 2); tela.print("TEMPERATURA AMBIENTE");
      if (isfinite(tempAmbiente) && isfinite(umidadeAmbiente)) {
        tela.setTextSize(2); tela.setCursor(12, 16); tela.print(tempAmbiente, 1); tela.print(" C");
        tela.setTextSize(1); tela.setCursor(8, 40); tela.print("Umidade: "); tela.print(umidadeAmbiente, 1); tela.print("%");
      } else {
        tela.setCursor(6, 20); tela.print("DHT22 sem leitura");
        tela.setCursor(6, 36); tela.print("Confira o D27");
      }
    }
  } else if (mostrandoPC) {
    tela.clearDisplay();
    tela.setTextColor(SSD1306_WHITE);
    tela.setTextSize(1);
    char textoPC[32];
    if (pc.online(millis())) {
      snprintf(textoPC, sizeof(textoPC), "CPU %u.%u%%", pc.cpu / 10, pc.cpu % 10);
      tela.setCursor(10, 6); tela.print(textoPC);
      snprintf(textoPC, sizeof(textoPC), "RAM %u.%u%%", pc.ram / 10, pc.ram % 10);
      tela.setCursor(10, 21); tela.print(textoPC);
      if (pc.tempDecimos >= 0)
        snprintf(textoPC, sizeof(textoPC), "Temp CPU %d.%d C", pc.tempDecimos/10, pc.tempDecimos%10);
      else snprintf(textoPC, sizeof(textoPC), "Temp CPU: sem sensor");
      tela.setCursor(4, 36); tela.print(textoPC);
    } else {
      tela.setCursor(16, 18); tela.print("PC desconectado");
      tela.setCursor(16, 34); tela.print("Inicie o agente");
    }
  } else desenharOlhos();
  // Tela limpa: rede e som ficam no painel e na Serial, nao sobre os olhos.
  if (mostrandoConfuso) {
    tela.setCursor(116, 0);
    tela.print("?");
  }
  if (pomodoro.ativo()) {
    char texto[24];
    snprintf(texto, sizeof(texto), "%s %s%02lu:%02lu",
      pomodoro.fase() == Pomodoro::Fase::FOCO ? "F" : "P",
      pomodoro.pausado() ? "|| " : "",
      static_cast<unsigned long>(segundos / 60),
      static_cast<unsigned long>(segundos % 60));
    // Fonte padrao de 6 px por caractere, centralizada no rodape.
    tela.setCursor((128 - static_cast<int>(strlen(texto)) * 6) / 2, 56);
    tela.print(texto);
  }
  tela.display();  // I2C e sincrono. Esta versao nao e um sistema hard real-time.
  telaSuja = false;
}

constexpr uint8_t PIN_BOOT = 0;
constexpr uint32_t JANELA_CLIQUES_MS = 400;
const PassoSom BIP_CARINHO[] = {{1450, 130}};
const PassoSom BIP_TRISTE[] = {{800, 180}, {0, 70}, {530, 250}};

void reagirAosCliques(uint8_t cliques) {
  if (cliques == 3) { executarComando("t"); return; }
  if (cliques != 1 && cliques != 2) return;
  bool carinho = cliques == 1;
  mostrandoPC = mostrandoConfuso = mostrandoAmbiente = mostrandoNivelMic = mostrandoAvisoVoz = false;
  trocarEstado(carinho ? ESTADO_FELIZ : ESTADO_TRISTE);
  if (carinho) iniciarFala(BIP_CARINHO, 1);
  else iniciarFala(BIP_TRISTE, 3);
  telaSuja = true;
  ultimaResposta = carinho ? "Recebi carinho!" : "Buddy triste.";
  Serial.println(ultimaResposta);
}

void lerBotaoBuddy(uint32_t agora) {
  static int anterior = HIGH, estavel = HIGH;
  static uint32_t mudouEm = 0, soltouEm = 0, pressionouEm = 0;
  static bool longo = false;
  static uint8_t cliques = 0;
  int leitura = digitalRead(PIN_BOOT);
  // Fecha o grupo apos uma pausa, nunca no meio de outro aperto.
  if (cliques && estavel == HIGH && anterior == HIGH &&
      agora - soltouEm >= JANELA_CLIQUES_MS) {
    reagirAosCliques(cliques);
    cliques = 0;
  }
  if (leitura != anterior) { anterior = leitura; mudouEm = agora; }
  if (leitura != estavel && agora - mudouEm >= 30) {
    estavel = leitura;
    if (estavel == LOW) { pressionouEm = agora; longo = false; marcarInteracao(agora); }
    else {
      if (!longo && cliques < 4) ++cliques;
      soltouEm = agora;
    }
  }
  if (estavel == LOW && leitura == LOW && !longo && agora - pressionouEm >= 1000) {
    longo = true; cliques = 0;
    iniciarMicrofone(false);
  }
}

void setup() {
  Serial.setRxBufferSize(8192); // a fala envia ~43 KB/s; o I2S bloqueia por alguns ms e o buffer precisa absorver
  Serial.begin(BAUD_USB);
  dht.begin();
  ultimaLeituraDHT = millis();
  pinMode(PIN_BOOT, INPUT_PULLUP);
  digitalWrite(PIN_BUZZER, LOW);
  pinMode(PIN_BUZZER, OUTPUT);
  if (!Wire.begin(PIN_SDA, PIN_SCL, 100000)) return;
  Wire.setTimeOut(25);
  if (!tela.begin(SSD1306_SWITCHCAPVCC, 0x3C, true, false)) return;
  telaPronta = true;
  trocarEstado(ESTADO_NORMAL);
  iniciarWiFi();
  mostrarAjuda();
  atualizarTela();
  iniciarFala(FALA_OI, sizeof(FALA_OI) / sizeof(FALA_OI[0]));
}

void loop() {
  delay(1);
  if (!telaPronta) {
    const uint32_t agora = millis();
    if (agora - ultimoAvisoErro >= 2000) {
      ultimoAvisoErro = agora;
      Serial.println("Falha ao preparar OLED. Rede e sons nao foram iniciados.");
    }
    return;
  }
  // Exclusividade curta para o I2S: evita bips e atrasos de HTTP/OLED durante audio.
  // O Pomodoro recupera o tempo transcorrido apos a captura.
  if (capturandoMic) {
    lerComandos(); // pode trocar a escuta pela captura do "voz"
    if (capturandoMic && !capturaEscuta) { capturarBlocoMic(); return; } // voz/teste: I2S exclusivo
    if (capturandoMic) capturarBlocoMic(); // um bloco da escuta; o resto do loop continua (DHT, OLED, expressoes)
  }
  atualizarPomodoro(millis());
  atualizarWiFi();
  // WebServer e simples e sincrono: clientes lentos podem atrasar este loop.
  if (servidorAtivo) servidor.handleClient();
  lerComandos();
  if (capturandoMic && !capturaEscuta) return; // "voz" iniciou captura de fala: I2S exclusivo
  lerBotaoBuddy(millis()); // BOOT tambem interrompe a escuta (iniciarMicrofone encerra o trecho)
  if (capturandoMic && !capturaEscuta) return; // BOOT longo iniciou captura de voz
  atualizarPomodoro(millis());
  // Depois dos comandos/eventos, para nao usar tempo anterior a uma transicao.
  const uint32_t agora = millis();
  atualizarFala(agora);
  if (oiTemporario && agora - inicioOi >= DURACAO_OI_MS) {
    trocarEstado(ESTADO_NORMAL);
    telaSuja = true;
  }
  if ((estadoAtual == ESTADO_FELIZ || estadoAtual == ESTADO_TRISTE || estadoAtual == ESTADO_TONTO) &&
      agora - inicioEstado >= DURACAO_REACAO_MS) {
    trocarEstado(ESTADO_NORMAL);
    telaSuja = true;
  }
  atualizarConfuso(agora);
  if (estadoAtual != ESTADO_SONO && agora - ultimaInteracao >= TEMPO_SONO_MS) {
    trocarEstado(ESTADO_SONO); telaSuja = true;
    iniciarFala(FALA_SONO, sizeof(FALA_SONO) / sizeof(FALA_SONO[0])); // dormir automatico tambem faz som
  }
  atualizarDHT(agora);
  if (mostrandoAmbiente && agora - inicioAmbiente >= 8000) { mostrandoAmbiente = false; telaSuja = true; }
  if (mostrandoNivelMic && agora - inicioNivelMic >= 8000) { mostrandoNivelMic = false; telaSuja = true; }
  if (mostrandoAvisoVoz && agora - inicioAvisoVoz >= 4000) { mostrandoAvisoVoz = false; telaSuja = true; }
  if (mostrandoResposta && agora - inicioResposta >= 12000) { mostrandoResposta = false; telaSuja = true; }
  if (aguardandoVoz && agora - inicioEsperaVoz >= 20000) {
    aguardandoVoz = false; avisoVoz("Agente nao respondeu a tempo.");
  }
  if (mostrandoPC && agora - inicioPC >= 5000) { mostrandoPC = false; telaSuja = true; }
  atualizarOlhos(agora);
  // OLED so desenha com o I2S parado: na escuta, isso acontece entre os trechos de 2 s.
  if (pedidoTesteTela && !capturandoMic) {
    pedidoTesteTela = false;
    desenharTesteTela();
    fimTesteTela = agora + 8000;
  }
  if (fimTesteTela) {
    if (agora >= fimTesteTela) { fimTesteTela = 0; telaSuja = true; }
  } else if (!capturandoMic) {
    atualizarTela();
  }
  // Escuta continua: so com o agente ativo e sem pergunta em andamento. Por ultimo, depois da tela.
  if (!capturandoMic && escutaAtiva && agenteVozVisto && millis() - ultimoAgenteVoz < 10000 && !aguardandoVoz && !falandoAudio) {
    iniciandoEscuta = true;
    iniciarMicrofone(false);
    iniciandoEscuta = false;
  }
}

