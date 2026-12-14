#!/usr/bin/env python3
"""NBT Android Auto installer.

Writes the Android Auto package (service + iDrive "Android Auto" entry under Multimedia) to a BMW NBT head unit over
SSH. The user only enters the head unit's IP address and the root password; nothing is stored.

What it changes on the head unit (and nothing else):
  /var/opt/hmi/data/rw/NbtAndroidAutoRT/        service binaries, certificates, boot.sh, restart.sh, vid.dpi, logs/,
                                                snapshots/ (written by the "restart" button)
  /var/opt/hmi/data/rw/Plugins/NbtAndroidAuto/  HMI plugin (menu entry)
Every file is written as <name>.tmp, read back and compared byte by byte, and only then renamed into place, so a
running HMI never sees a half-written file. Uninstall removes exactly these two directories.

GUI:  python3 nbt_aa_installer.py
CLI:  python3 nbt_aa_installer.py --cli install|uninstall|logs|restart|refresh-gateway|restart-enet [--host 169.254.199.99]
Needs: Python 3.8+ with tkinter (GUI) and paramiko (pip install "paramiko>=3.4,<4").
"""
import argparse
import getpass
import hashlib
import io
import ipaddress
import json
import os
import posixpath
import queue
import re
import socket
import struct
import sys
import threading
import time
import zipfile
from pathlib import Path

try:
    import paramiko
except ImportError:  # shown nicely by the GUI / CLI below
    paramiko = None

APP_NAME = 'NBT Android Auto Installer'
DEFAULT_HOST = '169.254.199.99'
RT_DIR = '/var/opt/hmi/data/rw/NbtAndroidAutoRT'
PLUGIN_DIR = '/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto'

PAYLOAD_FILES = [
    ('rt/native_service', RT_DIR + '/native_service', '700'),
    ('rt/nbt_android_auto', RT_DIR + '/nbt_android_auto', '700'),
    ('rt/nbt_knob', RT_DIR + '/nbt_knob', '700'),
    ('rt/nbt_hwvideo', RT_DIR + '/nbt_hwvideo', '700'),
    ('rt/decode_runner', RT_DIR + '/decode_runner', '700'),
    ('rt/nbt_cluster', RT_DIR + '/nbt_cluster', '700'),
    ('rt/audioconn', RT_DIR + '/audioconn', '700'),
    ('rt/accessory_window', RT_DIR + '/accessory_window', '700'),
    ('rt/fifo_http', RT_DIR + '/fifo_http', '700'),
    ('rt/cert.pem', RT_DIR + '/cert.pem', '600'),
    ('rt/key.pem', RT_DIR + '/key.pem', '600'),
    ('rt/ca.pem', RT_DIR + '/ca.pem', '600'),
    ('rt/boot.sh', RT_DIR + '/boot.sh', '700'),
    ('rt/restart.sh', RT_DIR + '/restart.sh', '700'),
    ('rt/incident.sh', RT_DIR + '/incident.sh', '700'),
    ('plugin/libNbtAndroidAuto.so', PLUGIN_DIR + '/libNbtAndroidAuto.so', '755'),
    ('plugin/NbtAndroidAuto.xml', PLUGIN_DIR + '/NbtAndroidAuto.xml', '644'),
    ('plugin/NbtAndroidAuto_ALL_Texts.zip', PLUGIN_DIR + '/NbtAndroidAuto_ALL_Texts.zip', '644'),
    ('plugin/NbtAndroidAuto_ALL_Images.zip', PLUGIN_DIR + '/NbtAndroidAuto_ALL_Images.zip', '644'),
    ('plugin/NbtAndroidAuto.manifest', PLUGIN_DIR + '/NbtAndroidAuto.manifest', '644'),
    ('rt/nbt_reset', RT_DIR + '/nbt_reset', '700'),
]


def payload_dir():
    base = Path(getattr(sys, '_MEIPASS', Path(__file__).resolve().parent))
    return base / 'payload'


# --------------------------------------------------------------------------------------------------------------------
# texts
T = {
    'host': 'NBT IP address',
    'port': 'Port',
    'user': 'User',
    'password': 'Password',
    'install': 'Install / Update',
    'uninstall': 'Uninstall',
    'logs': 'Save diagnostic logs',
    'restart': 'Restart NBT',
    'gateway': 'Gateway IPv4 address',
    'confirm_restart': 'Restart the entire NBT through the car gateway now? Radio and navigation will be interrupted.',
    'intro': 'Connect the laptop to the car via Ethernet (ENET), ignition on, enter IP and root password.',
    'confirm_uninstall': 'Really remove Android Auto from the NBT?',
    'done_install': 'Done. Restart the NBT to load the menu entry: Multimedia -> Android Auto.',
    'done_uninstall': 'Removed. The menu entry is gone after the next iDrive restart.',
    'busy': 'Please wait ...',
    'no_paramiko': 'The Python package "paramiko" is missing: pip install paramiko',
    'error': 'Error',
}


def tr(key):
    return T[key]


class InstallError(Exception):
    pass


def validate_test_root(root):
    if not root:
        return
    if not root.startswith('/') or root.startswith('//') or posixpath.normpath(root) != root or root == '/' or \
            not re.fullmatch(r'/[A-Za-z0-9._/-]+', root) or root.startswith('/var/opt/hmi/data/rw'):
        raise InstallError('Invalid test root; use a separate absolute directory on an isolated VM.')


