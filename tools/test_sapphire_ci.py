"""Regression tests for the public Sapphire build gates."""
import unittest
from sapphire_ci import unsafe_file, forbidden, check_resources


class Gates(unittest.TestCase):
    def test_private_inputs(self):
        for path in ('dump/x', 'x/dump/misc', 'dev/key.pem', 'private/vm-key',
                     'q/root.apfs', 'a610_zap.mdt', 'abc.fw', 'p.dtb', 'guest.qcow2',
                     'samples/uart.log', 'xyz.ipsw', 'a610_zap.b03'):
            self.assertTrue(unsafe_file(path, b'test'), path)
        for data in (b'ANDROID!', b'\xd0\x0d\xfe\xed', b'\xcf\xfa\xed\xfe',
                     b'-----BEGIN ' + b'OPENSSH PRIVATE KEY-----',
                     b'github' + b'_pat_' + b'X'*30,
                     b'C:\\Users\\' + b'example\\Documents'):
            self.assertTrue(unsafe_file('notes.txt', data))
        self.assertFalse(unsafe_file('src/test.c', b'/* firmware name: a630_sqe.fw */'))

    def test_isa(self):
        for op in ('casal', 'ldaddal', 'swpb', 'paciasp', 'retaa', 'msr PAN, #0',
                   'msr UAO, #0', 'autia', 'braaz', 'xpaclri'):
            self.assertTrue(forbidden(op), op)
        for op in ('stlxr', 'ldaxr', 'dmb osh', 'ret'):
            self.assertFalse(forbidden(op), op)

    def test_missing_profile(self):
        with self.assertRaises(ValueError):
            check_resources(b'')


if __name__ == '__main__':
    unittest.main()
