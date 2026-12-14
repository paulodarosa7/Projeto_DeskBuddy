"""Resumo dos e-mails nao lidos pela Gmail API, so leitura (escopo gmail.readonly).

Credenciais: baixe o arquivo OAuth de "App para computador" no Google Cloud e salve como
credenciais_gmail.json nesta pasta. Na primeira vez abre o navegador para autorizar; o token
fica em token_gmail.json (nao compartilhe nem envie ao Git).
"""
from __future__ import annotations

from collections import Counter
from pathlib import Path

PASTA = Path(__file__).parent
CREDENCIAIS = PASTA / "credenciais_gmail.json"
TOKEN = PASTA / "token_gmail.json"
ESCOPOS = ["https://www.googleapis.com/auth/gmail.readonly"]
MAX_MENSAGENS = 20  # quantas mensagens nao lidas olhar para montar o resumo
MAX_NOME = 30


class ErroGmail(Exception):
    pass


def _servico():
    try:
        from google.auth.transport.requests import Request
        from google.oauth2.credentials import Credentials
        from google_auth_oauthlib.flow import InstalledAppFlow
        from googleapiclient.discovery import build
    except ImportError as exc:
        raise ErroGmail("bibliotecas do Google nao instaladas") from exc
    if not CREDENCIAIS.exists():
        raise ErroGmail("falta o arquivo credenciais_gmail.json na pasta Agente_PC")
    creds = Credentials.from_authorized_user_file(str(TOKEN), ESCOPOS) if TOKEN.exists() else None
    if not creds or not creds.valid:
        if creds and creds.expired and creds.refresh_token:
            creds.refresh(Request())
        else:
            fluxo = InstalledAppFlow.from_client_secrets_file(str(CREDENCIAIS), ESCOPOS)
            creds = fluxo.run_local_server(port=0)
        TOKEN.write_text(creds.to_json(), encoding="utf-8")
    return build("gmail", "v1", credentials=creds, cache_discovery=False)


def remetente_nome(de: str) -> str:
    """'Loja X <x@y.com>' -> 'Loja X'; sem nome, usa o endereco."""
    nome = de.split("<")[0].strip().strip('"').strip()
    return (nome or de.strip())[:MAX_NOME]


def resumo_emails() -> str:
    """Frase curta com a contagem e os principais remetentes dos nao lidos (sem ler o corpo)."""
    try:
        svc = _servico()
        lista = svc.users().messages().list(
            userId="me", q="is:unread in:inbox -category:social -category:promotions",
            maxResults=MAX_MENSAGENS).execute()
        ids = [m["id"] for m in lista.get("messages", [])]
        if not ids:
            return "Nenhum e-mail novo."
        total = lista.get("resultSizeEstimate", len(ids))  # contagem total de nao lidos, nao so as olhadas
        remetentes = []
        for mid in ids:
            msg = svc.users().messages().get(
                userId="me", id=mid, format="metadata", metadataHeaders=["From"]).execute()
            cabecalhos = msg.get("payload", {}).get("headers", [])
            de = next((h["value"] for h in cabecalhos if h["name"].lower() == "from"), "")
            remetentes.append(remetente_nome(de))
        principais = Counter(remetentes).most_common(3)
        partes = [f"{n} de {nome}" for nome, n in principais]
        sobra = len(ids) - sum(n for _, n in principais)
        if sobra > 0:
            partes.append(f"e {sobra} de outros")
        return f"Voce tem cerca de {total} e-mails nao lidos: " + ", ".join(partes) + "."
    except ErroGmail as exc:
        return f"Gmail nao configurado: {exc}."
    except Exception as exc:  # rede, token revogado, cota: nao derruba o agente
        print("Erro no Gmail:", exc)
        return "Nao consegui ler o Gmail."