def validate_provenance(provenance, plugin_data):
    keys = {'schema', 'toolchain', 'hmi_link', 'build_id', 'plugin_sha256', 'api_review'}
    if not isinstance(provenance, dict) or set(provenance) != keys or \
            type(provenance['schema']) is not int or provenance['schema'] != 2:
        raise InstallError('Invalid or unsupported build provenance')
    modes = {'qnx-sdp': ('real', 'stubs', 'missing'),
             'open-experimental': ('real', 'stubs', 'reused', 'missing')}
    toolchain, mode = provenance['toolchain'], provenance['hmi_link']
    if not isinstance(toolchain, str) or not isinstance(mode, str) or \
            toolchain not in modes or mode not in modes[toolchain] or \
            not isinstance(provenance['build_id'], str) or not provenance['build_id'].strip():
        raise InstallError('Invalid build provenance fields')
    digest = provenance['plugin_sha256']
    if mode == 'missing':
        if digest is not None or plugin_data is not None:
            raise InstallError('Build provenance does not match the HMI plugin')
    elif not isinstance(digest, str) or not re.fullmatch(r'[0-9a-f]{64}', digest) or \
            not plugin_data or hashlib.sha256(plugin_data).hexdigest() != digest:
        raise InstallError('Build provenance does not match the HMI plugin')
    review = provenance['api_review']
    if mode == 'missing':
        if review is not None:
            raise InstallError('Missing HMI plugin cannot have API review metadata')
        return provenance
    fields = {'profile', 'profile_sha256', 'declarations_sha256', 'imports', 'unreviewed'}
    providers = {'libAppFramework.A.so', 'libCoreFramework.A.so'}
    if not isinstance(review, dict) or set(review) != fields or \
            review['profile'] != 'original-nbt-direct-capture':
        raise InstallError('Missing or unsupported HMI API review metadata')
    for key in ('profile_sha256', 'declarations_sha256'):
        if not isinstance(review[key], str) or not re.fullmatch(r'[0-9a-f]{64}', review[key]):
            raise InstallError('Invalid HMI API review digest')
    for key in ('imports', 'unreviewed'):
        if not isinstance(review[key], dict) or set(review[key]) != providers:
            raise InstallError('Invalid HMI API review providers')
        for symbols in review[key].values():
            if not isinstance(symbols, list) or any(
                    not isinstance(symbol, str) or not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*', symbol)
                    for symbol in symbols) or len(symbols) != len(set(symbols)):
                raise InstallError('Invalid HMI API review symbols')
    if any(not set(review['unreviewed'][provider]) <= set(review['imports'][provider])
           for provider in providers):
        raise InstallError('Unreviewed HMI APIs are absent from recorded imports')
    return provenance


def is_qnx_hmi_stub(manifest):
    provenance = manifest.get('build_provenance')
    return bool(provenance and provenance['toolchain'] == 'qnx-sdp' and provenance['hmi_link'] == 'stubs')


def has_unreviewed_apis(manifest):
    return any(manifest['build_provenance']['api_review']['unreviewed'].values())


def check_install_allowed(manifest, allow_qnx_hmi_stubs=False, allow_experimental_framework_api=False):
    if is_qnx_hmi_stub(manifest) and not allow_qnx_hmi_stubs:
        raise InstallError('QNX SDP HMI stub-linked payload requires --allow-qnx-hmi-stubs or GUI confirmation')
    if has_unreviewed_apis(manifest) and not allow_experimental_framework_api:
        raise InstallError('Unreviewed HMI APIs require --allow-experimental-framework-api or GUI confirmation')


def confirm_gui_install(manifest, confirm):
    if is_qnx_hmi_stub(manifest):
        if not confirm('This QNX SDP payload uses HMI link stubs. '
                       'Vehicle compatibility is not established by the build. Install anyway?'):
            return False
    if has_unreviewed_apis(manifest):
        return confirm('This payload uses new or unreviewed HMI framework APIs. '
                       'Offline tests do not establish vehicle safety. Install experimental features anyway?')
    return True


# --------------------------------------------------------------------------------------------------------------------
# SSH access (exec channels only: the NBT's sshd has no reliable SFTP)
class Nbt:
    def __init__(self, host, port, user, password=None, key_file=None, log=print, known_hosts=None):
        self.log = log
        self.client = paramiko.SSHClient()
        if known_hosts:
            try:
                self.client.load_host_keys(str(known_hosts))
            except (OSError, ValueError, paramiko.SSHException) as exc:
                raise InstallError('Cannot load SSH known-hosts file: %s' % exc) from exc
            self.client.set_missing_host_key_policy(paramiko.RejectPolicy())
        else:
            self.client.set_missing_host_key_policy(paramiko.AutoAddPolicy())
        try:
            pkey = paramiko.RSAKey.from_private_key_file(key_file) if key_file else None
            self.client.connect(host, port=port, username=user, password=password, pkey=pkey,
                                disabled_algorithms={'pubkeys': ['rsa-sha2-512', 'rsa-sha2-256']} if pkey else None,
                                look_for_keys=False, allow_agent=False, timeout=20, banner_timeout=60,
                                auth_timeout=60)
        except paramiko.AuthenticationException:
            self.client.close()
            raise InstallError('Login failed: wrong user or password.')
        except paramiko.BadHostKeyException as exc:
            self.client.close()
            raise InstallError('SSH host key mismatch for %s.' % host) from exc
        except paramiko.SSHException as exc:
            self.client.close()
            if not known_hosts and 'host key' in str(exc).lower():
                raise InstallError('The NBT only offers ssh-rsa host keys, which paramiko %s no longer supports. '
                                   'Use paramiko 3.x: pip install "paramiko>=3.4,<4"' % paramiko.__version__)
            raise InstallError('SSH error: %s' % exc)
        except (socket.timeout, OSError) as exc:
            self.client.close()
            raise InstallError('No connection to %s:%d (%s). Cable, IP address and ignition?' % (host, port, exc))
        key = self.client.get_transport().get_remote_server_key()
        self.log('SSH %s@%s:%d  host key %s %s' % (user, host, port, key.get_name(),
                                                   hashlib.sha256(key.asbytes()).hexdigest()[:32]))
        self.client.get_transport().set_keepalive(15)

    def close(self):
        self.client.close()

    def run(self, command, stdin=b'', timeout=120, check=True):
        channel = self.client.get_transport().open_session(timeout=20)
        channel.settimeout(timeout)
        channel.exec_command(command)
        if stdin:
            view = memoryview(stdin)
            for offset in range(0, len(view), 32768):
                channel.sendall(view[offset:offset + 32768])
        channel.shutdown_write()
        out, err = bytearray(), bytearray()
        deadline = time.monotonic() + timeout
        while True:
            while channel.recv_ready():
                out.extend(channel.recv(65536))
            while channel.recv_stderr_ready():
                err.extend(channel.recv_stderr(65536))
            if channel.exit_status_ready() and not channel.recv_ready() and not channel.recv_stderr_ready():
                break
            if time.monotonic() > deadline:
                channel.close()
                raise InstallError('Timeout: ' + command)
            time.sleep(0.02)
        code = channel.recv_exit_status()
        channel.close()
        if check and code != 0:
            raise InstallError('Command failed (%d): %s\n%s' % (code, command, (err or out).decode('utf-8', 'replace')))
        return code, bytes(out), bytes(err)

    def put(self, data, target, mode):
        """Write data to target atomically: target.tmp, read back, compare, chmod, rename."""
        tmp = target + '.tmp'
        self.run("cat > '%s'" % tmp, stdin=data)
        _, back, _ = self.run("cat '%s'" % tmp)
        if back != data:
            self.run("rm -f '%s'" % tmp, check=False)
            raise InstallError('Read-back mismatch: ' + target)
        self.run("chmod %s '%s' && mv '%s' '%s'" % (mode, tmp, tmp, target))


