import unittest
import base64
from voz import Captura, interpretar, interpretar_app, chamada, frase_hora, BLOCOS, BYTES_BLOCO


class TestVoz(unittest.TestCase):
    def test_intencoes(self):
        for frase in ('Buddy, como está a temperatura?', 'Qual é a umidade?', 'temperatura ambiente'):
            self.assertEqual(interpretar(frase), 'ambiente')
        self.assertEqual(interpretar('Como está meu computador?'), 'pc')
        self.assertEqual(interpretar('Iniciar o Pomodoro'), 'pomodoro')
        self.assertEqual(interpretar('Boa noite'), 's')
        self.assertEqual(interpretar('coloque a temperatura do quarto'), 'ambiente')
        self.assertEqual(interpretar('qual a umidade daqui'), 'ambiente')
        self.assertIsNone(interpretar('qual a temperatura de Paris'))
        self.assertIsNone(interpretar('execute powershell'))
        self.assertIsNone(interpretar('não cancelar pomodoro'))

    def test_audio(self):
        c = Captura()
        self.assertTrue(c.iniciar(f'@VOICE_BEGIN 16000 {BLOCOS}'.encode()))
        bloco = bytes([12, 0]) * (BYTES_BLOCO // 2)
        b64 = base64.b64encode(bloco)
        for i in range(BLOCOS):
            c.adicionar(b'@AUDIO ' + str(i).encode() + b' ' + b64)
        self.assertEqual(c.finalizar(f'@VOICE_END {BLOCOS}'.encode()), bloco * BLOCOS)
        self.assertFalse(c.ativo)

    def test_audio_invalido(self):
        c = Captura()
        c.iniciar(f'@VOICE_BEGIN 16000 {BLOCOS}'.encode())
        c.adicionar(b'@AUDIO 1 ' + base64.b64encode(bytes(BYTES_BLOCO)))
        self.assertIsNone(c.finalizar(f'@VOICE_END {BLOCOS}'.encode()))
        c.iniciar(f'@VOICE_BEGIN 16000 {BLOCOS}'.encode())
        c.adicionar(b'@AUDIO 0 !!!')
        self.assertIsNone(c.finalizar(f'@VOICE_END {BLOCOS}'.encode()))
        self.assertFalse(c.iniciar(b'@VOICE_BEGIN 44100 1000'))

    def test_escuta_trecho_curto(self):
        c = Captura()
        self.assertTrue(c.iniciar(b'@ESCUTA_BEGIN 16000 100'))
        self.assertTrue(c.escuta)
        bloco = bytes(BYTES_BLOCO)
        b64 = base64.b64encode(bloco)
        for i in range(100):
            c.adicionar(b'@AUDIO ' + str(i).encode() + b' ' + b64)
        self.assertEqual(c.finalizar(b'@ESCUTA_END 100'), bloco * 100)

    def test_escuta_fim_errado_descarta(self):
        c = Captura()
        c.iniciar(b'@ESCUTA_BEGIN 16000 100')
        c.adicionar(b'@AUDIO 0 ' + base64.b64encode(bytes(BYTES_BLOCO)))
        self.assertIsNone(c.finalizar(b'@ESCUTA_END 100'))

    def test_chamada_ze(self):
        self.assertEqual(chamada('Zé, qual a temperatura?'), 'qual a temperatura')
        self.assertEqual(chamada('Zé'), '')
        self.assertEqual(chamada('oi Ze tudo bem'), 'tudo bem')
        self.assertEqual(chamada('José, que horas são'), 'que horas sao')

    def test_abrir_apps_lista_fixa(self):
        self.assertEqual(interpretar_app('Abrir o bloco de notas'), ('bloco de notas', ['notepad.exe']))
        self.assertEqual(interpretar_app('abre calculadora'), ('calculadora', ['calc.exe']))
        self.assertEqual(interpretar_app('abrir calculadora'), ('calculadora', ['calc.exe']))
        self.assertEqual(interpretar_app('pode abrir o navegador'), ('navegador', ['msedge.exe']))
        self.assertIsNone(interpretar_app('abrir cmd'))  # fora da lista
        self.assertIsNone(interpretar_app('abrir o powershell e apagar tudo'))
        self.assertIsNone(interpretar_app('como esta a temperatura'))

    def test_frase_hora_e_data(self):
        import datetime
        s = datetime.datetime(2026, 12, 6, 14, 5)
        self.assertEqual(frase_hora('Que horas são?', s), 'Sao 14 horas e 5 minutos.')
        self.assertEqual(frase_hora('que horas sao', datetime.datetime(2026, 12, 6, 9, 0)), 'Sao 9 horas em ponto.')
        self.assertEqual(frase_hora('que dia é hoje', s), 'Hoje e domingo, 6 de dezembro.')
        self.assertIsNone(frase_hora('qual a temperatura', s))
        self.assertEqual(frase_hora('dia é hoje que horas', s),
                         'Sao 14 horas e 5 minutos. Hoje e domingo, 6 de dezembro.')
        self.assertEqual(frase_hora('que horas', s), 'Sao 14 horas e 5 minutos.')

    def test_chamada_variantes_reais(self):
        # Frases reais que o Vosk ou o usuario produziram; cada uma deve disparar a chamada.
        casos = {
            'bom dia ze': '',
            'boa tarde ze': '',
            'boa noite ze': '',
            'jose': '',
            'tbm jose': '',
            'oi ze oi jose': 'oi jose',
            'so de boa jose': '',
            'so de boa ze': '',
            'josé': '',
            'zé': '',
        }
        for frase, resto in casos.items():
            with self.subTest(frase=frase):
                self.assertEqual(chamada(frase), resto)
        self.assertIsNone(chamada('qual a temperatura'))
        self.assertIsNone(chamada('se de que'))


if __name__ == '__main__':
    unittest.main()
