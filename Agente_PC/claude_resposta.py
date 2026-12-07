"""Envio das perguntas de voz ao Claude. Unico modulo do agente que usa a rede.

A chave vem da variavel de ambiente ANTHROPIC_API_KEY; nunca fica no codigo.
"""
from __future__ import annotations

import json
import os
import shutil
import subprocess
import unicodedata
import urllib.error
import urllib.request

URL = "https://api.anthropic.com/v1/messages"
MODELO_PADRAO = "claude-haiku-5-5"
LIMITE_RESPOSTA = 120
LIMITE_FALA = 400
TIMEOUT = 15
TIMEOUT_CLI = 60
INSTRUCOES = (
    "Voce e o DeskBuddy, um assistente de mesa. Responda em portugues do Brasil, "
    "em texto simples, sem markdown, em no maximo duas frases curtas e com ate 120 caracteres."
)


class ErroResposta(Exception):
    """Falha ao obter resposta do Claude (sem chave, rede, HTTP ou resposta vazia)."""


def sanitizar_resposta(texto: str) -> str:
    """Remove acentos e caracteres fora de ASCII, colapsa espacos e limita o tamanho para o OLED."""
    texto = unicodedata.normalize("NFKD", texto).encode("ascii", "ignore").decode("ascii")
    texto = " ".join(texto.split())
    return texto[:LIMITE_RESPOSTA].rstrip()


def montar_requisicao(pergunta: str, modelo: str) -> dict:
    return {
        "model": modelo,
        "max_tokens": 150,
        "system": INSTRUCOES,
        "messages": [{"role": "user", "content": pergunta}],
    }


def perguntar(pergunta: str, modelo: str | None = None) -> str:
    """Usa o Claude Code (assinatura Pro) por padrao; DESKBUDDY_BACKEND=api usa a API paga."""
    if os.environ.get("DESKBUDDY_BACKEND", "cli").lower() == "api":
        return perguntar_api(pergunta, modelo=modelo)
    return perguntar_cli(pergunta, modelo=modelo)


def perguntar_cli(pergunta: str, modelo: str | None = None) -> str:
    executavel = shutil.which("claude")
    if not executavel:
        raise ErroResposta("Claude Code nao encontrado; instale e faca login com sua conta Pro")
    modelo = modelo or os.environ.get("DESKBUDDY_MODELO", MODELO_PADRAO)
    # Argumentos em lista (sem shell); a pergunta vai pela entrada padrao, nao pela linha de comando.
    try:
        r = subprocess.run(
            # --tools "" desliga busca na web, terminal e arquivos: so conversa.
            [executavel, "-p", "--model", modelo, "--tools", "", "--system-prompt", INSTRUCOES],
            input=pergunta, capture_output=True, text=True, encoding="utf-8",
            timeout=TIMEOUT_CLI,
        )
    except (subprocess.SubprocessError, OSError) as exc:
        raise ErroResposta(f"falha ao chamar o Claude Code: {exc}") from exc
    if r.returncode != 0:
        raise ErroResposta(f"Claude Code saiu com codigo {r.returncode}")
    texto = " ".join(r.stdout.split())[:LIMITE_FALA]
    if not texto:
        raise ErroResposta("resposta vazia")
    return texto


def perguntar_api(pergunta: str, chave: str | None = None, modelo: str | None = None) -> str:
    chave = chave or os.environ.get("ANTHROPIC_API_KEY", "")
    if not chave:
        raise ErroResposta("defina a variavel ANTHROPIC_API_KEY")
    modelo = modelo or os.environ.get("DESKBUDDY_MODELO", MODELO_PADRAO)
    corpo = json.dumps(montar_requisicao(pergunta, modelo)).encode("utf-8")
    req = urllib.request.Request(
        URL,
        data=corpo,
        method="POST",
        headers={
            "content-type": "application/json",
            "x-api-key": chave,
            "anthropic-version": "2023-06-01",
        },
    )
    try:
        with urllib.request.urlopen(req, timeout=TIMEOUT) as resp:
            dados = json.loads(resp.read().decode("utf-8"))
    except urllib.error.HTTPError as exc:
        raise ErroResposta(f"HTTP {exc.code}") from exc
    except (urllib.error.URLError, OSError, ValueError) as exc:
        raise ErroResposta(f"falha de rede: {exc}") from exc
    partes = [b.get("text", "") for b in dados.get("content", []) if b.get("type") == "text"]
    # Texto original (com acentos) para a voz; a tela usa sanitizar_resposta().
    texto = " ".join(" ".join(partes).split())[:LIMITE_FALA]
    if not texto:
        raise ErroResposta("resposta vazia")
    return texto
