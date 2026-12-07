import base64
import sys
import unittest
from unittest import mock

import fala_local as fl


class TestFalaLocal(unittest.TestCase):
    def test_quadros_tem_tamanho_fixo_e_decodifica(self):
        pcm = bytes(range(256)) * 3  # 768 bytes -> 3 quadros (o ultimo com preenchimento)
        linhas = fl.quadros(pcm)
        self.assertEqual(len(linhas), 3)
        for linha in linhas:
            self.assertTrue(linha.startswith("@SPEAK_AUDIO "))
            dados = base64.b64decode(linha.split(" ", 1)[1], validate=True)
            self.assertEqual(len(dados), fl.BYTES_QUADRO)
        self.assertEqual(base64.b64decode(linhas[0].split(" ", 1)[1])[:10], pcm[:10])

    def test_quadro_cabe_no_buffer_do_firmware(self):
        # Linha do firmware: 480 bytes; o protocolo precisa caber com folga.
        self.assertLess(len("@SPEAK_AUDIO ") + 4 * ((fl.BYTES_QUADRO + 2) // 3), 480)

    def test_enviar_fala_envolve_begin_e_end(self):
        enviados = []
        pcm = b"\x00\x00" * (fl.AMOSTRAS_QUADRO * 2)  # 640 amostras = 2 quadros
        with mock.patch("fala_local.time.sleep"):
            fl.enviar_fala(enviados.append, pcm)
        self.assertEqual(enviados[0], "@SPEAK_BEGIN")
        self.assertEqual(enviados[-1], "@SPEAK_END")
        self.assertEqual(len(enviados), 4)

    def test_mu_law_silencio_e_sinal(self):
        self.assertEqual(fl.comprimir_ulaw(b"\x00\x00"), bytes([0xFF]))
        positivo = fl.comprimir_ulaw((20000).to_bytes(2, "little", signed=True))[0]
        negativo = fl.comprimir_ulaw((-20000).to_bytes(2, "little", signed=True))[0]
        self.assertNotEqual(positivo, negativo)
        self.assertEqual(positivo & 0x80, 0x80)  # bit de sinal invertido no mu-law
        self.assertEqual(negativo & 0x80, 0x00)

    def test_quadro_mu_law_cabe_no_buffer(self):
        tamanho = len("@SPEAK_AUDIO ") + 4 * ((fl.BYTES_QUADRO + 2) // 3)
        self.assertLess(tamanho, 480)

    def test_texto_vazio_nao_sintetiza(self):
        with self.assertRaises(fl.ErroFala):
            fl.sintetizar("   ")

    @unittest.skipUnless(sys.platform == "win32", "sintese usa System.Speech do Windows")
    def test_sintese_real_gera_pcm_16k(self):
        pcm = fl.sintetizar("Oi, eu sou o Buddy.")
        self.assertGreater(len(pcm), fl.TAXA * 2 // 2)  # pelo menos ~0,5 s de audio
        self.assertEqual(len(pcm) % 2, 0)


if __name__ == "__main__":
    unittest.main()
