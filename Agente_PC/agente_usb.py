"""Telemetria e reconhecimento de voz do microfone fisico do DeskBuddy."""
from __future__ import annotations

import argparse
import queue
import sys
import threading
from pathlib import Path
import time
import serial
from serial.tools.list_ports import comports
from agente_buddy import coletar
import subprocess

from voz import BAUD, Captura, chamada, frase_hora, interpretar, interpretar_app, transcrever
from claude_resposta import ErroResposta, perguntar, sanitizar_resposta
from gmail_resumo import resumo_emails
from fala_local import ErroFala, enviar_fala, sintetizar
import os

MODELO_PADRAO = Path(__file__).parent / "modelos" / "vosk-model-small-pt-0.3"


def carregar_modelo(caminho: Path):
    try:
        from vosk import Model, SetLogLevel
        if not caminho.is_dir():
            raise FileNotFoundError(caminho)
        SetLogLevel(-1)
        print("Carregando modelo de voz local...")
        return Model(str(caminho))
    except Exception as exc:
        print(f"Voz desativada: {exc}")
        print("Instale o Vosk e extraia o modelo PT em modelos/vosk-model-small-pt-0.3.")
        print("A telemetria continua funcionando normalmente.")
        return None


def abrir_app(nome, comando):
    """Abre um programa da lista fixa (sem shell). Devolve a frase para falar e mostrar."""
    try:
        subprocess.Popen(comando)
        return f"Abrindo {nome}."
    except OSError as exc:
        print("Falha ao abrir", nome, ":", exc)
        return f"Nao consegui abrir {nome}."


def enviar(s, comando):
    s.write((comando + "\n").encode("ascii"))


def processar_texto(texto):
    """Devolve (cmd, resposta): comando local, ou frase a falar; (None, None) se nada a fazer."""
    app = interpretar_app(texto)
    if app:
        resposta = abrir_app(*app)
        print(resposta)
        return None, resposta
    hora = frase_hora(texto)
    if hora:
        return None, hora
    cmd = interpretar(texto)
    if cmd == "pc":
        return None, resumo_pc()
    if cmd == "email":
        return None, resumo_emails()
    if cmd is not None or not texto:
        return cmd, None
    print("Perguntando ao Claude...")
    try:
        return None, perguntar(texto)
    except ErroResposta as exc:
        print("Claude indisponivel:", exc)
        return None, None


prazo_ambiente = 0.0  # ate quando esperar a leitura do DHT (linha @AMBIENTE)
ultima_coleta = {}  # ultimas metricas do PC enviadas ao aparelho (cpu, ram, temp)


def resumo_pc():
    """Frase falada com CPU, memoria e temperatura do PC (a ultima amostra enviada, se houver)."""
    try:
        d = ultima_coleta or coletar()
        partes = [f"Processador em {int(d['cpu']) / 10:.0f} por cento",
                  f"memoria em {int(d['ram']) / 10:.0f} por cento"]
        if "temp_dc" in d:
            partes.append(f"temperatura de {int(d['temp_dc']) / 10:.0f} graus")
        return ", ".join(partes) + "."
    except Exception as exc:
        print("Erro ao ler o PC:", exc)
        return "Nao consegui ler o computador."


def falar(s, texto):
    """Fala pelo alto-falante do aparelho."""
    print("Resposta:", texto)
    try:
        pcm = sintetizar(texto)
        enviar_fala(lambda linha: enviar(s, linha), pcm)
    except ErroFala as exc:
        print("Fala indisponivel:", exc)


def responder(s, cmd, resposta):
    global prazo_ambiente
    if cmd == "ambiente":
        # O aparelho le o DHT e responde com "@AMBIENTE t h"; a fala sai quando ela chegar.
        enviar(s, "vozcmd ambiente")
        prazo_ambiente = time.monotonic() + 4
    elif cmd:
        enviar(s, "vozcmd " + cmd)
        continuar_conversa(s, 0.3)
    elif resposta:
        enviar(s, "vozresp " + sanitizar_resposta(resposta))
        falar(s, resposta)
        continuar_conversa(s, 1.2)  # 1,2 s: deixa a fala terminar no aparelho antes de reabrir o microfone
    else:
        enviar(s, "vozcmd erro")


def continuar_conversa(s, pausa):
    """Reabre o microfone depois de uma resposta, para continuar a conversa sem BOOT."""
    time.sleep(pausa)
    print("Ouvindo de novo (fique em silencio para encerrar)...")
    enviar(s, "voz")


def _ler_teclado(fila):
    """Thread: coloca na fila cada linha digitada no terminal."""
    for linha in sys.stdin:
        texto = linha.strip()
        if texto:
            fila.put(texto)