# --------------------------------------------------------------------------------------------------------------------
def _crc_table():
    table = []
    for i in range(256):
        c = i << 24
        for _ in range(8):
            c = ((c << 1) ^ 0x04C11DB7) if c & 0x80000000 else (c << 1)
        table.append(c & 0xFFFFFFFF)
    return table


_CRC_TABLE = _crc_table()


def posix_cksum(data):
    """The POSIX cksum CRC (what `cksum` prints first): CRC-32/CKSUM over the data and its length."""
    crc = 0
    for b in data:
        crc = ((crc << 8) & 0xFFFFFFFF) ^ _CRC_TABLE[((crc >> 24) ^ b) & 0xFF]
    n = len(data)
    while n:
        crc = ((crc << 8) & 0xFFFFFFFF) ^ _CRC_TABLE[((crc >> 24) ^ (n & 0xFF)) & 0xFF]
        n >>= 8
    return (~crc) & 0xFFFFFFFF


def installed_sums(nbt, targets):
    """{target: (crc, size)} of the files already on the head unit, from one `cksum` call. Empty when the head unit has
    no cksum or its output is not the POSIX form: then every file is written, as before."""
    code, out, _ = nbt.run('cksum ' + ' '.join("'%s'" % t for t in targets) + ' 2>/dev/null', check=False)
    sums = {}
    for line in out.decode('utf-8', 'replace').splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0].isdigit() and parts[1].isdigit():
            sums[parts[2]] = (int(parts[0]), int(parts[1]))
    return sums


def load_manifest():
    directory = payload_dir()
    manifest_path = directory / 'manifest.json'
    if not manifest_path.exists():
        raise InstallError('Payload missing: ' + str(manifest_path))
    try:
        manifest = json.loads(manifest_path.read_text(encoding='utf-8'))
        if not isinstance(manifest, dict) or not isinstance(manifest.get('files'), list) or \
                not isinstance(manifest.get('version'), str) or \
                not re.fullmatch(r'[A-Za-z0-9._+-]{1,80}', manifest['version']):
            raise InstallError('Invalid payload manifest')
        expected = {source: (target, mode) for source, target, mode in PAYLOAD_FILES}
        seen = set()
        for entry in manifest['files']:
            if not isinstance(entry, dict) or set(entry) != {'source', 'target', 'mode', 'size', 'sha256'}:
                raise InstallError('Invalid payload entry')
            source = entry['source']
            if not isinstance(source, str) or source not in expected or source in seen or \
                    (entry['target'], entry['mode']) != expected[source]:
                raise InstallError('Unexpected or duplicate payload file: %s' % source)
            seen.add(source)
            if type(entry['size']) is not int or entry['size'] <= 0 or \
                    not isinstance(entry['sha256'], str) or not re.fullmatch(r'[0-9a-f]{64}', entry['sha256']):
                raise InstallError('Invalid payload size or digest: ' + source)
            path = directory
            for component in source.split('/'):
                path = path / component
                if path.is_symlink():
                    raise InstallError('Payload symlink is not allowed: ' + source)
            data = path.read_bytes()
            if len(data) != entry['size'] or hashlib.sha256(data).hexdigest() != entry['sha256']:
                raise InstallError('Payload damaged: ' + source)
            entry['data'] = data
        if seen != set(expected):
            raise InstallError('Payload missing required files: ' + ', '.join(sorted(set(expected) - seen)))
        plugins = [entry for entry in manifest['files'] if entry['source'] == 'plugin/libNbtAndroidAuto.so']
        if len(plugins) != 1 or plugins[0]['target'] != PLUGIN_DIR + '/libNbtAndroidAuto.so':
            raise InstallError('Build provenance requires exactly one HMI plugin at its expected target')
        validate_provenance(manifest['build_provenance'], plugins[0]['data'])
    except (OSError, ValueError, KeyError, TypeError) as exc:
        raise InstallError('Invalid payload manifest or files: %s' % exc) from exc
    return manifest


