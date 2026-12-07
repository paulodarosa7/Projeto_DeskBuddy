"""Sintese de voz local (Windows System.Speech) e envio do audio ao ESP32 em quadros.

Sem rede: o texto da resposta nunca sai do PC por este modulo.
"""
from __future__ import annotations

import base64
import os
import subprocess
import tempfile
import time
import wave
from pathlib import Path

TAXA = 16000
AMOSTRAS_QUADRO = 320       # 20 ms a 16 kHz
BYTES_QUADRO = AMOSTRAS_QUADRO  # 1 byte por amostra depois da compressao mu-law
QUADROS_ANTECIPADOS = 5     # 100 ms iniciais sem espera; a rajada precisa caber no buffer serial do ESP32
DURACAO_QUADRO = 0.020
TIMEOUT_SINTESE = 20

# Script executado pelo PowerShell; o texto entra por variavel de ambiente (sem injecao).
_SCRIPT = r"""
Add-Type -AssemblyName System.Speech
$s = New-Object System.Speech.Synthesis.SpeechSynthesizer
if ($env:DB_VOZ) { $s.SelectVoice($env:DB_VOZ) } else {
  $voz = $s.GetInstalledVoices() | Where-Object { $_.VoiceInfo.Culture.Name -eq 'pt-BR' } | Select-Object -First 1
  if ($voz) { $s.SelectVoice($voz.VoiceInfo.Name) }
}
$fmt = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo(16000, [System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen, [System.Speech.AudioFormat.AudioChannel]::Mono)
$s.SetOutputToWaveFile($env:DB_WAV, $fmt)
$s.Speak($env:DB_TEXTO)
$s.Dispose()
"""


class ErroFala(Exception):
    pass


# Voz masculina pt-BR do Piper (pt_BR-faber-medium). Se o arquivo nao existir, cai no Windows.
PIPER_VOZ = Path(__file__).parent / "piper" / "voces" / "pt_BR-faber-medium.onnx"
_voz_piper = None


def _sintetizar_piper(texto: str) -> bytes:
    """Piper gera 22,05 kHz; reamostra para 16 kHz mono 16 bits, o formato do ESP32."""
    global _voz_piper
    import io
    import numpy as np
    try:
        from piper_tts import PiperVoice
    except ImportError:
        from piper import PiperVoice  # nome antigo do pacote
    if _voz_piper is None:
        _voz_piper = PiperVoice.load(str(PIPER_VOZ))
    buf = io.BytesIO()
    with wave.open(buf, "wb") as w:
        _voz_piper.synthesize_wav(texto, w)
    buf.seek(0)
    with wave.open(buf, "rb") as w:
        taxa, canais = w.getframerate(), w.getnchannels()
        dados = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2")
    if canais != 1 or dados.size == 0:
        raise ErroFala("saida do Piper invalida")
    if taxa == TAXA:
        return dados.astype("<i2").tobytes()
    novos = int(dados.size * TAXA / taxa)
    reamostrado = np.interp(np.linspace(0, dados.size - 1, novos), np.arange(dados.size), dados)
    return np.clip(reamostrado, -32768, 32767).astype("<i2").tobytes()


def sintetizar(texto: str) -> bytes:
    """Retorna PCM 16 kHz, 16 bits, mono, a partir do texto (Piper, ou Windows se o Piper falhar)."""
    if not texto.strip():
        raise ErroFala("texto vazio")
    if PIPER_VOZ.exists():
        try:
            return _sintetizar_piper(texto)
        except Exception as exc:  # qualquer falha do Piper cai no Windows
            print("Piper indisponivel, usando voz do Windows:", exc)
    return _sintetizar_windows(texto)


def _sintetizar_windows(texto: str) -> bytes:
    with tempfile.TemporaryDirectory() as pasta:
        arquivo = Path(pasta) / "fala.wav"
        ambiente = dict(os.environ, DB_WAV=str(arquivo), DB_TEXTO=texto)
        # DESKBUDDY_VOZ=Microsoft Daniel Desktop escolhe uma voz especifica do Windows.
        if os.environ.get("DESKBUDDY_VOZ"):
            ambiente["DB_VOZ"] = os.environ["DESKBUDDY_VOZ"]
        try:
            subprocess.run(
                ["powershell", "-NoProfile", "-NonInteractive", "-Command", _SCRIPT],
                env=ambiente, check=True, capture_output=True, timeout=TIMEOUT_SINTESE,
            )
        except (subprocess.SubprocessError, OSError) as exc:
            raise ErroFala(f"sintese falhou: {exc}") from exc
        try:
            with wave.open(str(arquivo), "rb") as w:
                if (w.getframerate(), w.getsampwidth(), w.getnchannels()) != (TAXA, 2, 1):
                    raise ErroFala("formato de audio inesperado")
                return w.readframes(w.getnframes())
        except (wave.Error, EOFError) as exc:
            raise ErroFala(f"WAV invalido: {exc}") from exc


def _ulaw_amostra(s: int) -> int:
    """G.711 mu-law: amostra com sinal de 16 bits -> 1 byte."""
    sinal = 0x80 if s < 0 else 0
    s = min(abs(s), 32635) + 132
    expoente, mascara = 7, 0x4000
    while expoente > 0 and not (s & mascara):
        expoente -= 1
        mascara >>= 1
    mantissa = (s >> (expoente + 3)) & 0x0F
    return ~(sinal | (expoente << 4) | mantissa) & 0xFF


def comprimir_ulaw(pcm: bytes) -> bytes:
    """PCM 16 bits little-endian -> mu-law 8 bits (metade da taxa serial)."""
    amostras = memoryview(pcm).cast("h")
    return bytes(_ulaw_amostra(s) for s in amostras)


def quadros(ulaw: bytes) -> list[str]:
    """Converte mu-law em linhas do protocolo: @SPEAK_AUDIO <b64> por quadro."""
    linhas = []
    for i in range(0, len(ulaw), BYTES_QUADRO):
        bloco = ulaw[i:i + BYTES_QUADRO]
        if len(bloco) < BYTES_QUADRO:
            bloco = bloco + b"\xff" * (BYTES_QUADRO - len(bloco))  # 0xFF = silencio em mu-law
        linhas.append("@SPEAK_AUDIO " + base64.b64encode(bloco).decode("ascii"))
    return linhas


def enviar_fala(escrever, pcm: bytes) -> None:
    """Envia o audio respeitando o tempo real: o ESP32 toca 20 ms por quadro."""
    escrever("@SPEAK_BEGIN")
    inicio = time.monotonic()
    for n, linha in enumerate(quadros(comprimir_ulaw(pcm))):
        escrever(linha)
        if n >= QUADROS_ANTECIPADOS:
            alvo = inicio + (n - QUADROS_ANTECIPADOS + 1) * DURACAO_QUADRO
            espera = alvo - time.monotonic()
            if espera > 0:
                time.sleep(espera)
    escrever("@SPEAK_END")