def main():
    global prazo_ambiente
    parser = argparse.ArgumentParser(description="DeskBuddy por USB: metricas e voz local.")
    parser.add_argument("--porta", help="Ex.: COM5")
    parser.add_argument("--modelo", type=Path, default=MODELO_PADRAO)
    parser.add_argument("--sem-voz", action="store_true")
    parser.add_argument("--escuta", action="store_true",
                        help="Liga a escuta continua da palavra 'Zé' (experimental; o BOOT pode falhar com ela ligada).")
    args = parser.parse_args()
    print("Portas:", ", ".join(p.device for p in comports()) or "nenhuma")
    porta = args.porta or input("Porta do Buddy (ex.: COM5): ").strip()
    modelo = None if args.sem_voz else carregar_modelo(args.modelo)
    captura = Captura()
    inicio_captura = 0.0
    # Leitura em bytes com enquadramento por newline; nao descartar audio da UART.
    pendente = bytearray()
    descartar_linha = False
    # Perguntas digitadas no terminal: uma thread le o teclado, e o loop principal processa (serial so na thread principal).
    digitadas = queue.Queue()
    threading.Thread(target=_ler_teclado, args=(digitadas,), daemon=True).start()
    with serial.Serial(porta, BAUD, timeout=0.05, write_timeout=2) as s:
        time.sleep(2)
        coletar()
        proxima_metrica = proximo_heartbeat = 0.0
        print("CPU/RAM ativos. Consulte pc pelo painel ou por voz.")
        if modelo:
            if args.escuta:
                print('Escuta da palavra "Zé" ligada (experimental). Diga "Zé" e depois a pergunta.')
            else:
                print("Segure BOOT por 1 segundo, solte e fale quando aparecer Ouvindo.")
                print('Para testar a escuta da palavra "Zé", rode com --escuta.')
            print("Audio processado em memoria e nao gravado. O TEXTO reconhecido e enviado ao Claude (Anthropic) para resposta, exceto comandos locais do aparelho.")
            if os.environ.get("DESKBUDDY_BACKEND", "cli").lower() == "api" and not os.environ.get("ANTHROPIC_API_KEY"):
                print("AVISO: DESKBUDDY_BACKEND=api sem ANTHROPIC_API_KEY; perguntas livres vao falhar.")
        print("Ou digite uma pergunta aqui e tecle Enter (sai na tela e na voz do Buddy).")
        print("Ctrl+C para sair.")
        while True:
            # Texto digitado: mesmo caminho da voz (comandos locais, hora, apps ou Claude).
            while True:
                try:
                    texto_digitado = digitadas.get_nowait()
                except queue.Empty:
                    break
                print("Voce digitou:", texto_digitado)
                try:
                    cmd, resposta = processar_texto(texto_digitado)
                except Exception as exc:
                    print("Erro ao processar:", exc)
                    cmd, resposta = None, None
                responder(s, cmd, resposta)
                proximo_heartbeat = 0.0
            dados = s.read(min(s.in_waiting or 1, 8192))
            for b in dados:
                if b != 10:
                    if not descartar_linha:
                        if len(pendente) < 2048:
                            pendente.append(b)
                        else:
                            pendente.clear()
                            descartar_linha = True
                            if captura.ativo:
                                captura.invalido = True
                    continue
                if descartar_linha:
                    descartar_linha = False
                    pendente.clear()
                    continue
                linha = bytes(pendente).rstrip(b"\r")
                pendente.clear()
                if linha.startswith(b"@ESCUTA_BEGIN"):
                    # Trecho curto de escuta: so procura a palavra "Zé", sem mensagem na tela.
                    captura.iniciar(linha)
                    inicio_captura = time.monotonic()
                elif linha.startswith(b"@ESCUTA_ABORT"):
                    captura.abortar()
                elif linha.startswith(b"@ESCUTA_END"):
                    pcm = captura.finalizar(linha)
                    if pcm is not None and modelo is not None:
                        try:
                            texto = transcrever(modelo, pcm)
                            print("Escuta:", repr(texto))  # diagnostico: o que o Vosk ouviu
                            resto = chamada(texto)
                            if resto is not None:
                                print("Chamou o Zé.")
                                if resto:
                                    # Pergunta na mesma frase: responde agora, sem nova captura.
                                    enviar(s, "chamou")
                                    try:
                                        cmd, resposta = processar_texto(resto)
                                    except Exception as exc:
                                        print("Erro ao processar:", exc)
                                        cmd, resposta = None, None
                                    responder(s, cmd, resposta)
                                else:
                                    enviar(s, "voz")  # so a chamada: abre a captura de 8 s
                        except Exception as exc:
                            print("Erro na escuta:", exc)
                    proximo_heartbeat = 0.0
                elif linha.startswith(b"@VOICE_BEGIN"):
                    captura.iniciar(linha)
                    inicio_captura = time.monotonic()
                    print("Ouvindo...")
                elif linha.startswith(b"@AUDIO "):
                    captura.adicionar(linha)
                elif linha.startswith(b"@VOICE_END"):
                    pcm = captura.finalizar(linha)
                    cmd = None
                    resposta = None
                    texto = ""
                    if pcm is not None and modelo is not None:
                        try:
                            print("Processando...")
                            texto = transcrever(modelo, pcm)
                            print("Reconhecido:", texto or "(sem fala reconhecida)")
                            app = interpretar_app(texto)
                            if app:
                                resposta = abrir_app(*app)
                                print(resposta)
                            else:
                                cmd = interpretar(texto)
                                if cmd == "pc":
                                    cmd, resposta = None, resumo_pc()
                                elif cmd == "email":
                                    cmd, resposta = None, resumo_emails()
                                elif cmd is None and texto:
                                    print("Perguntando ao Claude...")
                                    resposta = perguntar(texto)
                        except ErroResposta as exc:
                            print("Claude indisponivel:", exc)
                        except Exception as exc:
                            print("Erro no reconhecimento:", exc)
                    else:
                        print("Captura incompleta ou modelo indisponivel.")
                    if not texto and cmd is None and resposta is None:
                        # Silencio: encerra a conversa sem reabrir o microfone e sem cara de erro.
                        enviar(s, "vozfim")
                        print("Silencio: conversa encerrada. Use BOOT ou digite para voltar.")
                    else:
                        responder(s, cmd, resposta)
                    proximo_heartbeat = 0.0
                elif linha.startswith(b"@TEXTO "):
                    # Texto digitado no painel web do aparelho: mesmo caminho do teclado e da voz.
                    texto_painel = linha[7:].decode("utf-8", errors="replace").strip()
                    if texto_painel:
                        print("Painel:", texto_painel)
                        try:
                            cmd, resposta = processar_texto(texto_painel)
                        except Exception as exc:
                            print("Erro ao processar:", exc)
                            cmd, resposta = None, None
                        responder(s, cmd, resposta)
                        proximo_heartbeat = 0.0
                elif linha.startswith(b"@AMBIENTE "):
                    prazo_ambiente = 0.0
                    partes = linha.decode("ascii", errors="replace").split()
                    try:
                        t, h = float(partes[1]), float(partes[2])
                        falar(s, f"Temperatura de {t:.1f} graus e umidade de {h:.0f} por cento.".replace(".", ","))
                        continuar_conversa(s, 1.2)
                    except (IndexError, ValueError):
                        falar(s, "Nao consegui ler o sensor.")
                elif linha == b"@VOICE_ABORT":
                    captura.abortar()
                    print("ESP32 informou falha de captura.")
                elif linha:
                    print(linha.decode("utf-8", errors="replace"))
            agora = time.monotonic()
            if prazo_ambiente and agora > prazo_ambiente:
                prazo_ambiente = 0.0
                falar(s, "Nao consegui ler o sensor.")
            if captura.ativo and agora - inicio_captura > 12:
                captura.abortar()
                print("Tempo de captura excedido. Tente novamente.")
                enviar(s, "vozcmd erro")
            # Heartbeat sempre, mesmo durante a escuta: o firmware recusa "voz" se o agente parecer ausente por 10 s.
            if modelo and agora >= proximo_heartbeat:
                enviar(s, "agente_voz")
                if args.escuta:
                    enviar(s, "escuta on")  # o firmware inicia com a escuta desligada
                proximo_heartbeat = agora + 3
            if not captura.ativo:
                if agora >= proxima_metrica:
                    try:
                        d = coletar()
                        ultima_coleta.clear()
                        ultima_coleta.update(d)
                        campos = [d[k] for k in ("cpu", "ram", "used_mib", "total_mib")]
                        if "temp_dc" in d:
                            campos.append(d["temp_dc"])
                        enviar(s, "usb " + " ".join(campos))
                    except ValueError as exc:
                        print("Metricas invalidas:", exc)
                    proxima_metrica = agora + 2


if __name__ == "__main__":
    try:
        main()
    except serial.SerialException as e:
        print("Confira a porta e feche o Monitor Serial:", e)
    except KeyboardInterrupt:
        print("\nAgente encerrado.")