def preflight(nbt, log, root):
    code, out, _ = nbt.run('uname -s; uname -m; uname -r', check=False)
    info = out.decode('utf-8', 'replace').split()
    log('System: ' + ' '.join(info))
    if not info or info[0] != 'QNX':
        raise InstallError('This is not a QNX head unit (uname: %s).' % ' '.join(info))
    checks = [
        ("test -d '%s/var/opt/hmi/data/rw'" % root, 'HMI data directory /var/opt/hmi/data/rw', True),
        ("test -x '%s/opt/mm/bin/NmeCmdLine'" % root, 'Cinemo NmeCmdLine (video decoder)', True),
        ("test -f '%s/opt/mm/lib/cinemo/cinemo_classes.xml'" % root, 'Cinemo configuration', True),
        ("test -f '%s/opt/sys/lib/libsys_dsi_colibry.so.3'" % root, 'DSI library (iDrive controller)', False),
        ("test -e '%s/dev/DisplayManager:0'" % root, 'DisplayManager', False),
    ]
    for command, what, required in checks:
        ok = nbt.run(command, check=False)[0] == 0
        log(('  ok      ' if ok else ('  MISSING ' if required else '  warning ')) + what)
        if required and not ok:
            raise InstallError('Unsupported head unit: %s not found. Only the original NBT is supported.' % what)
    if nbt.run('test -d /opt/hmi/ID5/data/ro/Plugins/NbtAad -o -d /var/opt/hmi/data/rw/Plugins/NbtAad',
               check=False)[0] == 0:
        log('  warning another Android Auto solution (NbtAad) is installed - do not run both at once')
    probe = root + RT_DIR + '/.write-test'
    nbt.run("mkdir -p '%s' '%s'" % (root + RT_DIR, root + PLUGIN_DIR))
    if nbt.run("touch '%s' && rm -f '%s'" % (probe, probe), check=False)[0] != 0:
        raise InstallError('The HMI data directory is read-only.')


def gateway_address(value):
    value = value.strip()
    if not value:
        return ''
    try:
        ip = ipaddress.IPv4Address(value)
    except ValueError as exc:
        raise InstallError('Gateway must be an IPv4 address.') from exc
    if ip.is_unspecified or ip.is_loopback or ip.is_multicast or value == '255.255.255.255':
        raise InstallError('Gateway must be a unicast address on the vehicle network.')
    return str(ip)


def enet_route(host):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as route:
        route.connect((host, 9))
        local = ipaddress.IPv4Address(route.getsockname()[0])
        peer = route.getpeername()[0]
    if not local.is_link_local:
        raise InstallError('Gateway search requires a link-local ENET interface; enter its address manually.')
    return str(local), peer


def discover_on_enet(local, peer, timeout):
    deadline = time.monotonic() + timeout
    gateways = set()
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        probe.bind((local, 0))
        probe.sendto(struct.pack('>IH', 0, 0x11), ('169.254.255.255', 6811))
        while (remaining := deadline - time.monotonic()) > 0:
            probe.settimeout(remaining)
            try:
                data, (sender, _) = probe.recvfrom(512)
            except socket.timeout:
                break
            if sender not in (peer, local) and ipaddress.IPv4Address(sender).is_link_local:
                if b'DIAGADR' in data[6:] and b'BMWVIN' in data[6:]:
                    gateways.add(sender)
    if len(gateways) > 1:
        raise InstallError('Multiple gateways answered; enter the correct address manually.')
    return next(iter(gateways), '')


def discover_gateway(host, timeout=3.0):
    """Find one ZGW on the link-local ENET interface used to reach the NBT."""
    local, peer = enet_route(host)
    return discover_on_enet(local, peer, timeout)


def select_gateway(nbt, log, root, gateway, host):
    if gateway:
        return gateway_address(gateway), True
    code, data, _ = nbt.run("cat '%s%s/gateway'" % (root, RT_DIR), check=False)
    if code == 0:
        try:
            stored = gateway_address(data.decode('ascii', 'replace'))
            if stored:
                return stored, False
        except InstallError:
            log('Stored gateway address is invalid.')
    if host and not root:
        try:
            found = discover_gateway(host)
            if found:
                return found, True
            log('No gateway answered the ENET search.')
        except (OSError, InstallError) as exc:
            log('Gateway search failed: %s' % exc)
    return '', False


def store_gateway(nbt, log, root, address):
    nbt.put((address + '\n').encode('ascii'), root + RT_DIR + '/gateway', '600')
    log('Stored NBT reset gateway: ' + address)


def refresh_gateway(nbt, log, host, root=''):
    if root or not host:
        raise InstallError('Gateway refresh requires an NBT address and is unavailable with a test root.')
    try:
        address = discover_gateway(host)
    except OSError as exc:
        raise InstallError('Gateway search failed: %s' % exc) from exc
    if not address:
        raise InstallError('No gateway answered the ENET search. The saved address was not changed.')
    store_gateway(nbt, log, root, address)
    return address


def restart_nbt(nbt, log, gateway='', host='', root=''):
    if root:
        raise InstallError('Restart NBT is disabled with a test root.')
    helper = RT_DIR + '/nbt_reset'
    if nbt.run("test -x '%s'" % helper, check=False)[0] != 0:
        raise InstallError('Install the NBT reset helper before restarting.')
    address, _ = select_gateway(nbt, log, root, gateway, host)
    if not address:
        raise InstallError('Gateway unavailable. Enter the gateway IPv4 address.')
    try:
        code, out, err = nbt.run(
            "LD_LIBRARY_PATH=/lib:/usr/lib:/opt/sys/lib:/boot/lib:/opt/hmi/lib '%s' '%s'" % (helper, address),
            timeout=30, check=False)
    except (InstallError, paramiko.SSHException, EOFError, OSError) as exc:
        raise InstallError('NBT restart unconfirmed; verify the head unit before retrying.') from exc
    if code != 0:
        reason = {1: 'Gateway communication failed', 2: 'NBT refused the reset'}.get(code, 'NBT restart unconfirmed')
        detail = (err or out).decode('utf-8', 'replace').strip()
        raise InstallError('%s%s.' % (reason, ': ' + detail if detail else ''))
    log('NBT accepted the diagnostic reset.')


