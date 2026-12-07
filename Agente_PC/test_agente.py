import unittest
from types import SimpleNamespace
from unittest.mock import MagicMock, patch
import urllib.error
import agente_buddy as agente


class TestAgente(unittest.TestCase):
    def test_destino(self):
        self.assertEqual(agente.endereco_local("192.168.1.20"), "http://192.168.1.20:80/api/pc")
        self.assertEqual(agente.endereco_local("http://127.0.0.1:8080/"), "http://127.0.0.1:8080/api/pc")
        for ruim in ("https://192.168.1.2", "8.8.8.8", "http://usuario@192.168.1.2",
                     "http://192.168.1.2/api/pc", "http://192.168.1.2?token=x",
                     "0.0.0.0", "example.com", "http://[::1]", "http://192.168.1.2:99999"):
            with self.assertRaises(ValueError):
                agente.endereco_local(ruim)

    def test_chave(self):
        self.assertEqual(agente.validar_chave(" A" + "a" * 31 + " "), "a" * 32)
        for ruim in ("", "a" * 31, "g" * 32):
            with self.assertRaises(ValueError):
                agente.validar_chave(ruim)

    def test_metricas(self):
        memoria = SimpleNamespace(percent=50.0, total=8*1024**3, available=4*1024**3)
        with patch.object(agente, "temperatura_cpu", return_value=None), \
             patch.object(agente.psutil, "cpu_percent", return_value=12.3), \
             patch.object(agente.psutil, "virtual_memory", return_value=memoria):
            self.assertEqual(agente.coletar(), {"cpu":"123","ram":"500","used_mib":"4096","total_mib":"8192"})
            with patch.object(agente, "temperatura_cpu", return_value=53.2):
                self.assertEqual(agente.coletar()["temp_dc"], "532")
        with patch.object(agente.psutil, "cpu_percent", return_value=float("nan")):
            with self.assertRaises(ValueError):
                agente.coletar()

    def test_sensores(self):
        sensor = lambda nome, v: SimpleNamespace(label=nome, current=v)
        fontes = {"nvme":[sensor("Composite",90)], "coretemp":[sensor("Package id 0",52),sensor("Core 2",56)]}
        with patch.object(agente.sys, "platform", "linux"), patch.object(
                agente.psutil, "sensors_temperatures", create=True, return_value=fontes):
            self.assertEqual(agente.temperatura_cpu(), 52)
            del fontes["coretemp"]
            self.assertIsNone(agente.temperatura_cpu())

    def test_envio(self):
        cliente = MagicMock()
        response = cliente.open.return_value.__enter__.return_value
        response.status = 200
        agente.enviar(cliente, "http://192.168.1.2/api/pc", "a"*32, {"cpu":"10"})
        pedido = cliente.open.call_args.args[0]
        self.assertEqual(pedido.get_method(), "POST")
        self.assertEqual(pedido.data, b"cpu=10")
        self.assertEqual(cliente.open.call_args.kwargs["timeout"], 3)
        response.read.assert_called_once_with(1024)
        with self.assertRaises(ValueError):
            agente.SemRedirecionamento().redirect_request(None,None,302,"",{},"http://outro")


if __name__ == "__main__":
    unittest.main()
