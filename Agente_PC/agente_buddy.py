"""Agente de telemetria somente leitura. Nao executa acoes recebidas do Buddy."""
from __future__ import annotations

import argparse
import getpass
import ipaddress
import math
import re
import sys
import time
import warnings
import urllib.error
import urllib.parse
import urllib.request

import psutil


def endereco_local(texto: str) -> str:
    """Aceita somente IP IPv4 de LAN/loopback, sem DNS, senha ou caminho."""
    texto = texto.strip()
    if "://" not in texto:
        texto = "http://" + texto
    try:
        url = urllib.parse.urlsplit(texto)
        ip = ipaddress.IPv4Address(url.hostname or "")
        porta = url.port or 80
    except (ValueError, TypeError) as exc:
        raise ValueError("Informe o IP local mostrado pelo comando ip na Serial.") from exc
    redes = ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16", "127.0.0.0/8")
    if (url.scheme != "http" or url.username is not None or url.password is not None
            or url.path not in ("", "/") or url.query or url.fragment
            or not any(ip in ipaddress.IPv4Network(rede) for rede in redes)):
        raise ValueError("Use apenas http://IP_LOCAL, sem caminho, usuario ou senha.")
    return f"http://{ip}:{porta}/api/pc"


def validar_chave(texto: str) -> str:
    texto = texto.strip().lower()
    if not re.fullmatch(r"[0-9a-f]{32}", texto):
        raise ValueError("A chave precisa ter os 32 caracteres exibidos pela Serial.")
    return texto


class SemRedirecionamento(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        # Nao encaminha a chave a outro endereco, mesmo se o servidor pedir.
        raise ValueError("Redirecionamento recusado. Confira o IP do Buddy.")


def criar_cliente():
    # Conexao direta: nao envia chave/metricas por proxies do ambiente.
    return urllib.request.build_opener(
        urllib.request.ProxyHandler({}), SemRedirecionamento()
    )


def temperatura_cpu():
    """Graus Celsius. Prefere o encapsulamento; nunca usa GPU, SSD ou zona ACPI."""
    try:
        if sys.platform == "win32":
            import win32com.client
            wmi = win32com.client.Dispatch("WbemScripting.SWbemLocator").ConnectServer(
                ".", r"root\LibreHardwareMonitor")
            sensores = [(str(s.Name), s.Value) for s in wmi.ExecQuery(
                "SELECT Name,Identifier,Value FROM Sensor WHERE SensorType='Temperature'")
                if re.match(r"^/(?:intelcpu|amdcpu|cpu)/\d+/temperature/", str(s.Identifier), re.I)]
        else:
            sensores = [(s.label, s.current) for chip, linhas in psutil.sensors_temperatures().items()
                        if chip in ("coretemp", "k10temp", "zenpower") for s in linhas]
        grupos = [[], []]
        for nome, valor in sensores:
            if valor is None or not math.isfinite(float(valor)) or not 0 < float(valor) <= 150:
                continue
            nome = nome.lower()
            if any(p in nome for p in ("tjmax", "distance", "offset", "critical", "limit")):
                continue
            if any(p in nome for p in ("package", "physical id", "tdie", "tctl")):
                grupos[0].append(float(valor))
            elif "core" in nome:
                grupos[1].append(float(valor))
        return max(grupos[0] or grupos[1], default=None)
    except Exception:
        # Provedor opcional ausente/negado: preserve CPU e RAM.
        return None


def coletar() -> dict[str, str]:
    cpu = float(psutil.cpu_percent(interval=None))
    memoria = psutil.virtual_memory()
    ram = float(memoria.percent)
    if not all(math.isfinite(v) and 0 <= v <= 100 for v in (cpu, ram)):
        raise ValueError("Amostra de CPU/RAM fora do intervalo esperado.")
    total = int(memoria.total) // (1024 * 1024)
    # "Em uso" = total - disponivel; nao confundir com o campo used em Linux.
    usada = (int(memoria.total) - int(memoria.available)) // (1024 * 1024)
    if not 0 <= usada <= total <= 16777216 or total == 0:
        raise ValueError("Amostra de memoria fora do intervalo esperado.")
    dados = {
        "cpu": str(round(cpu * 10)),
        "ram": str(round(ram * 10)),
        "used_mib": str(usada),
        "total_mib": str(total),
    }
    temp = temperatura_cpu()
    if temp is not None:
        dados["temp_dc"] = str(round(temp * 10))
    return dados


def enviar(cliente, destino: str, chave: str, dados: dict[str, str]) -> None:
    corpo = urllib.parse.urlencode(dados).encode("ascii")
    pedido = urllib.request.Request(
        destino, data=corpo, method="POST",
        headers={"X-Buddy-Token": chave,
                 "Content-Type": "application/x-www-form-urlencoded"},
    )
    with cliente.open(pedido, timeout=3) as resposta:
        if resposta.status != 200:
            raise ValueError("O Buddy nao confirmou o recebimento.")
        resposta.read(1024)  # Limite local; nao executa nem interpreta instrucoes.


def main() -> int:
    parser = argparse.ArgumentParser(description="CPU e RAM do PC para o DeskBuddy.")
    parser.add_argument("--buddy", help="IP local do ESP32; omitido: pergunta no terminal.")
    args = parser.parse_args()
    if not sys.stdin.isatty():
        print("Execute em um terminal interativo para digitar a chave sem exibi-la.")
        return 2
    try:
        destino = endereco_local(args.buddy or input("IP do Buddy (comando ip na Serial): "))
        with warnings.catch_warnings():
            warnings.simplefilter("error", getpass.GetPassWarning)
            chave = validar_chave(getpass.getpass("Chave atual do Buddy (nao sera exibida): "))
    except getpass.GetPassWarning:
        print("Este terminal nao permite entrada oculta. Abra no PowerShell ou CMD.")
        return 2
    except KeyboardInterrupt:
        print("\nCancelado.")
        return 0
    except (ValueError, EOFError) as exc:
        print(str(exc))
        return 2
    cliente = criar_cliente()
    print("CPU, RAM e temperatura da CPU quando disponivel. Sem comandos remotos.")
    print("HTTP sem criptografia: use apenas sua rede local confiavel. Ctrl+C encerra.")
    psutil.cpu_percent(interval=None)  # Descarta a primeira leitura, nao representativa.
    time.sleep(2)
    conectado = False
    try:
        while True:
            espera = 2
            try:
                dados = coletar()
                enviar(cliente, destino, chave, dados)
                if not conectado:
                    print("Buddy recebendo metricas. Consulte o painel ou envie pc na Serial.")
                conectado = True
            except urllib.error.HTTPError as exc:
                if exc.code == 401:
                    print("Chave recusada. Digite chave na Serial e reinicie este agente com a nova.")
                    return 1
                print(f"Buddy respondeu HTTP {exc.code}. Nova tentativa em 5 segundos.")
                conectado = False
                espera = 5
            except (urllib.error.URLError, TimeoutError, OSError):
                if conectado:
                    print("Conexao interrompida. Timer da placa continua; tentando novamente.")
                elif not conectado:
                    print("Sem conexao com o Buddy. Confira IP, rede e firmware; tentando novamente.")
                conectado = False
                espera = 5
            except ValueError as exc:
                print(str(exc))
                return 1
            time.sleep(espera)
    except KeyboardInterrupt:
        print("\nAgente encerrado. O painel marcara PC desconectado em ate 10 segundos.")
        return 0


if __name__ == "__main__":
    raise SystemExit(main())
