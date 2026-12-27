"""Offline regression checks. Run from the checkout after gen_headers.py."""
import json
import unittest
import sys
from pathlib import Path

import boards
import boarddata

ROOT = Path(__file__).resolve().parents[1]
IDS = [0, 1, 2, 3, 256, 257, 258, 259]


class Sapphire(unittest.TestCase):
    def test_khaje_temporary_mappings(self):
        src = (ROOT / 'drivers/board/input.c').read_text()
        mapper = src.split('khaje_map(void *ctx', 1)[1].split('}', 1)[0]
        self.assertIn('ml_io_map_unmappable(pa, K7_PAGE, VM_WIMG_IO)', mapper)
        self.assertNotIn('ml_io_map(', mapper)
        self.assertIn('ml_io_unmap(va, K7_PAGE)', src)
        self.assertIn('sapphire_vm_mapping_test()', src)

    def test_topology(self):
        socs, devices = boards.load()
        soc, board = socs['sapphire'], devices['sapphire']
        self.assertEqual(soc['platform']['mpidrs'], IDS)
        self.assertEqual(soc['platform']['small_cores'], 15)
        self.assertNotIn('storage', board)
        self.assertNotIn('ufs', soc['platform'])
        self.assertEqual(board['features'], [])
        self.assertEqual(board['boot']['cpus'], 8)
        lines = boarddata.loader_lines('sapphire', board, soc)
        for i, value in enumerate(IDS):
            self.assertIn(f'loader.mpidr{i} {value}', lines)
        self.assertIn('.mpidrs = { 0, 1, 2, 3, 256, 257, 258, 259 }',
                      (ROOT / 'build/boards/platforms.h').read_text())

    def test_opencore(self):
        sys.path.insert(0, str(ROOT / 'boot/opencore'))
        from Library import OcBoardLib, OcDeviceTreeLib as fdt, OcProfileLib
        import struct
        tree = fdt.Node()
        cpus = tree.child('cpus', True)
        for affinity in reversed(IDS):
            n = cpus.child(f'cpu@{affinity:x}', True)
            n.props['reg'] = struct.pack('>II', 0, affinity)
        info = OcProfileLib.cpus(tree)
        self.assertEqual(info['mpidrs'], IDS)
        profile = dict(codename='sapphire', vendor='qcom', soc='sm6225', soc_name='Khaje',
                       blocks={'ufs': [0x4804000]}, cpus=info, qualcomm=True)
        minimal = OcBoardLib.soc_minimal(profile)
        self.assertIn('mpidrs = <0 1 2 3 256 257 258 259>;', minimal)
        self.assertNotIn('core-shift', minimal)
        self.assertNotIn('ufs =', minimal)

    def test_invalid(self):
        for ids in (IDS[:-1], IDS[:7] + [0], IDS[:7] + [1 << 24], []):
            self.assertFalse(boards.valid_mpidrs(ids, 8))

    def test_ram_policy(self):
        import kconfig
        blocked = ('QCOM_UFS', 'VIRTIO_BLK', 'SPARSE_IMAGE', 'ADRENO_A6XX', 'IOKIT_GPU', 'IOKIT_MEDIA')
        config = kconfig.Kconfig()
        values, _, _ = kconfig.configuration(config, ['sapphire'])
        forced, _ = config.resolve(dict.fromkeys(blocked, True) | {'SAPPHIRE_RAM_ONLY': True})
        for profile in (values, forced):
            self.assertEqual([name for name in blocked if profile[name]], [])
        product = json.loads((ROOT / 'device/xiaomi/sapphire/product.json').read_text())
        self.assertEqual(product['boot']['header_version'], 4)
        self.assertEqual(product['display'], dict(width=1080, height=2400))
        self.assertEqual(product['soc'], 'sm6225')
        self.assertTrue(product['boot']['ram_only'])
        self.assertIn('ufs=0', product['bootargs'])
        self.assertNotIn('apple', product)

    def test_loader_config_sources_common(self):
        import os, shutil, subprocess
        git_bash = Path(r'C:\Program Files\Git\bin\bash.exe')
        bash = str(git_bash) if git_bash.exists() else shutil.which('bash')
        self.assertIsNotNone(bash)
        env = {k: v for k, v in os.environ.items() if k not in ('DARWIN', 'DARWIN_TREE')}
        env.update(DARWIN=ROOT.as_posix(), LOADER_BUILD_CONFIG='build.config.sapphire')
        res = subprocess.run(
            [bash, '-c', 'set -e; . ./build.config.sapphire; printf "%s|%s\\n" "$LOADER_CC" "$KERNEL_CONFIG"'],
            cwd=ROOT, env=env, capture_output=True, text=True,
        )
        self.assertEqual(res.returncode, 0, res.stderr + res.stdout)
        self.assertIn('DEVELOPMENT', res.stdout)

    def test_sapphire_xnu_frame_command(self):
        adb_src = (ROOT / 'arch/arm64/boot/src/adb.c').read_text(encoding='utf-8')
        probe_block = adb_src.split('#ifdef SAPPHIRE_PROBE', 1)[1].split('#else', 1)[0]
        self.assertIn('#ifdef SAPPHIRE_XNU', probe_block)
        self.assertIn('str_eq(given, "frame")', probe_block)
        self.assertIn('SCREEN.base != 0x5c000000 || SCREEN.width != 1080 || SCREEN.height != 2400', probe_block)
        self.assertIn('probe_timeout();', probe_block)


if __name__ == '__main__':
    unittest.main()