def enet_timeout(deadline):
    remaining = deadline - time.monotonic()
    if remaining <= 0:
        raise TimeoutError('ENET reset deadline expired')
    return remaining


def read_hsfz(sock, size, deadline):
    data = bytearray()
    while len(data) < size:
        sock.settimeout(enet_timeout(deadline))
        chunk = sock.recv(size - len(data))
        if not chunk:
            raise ConnectionError('Gateway closed the connection')
        data.extend(chunk)
    return data


def restart_nbt_enet(host, log, root=''):
    if root or not host:
        raise InstallError('ENET restart requires an NBT address and is unavailable with a test root.')
    deadline = time.monotonic() + 18
    try:
        local, peer = enet_route(host)
        if not ipaddress.IPv4Address(peer).is_link_local:
            raise InstallError('ENET restart requires the NBT link-local address.')
        gateway = discover_on_enet(local, peer, min(3, enet_timeout(deadline)))
        if not gateway:
            raise InstallError('No gateway answered on ENET. No reset was sent.')
        log('Connecting to ZGW %s from %s over ENET.' % (gateway, local))
        sock = socket.create_connection((gateway, 6801), timeout=min(5, enet_timeout(deadline)),
                                        source_address=(local, 0))
    except OSError as exc:
        raise InstallError('Could not reach the gateway over ENET; no reset was sent: %s' % exc) from exc

    request = bytes.fromhex('00 00 00 04 00 01 F4 63 11 01')
    alive = bytes.fromhex('00 00 00 02 00 13 00 F4')
    pending = False
    retries = 0
    with sock:
        try:
            sock.settimeout(enet_timeout(deadline))
        except TimeoutError as exc:
            raise InstallError('ENET reset deadline expired before sending the reset.') from exc
        try:
            sock.sendall(request)
            while True:
                length, control = struct.unpack('>IH', read_hsfz(sock, 6, deadline))
                if length > 256 or (control == 1 and length < 3):
                    raise ValueError('Invalid HSFZ frame length')
                body = read_hsfz(sock, length, deadline)
                if control == 0x12:
                    sock.settimeout(enet_timeout(deadline))
                    sock.sendall(alive)
                elif 0x40 <= control <= 0x4F:
                    raise ValueError('HSFZ gateway error %04X' % control)
                elif control == 1 and body[:2] == b'\x63\xf4':
                    uds = body[2:]
                    if uds[:2] == b'\x51\x01':
                        log('NBT accepted the diagnostic reset.')
                        return
                    if len(uds) < 3 or uds[:2] != b'\x7f\x11':
                        continue
                    if uds[2] == 0x78:
                        pending = True
                    elif uds[2] == 0x21 and pending:
                        raise ValueError('Busy reply after response pending')
                    elif uds[2] == 0x21 and retries < 2 and deadline - time.monotonic() > 1:
                        retries += 1
                        time.sleep(1)
                        sock.settimeout(enet_timeout(deadline))
                        sock.sendall(request)
                    else:
                        raise InstallError('NBT refused the reset: 7F 11 %02X.' % uds[2])
        except (OSError, ValueError) as exc:
            raise InstallError('NBT restart unconfirmed; verify the head unit before retrying: %s' % exc) from exc


def read_versions(nbt, log, root=''):
    hmi_path = root + '/opt/hmi/data/ro/version.txt'
    code, data, _ = nbt.run("cat '%s'" % hmi_path, check=False)
    hmi = ' '.join(data.decode('utf-8', 'replace').split())[:160] if code == 0 else ''
    software = clock = ''
    if not root:
        code, data, _ = nbt.run("sloginfo 2>/dev/null | grep 'Application Version:' | tail -1", check=False)
        if code == 0:
            match = re.search(r'Application Version:\s*(\S+)', data.decode('utf-8', 'replace'))
            software = match.group(1) if match else ''
        code, data, _ = nbt.run("date '+%Y-%m-%d %H:%M:%S %Z'", check=False)
        if code == 0:
            clock = data.decode('utf-8', 'replace').strip()
    lines = ['NBT software: ' + (software or 'unavailable'), 'HMI version: ' + (hmi or 'unavailable'),
             'NBT clock: ' + (clock or 'unavailable')]
    year = re.match(r'^(\d{4})-', clock)
    if year and int(year.group(1)) < 2020:
        lines.append('Warning: head-unit clock is before 2020; Android Auto may fail to connect.')
    for line in lines:
        log(line)
    return '\n'.join(lines) + '\n'


