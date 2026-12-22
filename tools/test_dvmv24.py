import fcntl
import termios as t
import time
import io
import sys
from contextlib import redirect_stderr
import hashlib
import unittest
import tempfile
import struct
import runpy
import socket
import threading
from pathlib import Path
from unittest.mock import patch

tool = runpy.run_path(str(Path(__file__).with_name('dvmv24-tool.py')))
data = struct.pack('<II', 0x20005000, 0x08000101) + bytes(65536 - 8)


class Tests(unittest.TestCase):
    def test_auto(self):
        for failure in (False, True):
            events = []
            def record(fd, op, mask):
                events.append((op, struct.unpack('i', mask)[0]))
            with patch.object(fcntl, 'ioctl', record), patch.object(time, 'sleep'), \
                    patch.object(t, 'tcflush') as flush:
                try:
                    with tool['auto_rom'](42):
                        events.append('read')
                        if failure:
                            raise TimeoutError()
                except TimeoutError:
                    self.assertTrue(failure)
                flush.assert_called_once_with(42, t.TCIFLUSH)
            off, on = t.TIOCMBIC, t.TIOCMBIS
            dtr, rts = t.TIOCM_DTR, t.TIOCM_RTS
            self.assertEqual(events, [
                (off,dtr),(on,rts),(on,dtr),(off,rts),'read',
                (off,dtr),(off,rts),(on,dtr),(off,rts)])

    def test_cli_guards(self):
        for args in (['--version','--auto-boot'],['--backup','x'],
                     ['--backup','x','--auto-boot','--rom-active']):
            with patch.object(sys, 'argv', ['tool']+args), redirect_stderr(io.StringIO()):
                with self.assertRaises(SystemExit) as exc:
                    tool['main']()
                self.assertEqual(exc.exception.code, 2)

    def test_version(self):
        a, b = socket.socketpair()
        with a, b:
            body = bytes([0,4,2]) + b'X'*16 + b'DVM-V24-V2 FW V2.2.0\0'
            b.sendall(b'\xfe\x04\xf1A' + bytes([254,len(body)+2]) + body)
            self.assertEqual(tool['version'](a.fileno()),'DVM-V24-V2 FW V2.2.0 (Protokoll 4)')
            self.assertEqual(b.recv(32),b'\xfe\x03\x00')

    def test_rom(self):
        a,b = socket.socketpair()
        def rom():
            with b:
                def expect(req, resp=b'\x79'):
                    if b.recv(len(req),socket.MSG_WAITALL) != req:
                        b.close()
                        return
                    b.sendall(resp)
                expect(b'\x7f')
                expect(b'\x02\xfd',b'\x79\x01\x04\x10\x79')
                for _ in range(2):
                    for i in range(256):
                        expect(b'\x11\xee')
                        expect(bytes([8,0,i,0,i^8]))
                        expect(b'\xff\0',b'\x79'+data[i*256:(i+1)*256])
        with a,tempfile.TemporaryDirectory() as d:
            thread = threading.Thread(target=rom, daemon=True)
            thread.start()
            tool['backup'](a.fileno(),Path(d))
            thread.join(2)
            f = next(Path(d).glob('*/firmware.bin'))
            self.assertEqual(f.read_bytes(),data)
            self.assertEqual(f.with_name('SHA256SUMS').read_text(),hashlib.sha256(data).hexdigest()+'  firmware.bin\n')

    def test_mismatch(self):
        with tempfile.TemporaryDirectory() as d,patch.dict(tool['backup'].__globals__,
                identify=lambda fd:None,image=lambda fd:next(images)):
            images = iter([data,data[:-1]+b'x'])
            with self.assertRaises(ValueError):
                tool['backup'](0,Path(d))
            self.assertEqual(list(Path(d).iterdir()),[])

    def test_nack(self):
        a,b=socket.socketpair()
        with a,b:
            b.sendall(b'\x1f')
            with self.assertRaises(ValueError):
                tool['identify'](a.fileno())
            self.assertEqual(b.recv(64),b'\x7f')


if __name__ == '__main__':
    unittest.main()
