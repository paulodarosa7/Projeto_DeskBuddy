import os
import unittest
from unittest import mock

import claude_resposta as cr


class TestClaudeResposta(unittest.TestCase):
    def test_sanitizar_remove_acentos_e_limita(self):
        self.assertEqual(cr.sanitizar_resposta("Olá,\n  São Paulo é ótima!"), "Ola, Sao Paulo e otima!")
        self.assertLessEqual(len(cr.sanitizar_resposta("a" * 500)), cr.LIMITE_RESPOSTA)

    def test_requisicao_tem_modelo_e_pergunta(self):
        corpo = cr.montar_requisicao("qual a capital do Brasil?", "claude-haiku-5-5")
        self.assertEqual(corpo["model"], "claude-haiku-5-5")
        self.assertEqual(corpo["messages"][0]["content"], "qual a capital do Brasil?")
        self.assertIn("portugues", corpo["system"])

    def test_api_sem_chave_levanta_erro_sem_rede(self):
        with mock.patch.dict(os.environ, {}, clear=True), \
             mock.patch("claude_resposta.urllib.request.urlopen") as rede:
            with self.assertRaises(cr.ErroResposta):
                cr.perguntar_api("oi")
            rede.assert_not_called()

    def test_extrai_texto_da_resposta_api(self):
        class Resp:
            def __enter__(self): return self
            def __exit__(self, *a): return False
            def read(self):
                return b'{"content":[{"type":"text","text":"Brasilia."}]}'
        with mock.patch("claude_resposta.urllib.request.urlopen", return_value=Resp()):
            self.assertEqual(cr.perguntar_api("capital?", chave="x"), "Brasilia.")

    def test_padrao_e_cli_sem_claude_instalado_da_erro_claro(self):
        with mock.patch.dict(os.environ, {}, clear=True), \
             mock.patch("claude_resposta.shutil.which", return_value=None):
            with self.assertRaises(cr.ErroResposta) as ctx:
                cr.perguntar("oi")
        self.assertIn("Claude Code", str(ctx.exception))

    def test_cli_usa_haiku_e_pergunta_pela_entrada(self):
        resultado = mock.Mock(returncode=0, stdout="Brasilia.\n")
        with mock.patch.dict(os.environ, {}, clear=True), \
             mock.patch("claude_resposta.shutil.which", return_value="C:/bin/claude.cmd"), \
             mock.patch("claude_resposta.subprocess.run", return_value=resultado) as run:
            self.assertEqual(cr.perguntar("capital do Brasil?"), "Brasilia.")
        args, kwargs = run.call_args
        self.assertIn("claude-haiku-5-5", args[0])
        self.assertIn("-p", args[0])
        self.assertIn("--tools", args[0])
        self.assertEqual(args[0][args[0].index("--tools") + 1], "")
        self.assertEqual(kwargs["input"], "capital do Brasil?")
        self.assertNotIn("shell", kwargs)

    def test_cli_erro_de_saida_vira_erro_resposta(self):
        resultado = mock.Mock(returncode=1, stdout="")
        with mock.patch("claude_resposta.shutil.which", return_value="claude"), \
             mock.patch("claude_resposta.subprocess.run", return_value=resultado):
            with self.assertRaises(cr.ErroResposta):
                cr.perguntar_cli("oi")


if __name__ == "__main__":
    unittest.main()
