#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise real host framing against a PTY and a command-recording executable."""
import base64
import contextlib
import io
import json
import os
from pathlib import Path
import plistlib
import pty
import shlex
import subprocess
import sys
import tempfile
import threading
import unittest
import unittest.mock

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / 'tools/installer'))
import transport
from transport import Fastboot, Serial


def usb_device(serial, *ports, children=(), kind='IOUSBHostDevice'):
    entry = {'IOObjectClass': kind, 'IOObjectInheritance': ['IOUSBDevice', 'IOUSBHostDevice'],
             'IORegistryEntryChildren': list(children)}
    if kind != 'IOUSBHostDevice':
        entry['IOObjectInheritance'].append(kind)
    if serial is not None:
        entry['USB Serial Number'] = serial
    for port in ports:
        client = {'IOObjectInheritance': ['IOSerialBSDClient'], 'IOCalloutDevice': port}
        driver = {'IOObjectInheritance': ['AppleUSBACMData'], 'IORegistryEntryChildren': [client]}
        entry['IORegistryEntryChildren'].append(
            {'IOObjectInheritance': ['IOUSBHostInterface'], 'IORegistryEntryChildren': [driver]})
    return entry


class TransportTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Scratch files live under out/, which a clean checkout does not have.
        (REPO / 'out').mkdir(exist_ok=True)

    def test_serial_roundtrip_and_exit_status(self):
        master, slave = pty.openpty()
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / 'input.bin'
            # Two and a half pieces: incompressible bytes, then a padded image's zeros and text.
            source.write_bytes(os.urandom(transport.CHUNK) + bytes(transport.CHUNK) + bytes(range(256)) * 8192)
            upload = root / 'upload.bin'
            output = root / 'output.bin'
            # The actual target server is POSIX shell; run it through bash so the
            # host checks framing, terminal echo and exit propagation unchanged.
            server = REPO / 'boot/installer/server'
            command = ['bash', str(server)]
            if sys.platform == 'darwin':
                # The RAM image puts every BusyBox applet in /bin. macOS splits
                # the same utilities between /bin and /usr/bin.
                command = ['bash', '-c', server.read_text().replace('PATH=/bin ', 'PATH=/bin:/usr/bin ')]
            process = subprocess.Popen(command,
                                       stdin=master, stdout=master, stderr=master,
                                       start_new_session=True)
            try:
                log = io.StringIO()
                with contextlib.redirect_stdout(log):
                    serial = Serial(os.ttyname(slave))
                    self.assertEqual(serial.run("printf 'first\\nsecond\\n'"), 'first\nsecond')
                    self.assertEqual(serial.run("printf 'log \\356 byte'"), 'log \ufffd byte')
                    before = serial.sequence
                    serial.upload(source, str(upload))
                    # One command clears the target, then one per piece; the line is framed again right after.
                    self.assertEqual(serial.sequence - before, 1 + 3)
                    self.assertEqual(upload.read_bytes(), source.read_bytes())
                    self.assertEqual(serial.run('echo after'), 'after')
                    serial.download(str(upload), output)
                    self.assertEqual(source.read_bytes(), output.read_bytes())
                    with self.assertRaises(RuntimeError):
                        serial.run('exit 7')
                    with self.assertRaisesRegex(RuntimeError, 'Download of .* failed'):
                        serial.download(str(root / 'missing'), root / 'missing.out')
                    serial.close()
                # The log names the transfer once and then reports progress only.
                uploads = [line for line in log.getvalue().splitlines() if line.startswith('SERIAL upload')]
                self.assertEqual(uploads[0], f'SERIAL upload {source} -> {upload} ({source.stat().st_size} bytes)')
                self.assertEqual([line.split()[2] for line in uploads[1:]], ['40%', '80%', '100%'])
            finally:
                process.terminate()
                process.wait(timeout=5)
                os.close(master)
                os.close(slave)

    def test_installer_port_is_chosen_by_tablet_serial(self):
        # The trial boot's macOS debug gadget adds ACM ports with its own serial number next to the installer's.
        ports = {'/dev/ttyACM0': 'ERHAIDBG', '/dev/ttyACM1': 'ERHAIDBG', '/dev/ttyACM2': '28330443'}
        with unittest.mock.patch.object(transport.glob, 'glob', lambda p: sorted(ports) if 'ttyACM' in p else []), \
                unittest.mock.patch.object(transport, 'UDEV', Path('/nonexistent/udev')), \
                unittest.mock.patch.object(transport, 'usb_serial', lambda tty: ports['/dev/' + tty]):
            self.assertEqual(transport.installer_ports('28330443'), ['/dev/ttyACM2'])
            self.assertEqual(transport.installer_ports(None), sorted(ports))

    def test_installer_port_waits_for_udev(self):
        # 12-10: a freshly booted RAM installer's node was opened before udev had given it the plugdev group (EACCES).
        # With udevd running, a node counts once its /dev/serial/by-id link exists, which udev makes after the rules.
        links = {'/dev/serial/by-id/usb-Linux_USB_gadget_Erhai_RAM_installer_28330443-if00': '/dev/ttyACM2'}
        found = {'/dev/ttyACM*': ['/dev/ttyACM2'], '/dev/serial/by-id/*': []}
        with tempfile.TemporaryDirectory() as tmp, \
                unittest.mock.patch.object(transport, 'UDEV', Path(tmp)), \
                unittest.mock.patch.object(transport.glob, 'glob', lambda p: found.get(p, [])), \
                unittest.mock.patch.object(transport.os.path, 'realpath', lambda p: links.get(p, p)), \
                unittest.mock.patch.object(transport, 'usb_serial', lambda tty: '28330443'):
            self.assertEqual(transport.installer_ports('28330443'), [])
            found['/dev/serial/by-id/*'] = sorted(links)
            self.assertEqual(transport.installer_ports('28330443'), ['/dev/ttyACM2'])

    def test_macos_installer_port_is_chosen_by_usb_device_serial(self):
        ram = '/dev/cu.usbmodemdecafbad1'
        other = '/dev/cu.usbmodemdecafbad11'
        serialless = '/dev/cu.usbmodemfeedface1'
        debug = [f'/dev/cu.usbmodemERHAIDBG{i}' for i in (1, 3, 5)]
        ports = [*debug, ram, other, serialless]
        registry = plistlib.dumps([
            usb_device('ERHAIDBG', *debug),
            # A downstream device must override the upstream hub's serial, even when it has none.
            usb_device('feedface', children=(
                usb_device('decafbad', ram, kind='FixtureUSBHostDevice'),
                usb_device(None, serialless, kind='FixtureUSBHostDevice'),
            )),
            usb_device('decafbad1', other),
        ])
        with unittest.mock.patch.object(transport.glob, 'glob', lambda p: ports if 'usbmodem' in p else []), \
                unittest.mock.patch.object(transport.subprocess, 'check_output', return_value=registry) as ioreg:
            self.assertEqual(transport.installer_ports(None), ports)
            ioreg.assert_not_called()
            self.assertEqual(transport.installer_ports('decafbad'), [ram])
            self.assertEqual(transport.installer_ports('decafbad1'), [other])
            self.assertEqual(transport.installer_ports('feedface'), [])
            self.assertEqual(transport.installer_ports('missing'), [])
            ioreg.reset_mock()
            self.assertEqual(transport.installer_ports(), ports)
            ioreg.assert_not_called()

    def test_macos_registry_errors_explain_the_port_override(self):
        with unittest.mock.patch.object(transport.glob, 'glob',
                                        lambda p: ['/dev/cu.usbmodemfixture1'] if 'usbmodem' in p else []), \
                unittest.mock.patch.object(transport.subprocess, 'check_output') as ioreg:
            ioreg.return_value = b''
            self.assertEqual(transport.installer_ports('fixture'), [])
            for data in (b'not a plist', b'<?xml version="1.0"?><plist><array>', plistlib.dumps({})):
                with self.subTest(data=data):
                    ioreg.return_value = data
                    with self.assertRaisesRegex(RuntimeError, r'ioreg: invalid plist.*--port'):
                        transport.installer_ports('fixture')
            for error, detail in ((subprocess.CalledProcessError(1, 'ioreg', output=b'', stderr=b'access denied'),
                                   'access denied'), (OSError('launch failed'), 'launch failed')):
                with self.subTest(error=error):
                    ioreg.side_effect = error
                    with self.assertRaisesRegex(RuntimeError, f'ioreg: {detail}.*--port'):
                        transport.installer_ports('fixture')

    def test_macos_serial_waits_past_debug_ports_for_the_ram_installer(self):
        ram = '/dev/cu.usbmodemdecafbad1'
        debug = [f'/dev/cu.usbmodemERHAIDBG{i}' for i in (1, 3, 5)]
        ports = iter([debug, [*debug, ram]])
        debug_device = usb_device('ERHAIDBG', *debug)
        registries = [plistlib.dumps([debug_device]), plistlib.dumps([debug_device, usb_device('decafbad', ram)])]
        with unittest.mock.patch.object(transport.glob, 'glob', lambda p: next(ports) if 'usbmodem' in p else []), \
                unittest.mock.patch.object(transport.subprocess, 'check_output', side_effect=registries), \
                unittest.mock.patch.object(transport.Path, 'exists', return_value=True), \
                unittest.mock.patch.object(transport.time, 'sleep') as sleep, \
                unittest.mock.patch.object(transport.os, 'open', return_value=42) as open_port, \
                unittest.mock.patch.object(transport.tty, 'setraw'), \
                unittest.mock.patch.object(transport.termios, 'tcgetattr', return_value=[0] * 7), \
                unittest.mock.patch.object(transport.termios, 'tcsetattr'):
            Serial(serial='decafbad')
            sleep.assert_called_once_with(1)
            open_port.assert_called_once_with(ram, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)

    def test_fastboot_executable_records_exact_argv(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fake = root / 'fake-fastboot'
            log = root / 'commands.jsonl'
            fake.write_text('#!' + sys.executable + '\nimport sys,json\n'
                            'with open(' + repr(str(log)) + ', "a") as out: out.write(json.dumps(sys.argv[1:])+"\\n")\n'
                            'print("(bootloader) current-slot: a\\nOKAY")\n')
            fake.chmod(0o755)
            fb = Fastboot('FIXTURE', str(fake))
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(fb.variable('current-slot'), 'a')
                fb.flash('macos', root / 'disk image.sparse')
            commands = [json.loads(line) for line in log.read_text().splitlines()]
            self.assertEqual(commands, [['-s', 'FIXTURE', 'getvar', 'current-slot'],
                              ['-s', 'FIXTURE', '-S', '256M', 'flash', 'macos', str(root / 'disk image.sparse')]])


if __name__ == '__main__':
    unittest.main()
