"""Pack a storage-free Khaje image from an existing local capture only."""
import gzip
import json
import shutil
import sys
from pathlib import Path

from Library import OcBootImageLib, OcConfigurationLib as C, OcDeviceTreeLib, OcDuetLib, OcProfileLib
from . import OpenCore, OpenCoreBoot, OpenCoreBuild

ROOT = Path(__file__).resolve().parents[4]
PANEL = 'qcom,mdss_dsi_panel_n7_38_0c_0a_fhdp_video'


def check(dump):
    sys.path.insert(0, str(ROOT / 'tools'))
    import boards
    socs, devices = boards.load()
    product = json.loads((ROOT / 'device/xiaomi/sapphire/product.json').read_text())
    board, soc = devices['sapphire'], socs['sapphire']['platform']
    p = OcProfileLib.profile(dump)
    usb, panel = p['usb'], p['display']
    tree = OcDeviceTreeLib.parse_dtb((dump / 'dtb/android.dtb').read_bytes())
    ids = sorted(n.cells('reg') for n in tree.find('/cpus').children if n.name.startswith('cpu@') and n.enabled())
    if (ids != [[0, i] for i in soc['mpidrs']] or p['cpus'].get('mpidrs') != soc['mpidrs'] or
            p['cpus'].get('small_cores') != soc['small_cores'] or p['cpus'].get('psci') != soc['psci'] or
            p['blocks'].get('gic', [])[:2] != [soc['gic_dist'], soc['gic_redist']] or
            'storage' in board or 'ufs' in soc or
            not product['boot']['ram_only'] or (p['codename'], p['soc'], p['boot']['header_version']) !=
            ('sapphire', 'sm6225', 4)):
        raise SystemExit('Unexpected board, storage policy, CPU topology or header')
    dims = [(n.cell('qcom,mdss-dsi-panel-width'), n.cell('qcom,mdss-dsi-panel-height'))
            for path, n in tree.walk() if PANEL in path and n.cell('qcom,mdss-dsi-panel-width')]
    w, h = product['display']['width'], product['display']['height']
    if (panel.get('panel') != PANEL or (w, h) != (1080, 2400) or (w, h) not in dims or
            panel.get('framebuffer') != board['loader']['fb_base'] or
            panel.get('framebuffer_size', 0) < w*h*4):
        raise SystemExit('Unverified splash region or panel')
    if (usb.get('chip'), usb.get('base'), usb.get('stream'), usb.get('clocks'), usb.get('iommu')) != (
            'khaje', 0x4e00000, 0x120, True, 0xc600000):
        raise SystemExit('Unexpected DWC3 or SMMU layout')
    if not OpenCore.free_ram(dump)(0xf0000000):
        raise SystemExit('Payload RAM unavailable')
    panel.update(width=w, height=h, stride=w)
    # Do not export the captured command line, build fingerprint or AVB properties.
    p['boot'].update(cmdline='', avb=None)
    p['fingerprint'] = ''
    return p


def pack(dump, image):
    p = check(dump)
    build = ROOT / 'build/sapphire'
    loader = build / 'loader.efi'
    if b'SAPPHIRE RAM only, storage disabled' not in loader.read_bytes():
        raise SystemExit('Build the dedicated RAM-only loader first')
    efi = build / 'EFI'
    (efi / C.LOADER).parent.mkdir(exist_ok=True, parents=True)
    shutil.copyfile(loader, efi / C.LOADER)
    OcDuetLib.build(efi / C.DUET, sapphire=True)
    for warning in OcDuetLib.warnings:
        print(warning)
    config = OpenCoreBuild.make_config(p, [], 'vendor_boot', [])
    config['Kernel'].update(Add=[], BootLogo='')
    config['Booter']['Fastboot'].update(HeaderVersion=4, PageSize=4096)
    config['Misc']['Boot']['ShowPicker'] = False
    C.save(efi, config)
    errors, warnings = C.validate(efi, uefi_at=0xf0000000)
    if errors:
        raise SystemExit(errors)
    print('EFI validated. Warnings', warnings)
    OpenCoreBoot.pack_uefi(efi, image, free=OpenCore.free_ram(dump))
    inspect(image.read_bytes())
    print('OpenDuet + ARMv8-A RAM loader', image.name, image.stat().st_size)
    return 0


def inspect(image):
    """Reconstruct only the approved entries. Refuse stale loaders and extra payloads."""
    build = ROOT / 'build/sapphire'
    efi = build / 'EFI'
    config = C.load(efi)
    hdr = OcBootImageLib.header_of(image)
    if hdr['version'] != 4 or hdr['ramdisk_size'] != len(OcBootImageLib.RAMDISK) or config['Misc']['Security']['AllowFlashWrite']:
        raise ValueError('Expected a RAM-only Android v4 image')
    data = gzip.decompress(image[4096:4096 + hdr['kernel_size']])
    epoch = OcDuetLib.CONFIG.unpack_from(data, 64)[-1]
    duet = (efi / C.DUET).read_bytes()
    base, payload = OpenCoreBoot.uefi_alone(efi)
    entries = dict(OcBootImageLib.payload_entries(payload))
    if (set(entries) != {'usb', 'loader.efi', 'usb-driver'} or base != 0xf0000000 or
            entries['loader.efi'] != (build / 'loader.efi').read_bytes() or
            b'SAPPHIRE RAM only, storage disabled' not in entries['loader.efi']):
        raise ValueError('Expected a dedicated Sapphire diagnostics loader')
    expected = OcDuetLib.configure(duet, (0x5c000000, 1080, 2400, 1080), len(payload), epoch=epoch) + payload
    expected += bytes(-len(expected) % 16)
    fast = config['Booter']['Fastboot']
    packed = OcBootImageLib.android_image(gzip.compress(expected, 6, mtime=0), 4, b'',
                                           fast['OsVersion'], OcBootImageLib.CMDLINE)
    if data != expected or image != packed:
        raise ValueError('Image differs from the local OpenDuet RAM build')
    return data
