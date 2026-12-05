"""Bounded, opt-in desktop checks: set POMELO_TEST_GUI=1, then run unittest discover."""
import os
import subprocess
import sys
import unittest


@unittest.skipUnless(os.environ.get('POMELO_TEST_GUI') == '1', 'requires a D3D12 desktop')
class RunTests(unittest.TestCase):
    def test_interrupt_snapshot_gil_and_sequential_runs(self):
        code = '''
import os
import signal
import sys
import threading
import time
import pomelo

if sys.platform == "win32":
    signal.signal(signal.SIGBREAK, signal.default_int_handler)

for iteration in range(2):
    settings = pomelo.Settings(sources=[])
    progressed = []
    done = threading.Event()
    def worker():
        for tick in range(30):
            if done.wait(0.1):
                return
            progressed.append(tick)
            # Invalid edits must not affect the owned run snapshot.
            settings.domain_box_opacity = -1
            settings.sources = [(2, 2, 2)]
        event = signal.CTRL_BREAK_EVENT if sys.platform == "win32" else signal.SIGINT
        os.kill(os.getpid(), event)
    thread = threading.Thread(target=worker)
    thread.start()
    try:
        pomelo.run(settings)
    except KeyboardInterrupt:
        pass
    else:
        raise AssertionError('run returned before interruption')
    finally:
        done.set()
        thread.join()
    assert len(progressed) == 30, progressed
'''
        flags = subprocess.CREATE_NEW_PROCESS_GROUP if sys.platform == "win32" else 0
        result = subprocess.run([sys.executable, '-c', code], capture_output=True,
                                text=True, timeout=45, creationflags=flags)
        self.assertEqual(result.returncode, 0, result.stderr)