def install(nbt, log, root='', force=False, restart=False, allow_qnx_hmi_stubs=False, gateway='', host='',
            allow_experimental_framework_api=False):
    manifest = load_manifest()
    check_install_allowed(manifest, allow_qnx_hmi_stubs, allow_experimental_framework_api)
    validate_test_root(root)
    gateway = gateway_address(gateway)
    log('Package %s, %d files' % (manifest.get('version', '?'), len(manifest['files'])))
    if 'build_provenance' in manifest:
        provenance = manifest['build_provenance']
        log('Build: %s, HMI link: %s (%s)' %
            (provenance['toolchain'], provenance['hmi_link'], provenance['build_id']))
    read_versions(nbt, log, root)
    preflight(nbt, log, root)
    nbt.run("chmod 700 '%s'" % (root + RT_DIR))
    # the manifest of the plugin goes last: the HMI must never see a half package
    files = sorted(manifest['files'], key=lambda e: e['target'].endswith('.manifest'))
    for directory in sorted({(root + e['target']).rsplit('/', 1)[0] for e in files}):
        nbt.run("mkdir -p '%s'" % directory)     # every target directory exists before the first write
    # files whose content is already on the head unit are not written again (same CRC and size as `cksum` reports;
    # --force writes everything)
    sums = {} if force else installed_sums(nbt, [root + e['target'] for e in files])
    skipped = 0
    plugin_updated = False
    for entry in files:
        target = root + entry['target']
        name = entry['target'].split('/')[-1]
        if sums.get(target) == (posix_cksum(entry['data']), len(entry['data'])):
            nbt.run("chmod %s '%s'" % (entry['mode'], target))
            log('  same  %-46s %8d bytes' % (name, len(entry['data'])))
            skipped += 1
            continue
        log('  write %-46s %8d bytes' % (name, len(entry['data'])))
        nbt.put(entry['data'], target, entry['mode'])
        if name == 'libNbtAndroidAuto.so':
            plugin_updated = True
    log('  %d of %d files unchanged, not written again' % (skipped, len(files)))
    dpi = root + RT_DIR + '/vid.dpi'
    nbt.run("test -f '%s' || echo 100 > '%s'" % (dpi, dpi))
    nbt.run("rm -f '%s/disabled'" % (root + RT_DIR))
    nbt.run("echo '%s' > '%s/VERSION'" % (manifest.get('version', '?'), root + RT_DIR))
    address, write_gateway = select_gateway(nbt, log, root, gateway, host)
    if write_gateway:
        store_gateway(nbt, log, root, address)
    _, out, _ = nbt.run("ls -l '%s' '%s'" % (root + RT_DIR, root + PLUGIN_DIR), check=False)
    log(out.decode('utf-8', 'replace').rstrip())
    if restart and not root:
        log('  restarting Android Auto runtime (restart.sh)')
        nbt.run("'%s/restart.sh'" % RT_DIR)
        if plugin_updated:
            log('  note: libNbtAndroidAuto.so changed; restart iDrive to load the updated HMI plugin')
        else:
            log('Done. Android Auto runtime restarted.')
        return
    log(tr('done_install'))


def uninstall(nbt, log, root=''):
    preflight_root = root + '/var/opt/hmi/data/rw'
    if nbt.run("test -d '%s'" % preflight_root, check=False)[0] != 0:
        raise InstallError('HMI data directory not found.')
    nbt.run("test -d '%s' && touch '%s/disabled'" % (root + RT_DIR, root + RT_DIR), check=False)
    if not root:
        log('  stopping the Android Auto service')
        nbt.run('slay -f -Q -s TERM native_service', check=False)
        nbt.run('slay -f -Q -s TERM nbt_cluster', check=False)     # hides its cluster graphics on exit
        time.sleep(3)
    for directory in (PLUGIN_DIR, RT_DIR):
        nbt.run("rm -r '%s'" % (root + directory), check=False)
        still = nbt.run("test -e '%s'" % (root + directory), check=False)[0] == 0
        log('  %s %s' % ('NOT removed' if still else 'removed', directory))
        if still:
            raise InstallError('Could not remove ' + directory)
    log(tr('done_uninstall'))


def save_logs(nbt, log, target_zip, root=''):
    sources = []
    for directory in (root + RT_DIR + '/logs', root + RT_DIR + '/logs.prev', root + RT_DIR + '/snapshots'):
        code, out, _ = nbt.run("ls '%s'" % directory, check=False)
        if code == 0:
            sources += [directory + '/' + name for name in out.decode('utf-8', 'replace').split()]
    history = root + RT_DIR + '/history'
    code, out, _ = nbt.run("ls '%s'" % history, check=False)
    if code == 0:
        sources.extend(history + '/' + name for name in out.decode('ascii', 'replace').splitlines()
                       if re.fullmatch(r'run-[0-9]{8}-[0-9]{6}-[0-9]+\.txt', name))
    sources += ['/fs/ram3/nbt-aa-plugin.log', '/fs/ram3/nbt-reboot.log', '/fs/ram3/nbt-aa-boot.log',
                '/fs/ram3/nbt-aa-state', '/fs/ram3/nbt-cluster.log',
                root + RT_DIR + '/VERSION', root + RT_DIR + '/vid.dpi']
    count = 0
    with zipfile.ZipFile(target_zip, 'w', zipfile.ZIP_DEFLATED) as archive:
        archive.writestr('versions.txt', read_versions(nbt, log, root))
        for path in sources:
            code, data, _ = nbt.run("cat '%s'" % path, check=False)
            if code == 0:
                archive.writestr(path.lstrip('/'), data)
                count += 1
        _, data, _ = nbt.run('uname -a; ls -l %s %s; pidin 2>&1 | grep -e native_service -e nbt_ -e NmeCmdLine'
                             % (root + RT_DIR, root + PLUGIN_DIR), check=False)
        archive.writestr('overview.txt', data)
    log('%d files saved: %s' % (count, target_zip))


ACTIONS = {'install': install, 'uninstall': uninstall}


