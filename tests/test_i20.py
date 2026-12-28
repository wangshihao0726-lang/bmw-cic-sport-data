"""I20T1 adapted host. The production deadline is 10min, test deadline is 4s."""
import time
import unittest
import test_polling as t


class I20(unittest.TestCase):
    setUp = t.Polling.setUp
    plugin = t.Polling.plugin
    server = t.Polling.server
    wait = t.Polling.wait
    quiet = t.Polling.quiet

    def test_opt_in_timer_and_settings(self):
        srv = self.server(t.SharedBlockRoute)
        cfg = {'poll_bg.cfg': b'1\n','split_bar.cfg': b'1\n','top_bar.cfg': b'2\n'}
        for k,v in cfg.items(): (self.path/k).write_bytes(v)
        with self.plugin(srv) as send:
            send('F'); send('F'); send('W'); send('X')
            self.assertIn('开始读取',send()[0]); self.quiet(srv, 0)
            self.assertIn('停止读取',send('P')[0]); self.wait(lambda: '875 rpm' in send('D')[1], 'engine')
            self.assertEqual(send()[1:3],['','0'])
            for i in range(3): send('F'); time.sleep(0.45)
            self.wait(lambda: not srv.active and '开始读取' in send()[0], 'manual session expired', 4)
            self.quiet(srv, 1)
            self.assertIn('--',send('D')[1]); self.assertIn('Start polling',send('L')[0])
            self.assertIn('Stop polling',send('P')[0]);self.wait(lambda: srv.active, 'restarted')
            self.assertIn('Start polling',send('P')[0]);self.wait(lambda: not srv.active,'paused')
            self.quiet(srv, 2)
            self.assertFalse(srv.forbidden_seen or srv.bad_ctrl_seen)
        for k,v in cfg.items(): self.assertEqual((self.path/k).read_bytes(),v)

    def test_i20_recover(self):
        srv = self.server(t.SharedBlockRoute)
        with self.plugin(srv) as send:
            send('F'); send('P')
            self.wait(lambda: '55 °C' in send()[3] and '14.8 L' in send('D')[3], 'initial readings')
            srv.responses=['route',0x12,'route']
            self.wait(lambda: '61 °C' in send()[3] and '1229 rpm' in send('D')[1], 'shared block recovered', 3)
            self.assertIn('54 °C',send('D')[0]); self.assertEqual(srv.accept_count,2)
            self.assertEqual(srv.failures,[1,1,1]);send('P')
            self.assertIn('Siemens: 224000 unavailable', (self.path/'sdata.log').read_text())
            self.assertFalse(srv.forbidden_seen or srv.bad_ctrl_seen)

if __name__=='__main__': unittest.main(verbosity=2)
