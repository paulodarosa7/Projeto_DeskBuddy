"""Protocolo de captura e comandos locais; sem shell, sem rede, sem gravar audio."""
from __future__ import annotations

import base64
import binascii
import json
import re
import unicodedata

TAXA = 16000
BLOCOS = 400  # 8 segundos de captura (20 ms por bloco); era 200 (4 s), cortava frases
BYTES_BLOCO = 640
BAUD = 921600


def normalizar(texto: str) -> str:
    texto = unicodedata.normalize("NFD", texto.casefold())
    texto = "".join(c for c in texto if unicodedata.category(c) != "Mn")
    texto = " ".join(re.findall(r"[a-z0-9]+", texto))
    return re.sub(r"^(?:buddy|badi|bade|body)\s+", "", texto).strip()


COMANDOS = {
    "ambiente": (
        "temperatura", "umidade", "ambiente", "temperatura ambiente", "temperatura e umidade",
        "como esta a temperatura", "como esta a temperatura ambiente", "qual a temperatura",
        "qual e a temperatura", "qual a temperatura ambiente", "qual e a temperatura ambiente",
        "qual a temperatura aqui", "qual e a temperatura aqui", "como esta a umidade",
        "qual a umidade", "qual e a umidade", "esta calor aqui", "esta calor", "quantos graus",
        "quantos graus esta fazendo", "quantos graus esta", "qual a temperatura do ambiente",
        "me diga a temperatura", "me fala a temperatura", "qual a temperatura e umidade",
    ),
    "pc": ("pc", "computador", "como esta meu pc", "como esta o meu pc", "como esta meu computador",
           "como esta o meu computador", "qual a saude do meu computador", "qual e a saude do meu computador",
           "mostrar computador", "mostrar pc"),
    "oi": ("oi", "ola", "oi buddy", "ola buddy", "bom dia", "boa tarde"),
    "n": ("normal", "voltar ao normal"),
    "f": ("feliz", "fica feliz", "fique feliz"),
    "s": ("boa noite", "dormir", "sono", "vai dormir"),
    "t": ("tonto", "fica tonto"),
    "pomodoro": ("pomodoro", "iniciar pomodoro", "iniciar o pomodoro", "comecar pomodoro", "comecar o pomodoro"),
    "pausar": ("pausar", "pausar pomodoro", "pausar o pomodoro", "pausar timer"),
    "continuar": ("continuar", "continuar pomodoro", "continuar o pomodoro", "retomar pomodoro"),
    "cancelar": ("cancelar", "cancelar pomodoro", "cancelar o pomodoro", "cancelar timer"),
    "mudo": ("mudo", "silencio", "desligar som", "desligar o som", "modo silencioso"),
    "som": ("som", "ligar som", "ligar o som", "ativar som", "ativar o som"),
}


# Palavras que mostram que "temperatura"/"umidade" se refere ao ambiente do aparelho, e nao a outra cidade.
LUGARES_AMBIENTE = {"quarto", "sala", "casa", "ambiente", "aqui", "daqui", "agora", "esta", "fazendo"}


def _comando_pomodoro(palavras: set[str]) -> str | None:
    """Pomodoro por palavras soltas: aceita variacoes como 'inicia o pomodoro' ou 'pausa o timer'."""
    if not palavras & {"pomodoro", "timer"} or "nao" in palavras:  # "nao cancelar pomodoro" nao aciona nada
        return None
    if palavras & {"pausar", "pausa", "pausado"}:
        return "pausar"
    if palavras & {"continuar", "continua", "retomar", "retoma"}:
        return "continuar"
    if palavras & {"cancelar", "cancela"}:
        return "cancelar"
    if palavras & {"iniciar", "inicia", "inicie", "comecar", "comeca", "ligar", "liga"}:
        return "pomodoro"
    return None


def _pergunta_email(palavras: set[str]) -> bool:
    """Resumo de e-mails nao lidos: 'tem email novo', 'resumo do gmail'. Nao aciona para enviar/responder."""
    if palavras & {"enviar", "envia", "envie", "mandar", "manda", "mande", "escreva", "escrever", "responder", "responde"}:
        return False
    return bool(palavras & {"email", "emails", "e-mail", "e-mails", "mail", "mails", "gmail", "correio"})


def _pergunta_pc(palavras: set[str]) -> bool:
    """Pergunta sobre o computador: 'computador'/'pc' com verbo de estado, ou processador/memoria com 'uso'/'qual'."""
    if "nao" in palavras:
        return False
    if palavras & {"computador", "pc"} and palavras & {"como", "qual", "mostrar", "mostra", "saude", "uso", "esta"}:
        return True
    return bool(palavras & {"processador", "cpu", "memoria", "ram"}) and bool(palavras & {"uso", "qual", "como", "mostrar", "mostra"})


def interpretar(texto: str) -> str | None:
    frase = normalizar(texto)
    for comando, frases in COMANDOS.items():
        if frase in frases:
            return comando
    palavras = set(frase.split())
    comando_pomodoro = _comando_pomodoro(palavras)
    if comando_pomodoro:
        return comando_pomodoro  # "inicia o pomodoro", "pausa o pomodoro", "cancela o timer"...
    if _pergunta_pc(palavras):
        return "pc"  # "como esta o pc", "qual o uso da memoria"
    if _pergunta_email(palavras):
        return "email"  # "tem email novo?" -> resumo via Gmail
    if palavras & {"temperatura", "umidade"} and palavras & LUGARES_AMBIENTE:
        return "ambiente"  # "coloque a temperatura do quarto"
    return None