# --------------------------------------------------------------------------------------------------------------------
def run_cli(args):
    if args.cli == 'restart-enet':
        if args.root or args.gateway:
            raise InstallError('ENET restart discovers the gateway and does not accept --root or --gateway.')
        if not args.confirm_enet_restart:
            raise InstallError('Add --confirm-enet-restart to confirm the head-unit restart.')
        restart_nbt_enet(args.host, print)
        return
    if args.cli == 'install':
        check_install_allowed(load_manifest(), args.allow_qnx_hmi_stubs, args.allow_experimental_framework_api)
        validate_test_root(args.root)
    if args.cli == 'restart' and args.root:
        raise InstallError('Restart NBT is disabled with a test root.')
    if args.cli == 'refresh-gateway' and (args.root or args.gateway):
        raise InstallError('Gateway refresh discovers the address over ENET; omit --root and --gateway.')
    gateway = gateway_address(args.gateway)
    if paramiko is None:
        sys.exit(tr('no_paramiko'))
    password = None if args.key else getpass.getpass('%s %s@%s: ' % (tr('password'), args.user, args.host))
    nbt = Nbt(args.host, args.port, args.user, password=password, key_file=args.key,
              known_hosts=args.known_hosts)
    try:
        if args.cli == 'logs':
            save_logs(nbt, print, args.output or 'nbt-aa-logs-%s.zip' % time.strftime('%Y%m%d-%H%M%S'),
                      args.root)
        elif args.cli == 'restart':
            restart_nbt(nbt, print, gateway=gateway, host=args.host)
        elif args.cli == 'refresh-gateway':
            refresh_gateway(nbt, print, args.host)
        else:
            if args.cli == 'install':
                install(nbt, print, args.root, force=args.force, restart=args.restart,
                        allow_qnx_hmi_stubs=args.allow_qnx_hmi_stubs, gateway=gateway, host=args.host,
                        allow_experimental_framework_api=args.allow_experimental_framework_api)
            else:
                ACTIONS[args.cli](nbt, print, args.root)
    finally:
        nbt.close()


def run_gui(args):
    import tkinter as tk
    from tkinter import filedialog, messagebox, scrolledtext, ttk

    root = tk.Tk()
    root.title(APP_NAME)
    root.minsize(640, 460)
    frame = ttk.Frame(root, padding=12)
    frame.pack(fill='both', expand=True)
    ttk.Label(frame, text=tr('intro'), wraplength=600).grid(row=0, column=0, columnspan=4, sticky='w', pady=(0, 10))
    fields = {}
    widgets = []
    for row, (key, default, show) in enumerate([('host', args.host, ''), ('port', str(args.port), ''),
                                                 ('user', args.user, ''), ('password', '', '*')], start=1):
        ttk.Label(frame, text=tr(key)).grid(row=row, column=0, sticky='w', pady=2)
        var = tk.StringVar(value=default)
        entry = ttk.Entry(frame, textvariable=var, show=show, width=32)
        entry.grid(row=row, column=1, sticky='w', pady=2)
        widgets.append(entry)
        fields[key] = var
    ttk.Label(frame, text=tr('gateway')).grid(row=5, column=0, sticky='w')
    fields['gateway'] = tk.StringVar(value=args.gateway)
    gateway_entry = ttk.Entry(frame, textvariable=fields['gateway'], width=32)
    gateway_entry.grid(row=5, column=1, sticky='w')
    widgets.append(gateway_entry)
    buttons = ttk.Frame(frame)
    buttons.grid(row=6, column=0, columnspan=4, sticky='w', pady=10)
    output = scrolledtext.ScrolledText(frame, height=16, state='disabled', font=('Courier', 9))
    output.grid(row=7, column=0, columnspan=4, sticky='nsew')
    frame.rowconfigure(7, weight=1)
    frame.columnconfigure(3, weight=1)
    messages = queue.Queue()

    def log(text):
        messages.put(str(text))

    def set_busy(busy):
        for widget in widgets:
            widget.configure(state='disabled' if busy else 'normal')

    def pump():
        while not messages.empty():
            item = messages.get()
            if item == '\0done':
                set_busy(False)
                continue
            if isinstance(item, tuple):
                fields['gateway'].set(item[0])
                continue
            if item == '\0installed':
                if messagebox.askyesno(APP_NAME, tr('confirm_restart')):
                    start('restart')
                continue
            output.configure(state='normal')
            output.insert('end', item + '\n')
            output.see('end')
            output.configure(state='disabled')
        root.after(100, pump)

    def start(action, extra=None):
        if action == 'restart-enet':
            set_busy(True)
            host = fields['host'].get().strip()

            def work_enet():
                try:
                    restart_nbt_enet(host, log, args.root)
                except InstallError as exc:
                    log('%s: %s' % (tr('error'), exc))
                finally:
                    messages.put('\0done')

            threading.Thread(target=work_enet, daemon=True).start()
            return
        if action == 'refresh-gateway' and (args.root or not fields['host'].get().strip()):
            messagebox.showerror(tr('error'),
                                 'Gateway refresh requires an NBT address and is unavailable with a test root.')
            return
        allow_stubs = False
        allow_apis = False
        if action == 'install':
            try:
                manifest = load_manifest()
                validate_test_root(args.root)
                if not confirm_gui_install(manifest, lambda text: messagebox.askyesno(APP_NAME, text)):
                    return
                allow_stubs = is_qnx_hmi_stub(manifest)
                allow_apis = has_unreviewed_apis(manifest)
                check_install_allowed(manifest, allow_stubs, allow_apis)
            except (InstallError, OSError, ValueError, KeyError) as exc:
                messagebox.showerror(tr('error'), str(exc))
                return
        if paramiko is None:
            messagebox.showerror(tr('error'), tr('no_paramiko'))
            return
        try:
            port = int(fields['port'].get())
            gateway = gateway_address(fields['gateway'].get()) if action in ('install', 'restart') else ''
        except (ValueError, InstallError) as exc:
            messagebox.showerror(tr('error'), str(exc))
            return
        host, user, password = fields['host'].get().strip(), fields['user'].get().strip(), fields['password'].get()
        set_busy(True)
        log('--- ' + time.strftime('%H:%M:%S') + ' ' + tr('busy'))

        def work():
            nbt = None
            installed = False
            try:
                nbt = Nbt(host, port, user, password=password or None, key_file=args.key, log=log,
                          known_hosts=args.known_hosts)
                if action == 'logs':
                    save_logs(nbt, log, extra, args.root)
                elif action == 'restart':
                    restart_nbt(nbt, log, gateway=gateway, host=host, root=args.root)
                elif action == 'refresh-gateway':
                    messages.put((refresh_gateway(nbt, log, host),))
                else:
                    if action == 'install':
                        install(nbt, log, args.root, allow_qnx_hmi_stubs=allow_stubs, gateway=gateway, host=host,
                                allow_experimental_framework_api=allow_apis)
                        installed = not args.root
                    else:
                        ACTIONS[action](nbt, log, args.root)
            except InstallError as exc:
                log('%s: %s' % (tr('error'), exc))
            except Exception as exc:  # unexpected: show it instead of dying silently
                log('%s: %s: %s' % (tr('error'), type(exc).__name__, exc))
            finally:
                if nbt:
                    nbt.close()
                messages.put('\0done')
                if installed:
                    messages.put('\0installed')

        threading.Thread(target=work, daemon=True).start()

    def do_uninstall():
        if messagebox.askyesno(APP_NAME, tr('confirm_uninstall')):
            start('uninstall')

    def search():
        host = fields['host'].get().strip()
        if not host or args.root:
            log('Gateway search requires an NBT address and is unavailable with a test root.')
            return
        set_busy(True)

        def work():
            try:
                address = discover_gateway(host)
                if address:
                    messages.put((address,))
                    log('Found NBT reset gateway: ' + address)
                else:
                    log('No gateway answered the ENET search.')
            except (OSError, InstallError) as exc:
                log('Gateway search failed: %s' % exc)
            finally:
                messages.put('\0done')

        threading.Thread(target=work, daemon=True).start()

    def do_restart():
        if args.root:
            messagebox.showerror(tr('error'), 'Restart NBT is disabled with a test root.')
        elif messagebox.askyesno(APP_NAME, tr('confirm_restart')):
            start('restart')

    def do_restart_enet():
        if args.root or not fields['host'].get().strip():
            messagebox.showerror(tr('error'),
                                 'ENET restart requires an NBT address and is unavailable with a test root.')
        elif messagebox.askyesno(APP_NAME, 'Restart the entire NBT directly from this computer over ENET?\n'
                                         'Radio and navigation will be interrupted.'):
            start('restart-enet')

    def do_logs():
        target = filedialog.asksaveasfilename(defaultextension='.zip',
                                              initialfile='nbt-aa-logs-%s.zip' % time.strftime('%Y%m%d-%H%M%S'))
        if target:
            start('logs', target)

    search_button = ttk.Button(frame, text='Search', command=search)
    search_button.grid(row=5, column=2)
    widgets.append(search_button)
    refresh_button = ttk.Button(frame, text='Refresh saved gateway', command=lambda: start('refresh-gateway'))
    refresh_button.grid(row=5, column=3)
    widgets.append(refresh_button)
    for column, (key, command) in enumerate([('install', lambda: start('install')), ('uninstall', do_uninstall),
                                             ('logs', do_logs), ('restart', do_restart)]):
        button = ttk.Button(buttons, text=tr(key), command=command)
        button.grid(row=0, column=column, padx=(0, 8))
        widgets.append(button)
    enet_button = ttk.Button(buttons, text='Restart NBT over ENET', command=do_restart_enet)
    enet_button.grid(row=1, column=0, columnspan=4, sticky='w', pady=(6, 0))
    widgets.append(enet_button)
    try:
        manifest = json.loads((payload_dir() / 'manifest.json').read_text(encoding='utf-8'))
        log('Package: %s (%d files)' % (manifest.get('version', '?'), len(manifest['files'])))
    except Exception as exc:
        log('%s: payload: %s' % (tr('error'), exc))
    if paramiko is None:
        log(tr('no_paramiko'))
    pump()
    root.mainloop()


def main():
    parser = argparse.ArgumentParser(description=APP_NAME)
    parser.add_argument('--cli', choices=['install', 'uninstall', 'logs', 'restart', 'refresh-gateway', 'restart-enet'],
                        help='run without a window')
    parser.add_argument('--confirm-enet-restart', action='store_true',
                        help='restart-enet: confirm restarting the entire head unit')
    parser.add_argument('--host', default=DEFAULT_HOST)
    parser.add_argument('--port', type=int, default=22)
    parser.add_argument('--user', default='root')
    parser.add_argument('--output', help='logs: target zip file')
    parser.add_argument('--gateway', default='', help='install/restart: vehicle gateway IPv4 address')
    parser.add_argument('--force', action='store_true', help='install: write every file, also the unchanged ones')
    parser.add_argument('--restart', action='store_true',
                        help='install: run restart.sh after verifying so runtime updates take effect immediately')
    parser.add_argument('--allow-qnx-hmi-stubs', action='store_true',
                        help='install: explicitly allow a QNX SDP HMI stub-linked payload')
    parser.add_argument('--allow-experimental-framework-api', action='store_true',
                        help='install: explicitly allow new or unreviewed HMI framework imports')
    parser.add_argument('--known-hosts', help='verify the SSH host key against this known_hosts file')
    # development only: key login and installing below a test directory (e.g. in a QNX build VM)
    parser.add_argument('--key', help=argparse.SUPPRESS)
    parser.add_argument('--root', default='', help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.cli:
        try:
            run_cli(args)
        except InstallError as exc:
            sys.exit('%s: %s' % (tr('error'), exc))
    else:
        run_gui(args)


if __name__ == '__main__':
    main()