DIAS_SEMANA = ["segunda-feira", "terca-feira", "quarta-feira", "quinta-feira",
               "sexta-feira", "sabado", "domingo"]
MESES = ["janeiro", "fevereiro", "marco", "abril", "maio", "junho", "julho",
         "agosto", "setembro", "outubro", "novembro", "dezembro"]


def frase_hora(texto: str, agora=None) -> str | None:
    """Responde hora e data a partir do relogio do PC. Devolve None se a frase nao for sobre isso."""
    import datetime
    palavras = set(normalizar(texto).split())
    agora = agora or datetime.datetime.now()
    partes = []
    pede_hora = "horas" in palavras or ("hora" in palavras and palavras & {"que", "agora", "sao"})
    if pede_hora:
        if agora.minute == 0:
            partes.append(f"Sao {agora.hour} horas em ponto.")
        else:
            partes.append(f"Sao {agora.hour} horas e {agora.minute} minutos.")
    pede_data = "data" in palavras or ("dia" in palavras and "hoje" in palavras)
    if pede_data:
        partes.append(f"Hoje e {DIAS_SEMANA[agora.weekday()]}, {agora.day} de {MESES[agora.month - 1]}.")
    return " ".join(partes) or None


# Apps que a voz pode abrir. Lista fixa: nada vindo da fala vira comando.
APPS = {
    "bloco de notas": ["notepad.exe"],
    "calculadora": ["calc.exe"],
    "paint": ["mspaint.exe"],
    "explorador": ["explorer.exe"],
    "navegador": ["msedge.exe"],
}


def interpretar_app(texto: str) -> tuple[str, list[str]] | None:
    """'abrir o bloco de notas' -> ('bloco de notas', ['notepad.exe']); senao None."""
    palavras = normalizar(texto).split()
    verbos = ("abrir", "abre", "abra")
    for i, palavra in enumerate(palavras):
        if palavra in verbos:
            alvo = " ".join(palavras[i + 1:])  # "pode abrir o navegador" -> "o navegador"
            for artigo in ("o ", "a "):
                if alvo.startswith(artigo):
                    alvo = alvo[len(artigo):]
                    break
            comando = APPS.get(alvo)
            return (alvo, list(comando)) if comando else None
    return None


class Captura:
    """Rejeita amostras truncadas, duplicadas, fora de ordem ou grandes demais."""
    def __init__(self):
        self.ativo = False
        self.invalido = False
        self.blocos: list[bytes] = []
        self.esperado = BLOCOS
        self.escuta = False

    def iniciar(self, linha: bytes) -> bool:
        partes = linha.strip().split(b" ")
        ok = (len(partes) == 3 and partes[0] in (b"@VOICE_BEGIN", b"@ESCUTA_BEGIN")
              and partes[1] == b"16000" and partes[2].isdigit() and 0 < int(partes[2]) <= BLOCOS)
        self.ativo = ok
        self.escuta = ok and partes[0] == b"@ESCUTA_BEGIN"
        self.esperado = int(partes[2]) if ok else 0
        self.invalido = not ok
        self.blocos.clear()
        return self.ativo

    def adicionar(self, linha: bytes) -> None:
        if not self.ativo or self.invalido:
            return
        try:
            _, numero, dados = linha.split(b" ", 2)
            if len(numero) > 3 or int(numero) != len(self.blocos) or len(self.blocos) >= self.esperado:
                raise ValueError("sequencia")
            if len(dados) != 4 * ((BYTES_BLOCO + 2) // 3):
                raise ValueError("tamanho base64")
            bloco = base64.b64decode(dados, validate=True)
            if len(bloco) != BYTES_BLOCO:
                raise ValueError("tamanho pcm")
            self.blocos.append(bloco)
        except (ValueError, binascii.Error):
            self.invalido = True

    def finalizar(self, linha: bytes) -> bytes | None:
        fim = f"@{'ESCUTA' if self.escuta else 'VOICE'}_END {self.esperado}".encode("ascii")
        ok = self.ativo and not self.invalido and linha.strip() == fim and len(self.blocos) == self.esperado
        dados = b"".join(self.blocos) if ok else None
        self.abortar()
        return dados

    def abortar(self) -> None:
        self.ativo = False
        self.invalido = False
        self.blocos.clear()


def transcrever(modelo, pcm: bytes) -> str:
    from vosk import KaldiRecognizer
    rec = KaldiRecognizer(modelo, TAXA)
    partes = []
    for i in range(0, len(pcm), 8000):
        if rec.AcceptWaveform(pcm[i:i+8000]):
            partes.append(json.loads(rec.Result()).get("text", ""))
    partes.append(json.loads(rec.FinalResult()).get("text", ""))
    return " ".join(x for x in partes if x).strip()


PALAVRAS_CHAMADA = ("ze", "jose")  # "Zé" e "José" (o Vosk costuma ouvir "josé"); so palavra inteira
# Nao usar "se", "de" etc.: palavras curtas comuns que casariam por engano.


def chamada(texto: str) -> str | None:
    """Se a frase contem 'Zé' (ou 'José'), retorna o que veio depois dele (pode ser vazio); senao None."""
    palavras = normalizar(texto).split()
    for i, palavra in enumerate(palavras):
        if palavra in PALAVRAS_CHAMADA:
            return " ".join(palavras[i + 1:])
    return None
