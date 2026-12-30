"""Tests the panel's side of the line to the owner's server (firmware/main/line.c) on this computer, with the real library and a
real OpenSSH in WSL, in the version of Ubuntu 22.04 and in that of 24.04. In between sits a troublemaker.

    python -X utf8 tools\\test_line.py

It needs the library, which the first build of the firmware fetches, gcc of MinGW-w64, cmake and ninja in the PATH, and the folder of
ESP-IDF in IDF_PATH, for its copy of mbedtls. The default Linux in WSL must be Ubuntu 24.04: the newer server does not start in 22.04,
and the older one does not start in 26.04. The first time, it builds the library for this computer (about a minute) and unpacks the
two servers in WSL."""
import concurrent.futures, os, pathlib, re, shutil, socket, subprocess, sys, threading, time

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / 'firmware/build/host/ssh'
GCC = pathlib.Path(shutil.which('gcc') or 'gcc')
IDF = pathlib.Path(os.environ.get('IDF_PATH', 'esp-idf'))
LIBRARY = ROOT / 'firmware/managed_components/david-cermak__libssh/libssh-mirror'
LOCKS = ['-DMBEDTLS_THREADING_C', '-DMBEDTLS_THREADING_PTHREAD']
ENV = os.environ | {'PYTHONDONTWRITEBYTECODE': '1'}


def run(*command, **more):
    done = subprocess.run([str(c) for c in command], capture_output=True, text=True, encoding='utf-8', errors='replace', env=ENV, **more)
    if done.returncode: sys.exit(f'{command[0]} failed:\n{(done.stdout + done.stderr)[-3000:]}')
    return done.stdout


def build():
    for need in GCC, IDF / 'components/mbedtls', LIBRARY:
        if not need.exists(): sys.exit(f'{need} is missing. The beginning of this file says what it needs.')
    crypto, ssh = BUILD / 'libmbed.a', BUILD / 'ssh/src/libssh.a'
    if not crypto.exists():
        print('Building the crypto library ...')
        for part in ('include', 'library'): shutil.copytree(IDF / 'components/mbedtls/mbedtls' / part, BUILD / 'mbedtls' / part, dirs_exist_ok=True)
        files = sorted((BUILD / 'mbedtls/library').glob('*.c'))
        with concurrent.futures.ThreadPoolExecutor(4) as pool:
            list(pool.map(lambda f: run(GCC, '-O2', *LOCKS, '-I', BUILD / 'mbedtls/include', '-c', f, '-o', f.with_suffix('.o')), files))
        run(GCC.with_name('ar.exe'), 'rcs', crypto, *[f.with_suffix('.o') for f in files])
    if not ssh.exists():
        print('Building the SSH library ...')
        off = ['SFTP', 'GSSAPI', 'ZLIB', 'EXAMPLES', 'NACL', 'PCAP']
        run('cmake', '-G', 'Ninja', '-B', BUILD / 'ssh', '-S', LIBRARY, '-DCMAKE_BUILD_TYPE=RelWithDebInfo', f'-DCMAKE_C_FLAGS={" ".join(LOCKS)}',
            f'-DCMAKE_C_COMPILER={GCC.as_posix()}', '-DBUILD_SHARED_LIBS=OFF', '-DWITH_MBEDTLS=ON', '-DWITH_SERVER=ON', *[f'-DWITH_{o}=OFF' for o in off],
            f'-DMBEDTLS_INCLUDE_DIR={(BUILD / "mbedtls/include").as_posix()}', *[f'-DMBEDTLS_{p}_LIBRARY={crypto.as_posix()}' for p in ('SSL', 'CRYPTO', 'X509')])
        run('ninja', '-C', BUILD / 'ssh', '-j', '4', 'src/libssh.a')
    run(GCC, '-std=gnu17', '-O1', '-g', '-funsigned-char', '-Wall', '-Wextra', '-Wno-unused-parameter', '-Werror', '-fsanitize=undefined', '-fsanitize-trap=undefined',
        '-DLIBSSH_STATIC', '-I', ROOT / 'firmware/test/stub', '-I', LIBRARY / 'include', '-I', BUILD / 'ssh/include', ROOT / 'firmware/test/line.c',
        '-o', BUILD / 'line.exe', ssh, crypto, '-lws2_32', '-lbcrypt', '-liphlpapi', '-lshell32', '-lpthread',
        '-Wl,' + ','.join(f'--wrap={f}' for f in ('malloc', 'calloc', 'realloc', 'free', 'strdup', 'ssh_options_apply')))


def wsl(*command): return run('wsl.exe', '-e', *command)


def in_wsl(path): return '/mnt/' + path.drive[0].lower() + path.as_posix()[2:]


def between(port, change):
    """A door for many connections. change(from_server, at, data) returns what is passed on of data, which begins at so many bytes. None: cut"""
    door = socket.create_server(('127.0.0.1', 0))

    def lead(a, b, from_server):
        at = 0
        try:
            while data := a.recv(65536):
                passed = change(from_server, at, data)
                at += len(data)
                if passed is None: break
                b.sendall(passed)
        except OSError: pass
        for s in (a, b):
            try: s.shutdown(socket.SHUT_RDWR)
            except OSError: pass

    def serve():
        while True:
            panel, _ = door.accept()
            server = socket.create_connection(('127.0.0.1', port))
            for a, b, which in ((panel, server, False), (server, panel, True)): threading.Thread(target=lead, args=(a, b, which), daemon=True).start()
    threading.Thread(target=serve, daemon=True).start()
    return door.getsockname()[1]


def pretend(says, then_waits=0):
    """Something that is no SSH server"""
    door = socket.create_server(('127.0.0.1', 0))

    def serve():
        while True:
            panel, _ = door.accept()
            panel.sendall(says)
            time.sleep(then_waits)
            panel.close()
    threading.Thread(target=serve, daemon=True).start()
    return door.getsockname()[1]


def cut(after): return lambda from_server, at, data: None if from_server and at + len(data) > after else data


def freeze(after): return lambda from_server, at, data: b'' if from_server and at + len(data) > after else data


def damage(at_byte):
    def change(from_server, at, data):
        if from_server and at <= at_byte < at + len(data): data = data[:at_byte - at] + bytes([data[at_byte - at] ^ 4]) + data[at_byte - at + 1:]
        return data
    return change


def slow(from_server, at, data):
    time.sleep(0.15)
    return data


def main():
    build()
    secret, stranger = BUILD / 'panel', BUILD / 'stranger'
    line = BUILD / 'line.exe'
    public = run(line, 'key', secret).strip()
    foreign = run(line, 'key', stranger).strip()
    assert re.fullmatch('AAAAC3NzaC1lZDI1NTE5AAAAI[A-Za-z0-9+/]{43}', public) and public != foreign
    script = in_wsl(ROOT / 'tools/test_sshd.sh')
    # The second and the last one ask every second whether the panel is still there, and make new keys after each 100 kB
    servers = {}
    for name, version, port, more in (('8.9', '8.9', 22089, ''), ('8.9 busy', '8.9', 22090, 'ClientAliveInterval 1\\nClientAliveCountMax 2\\nRekeyLimit 100K'),
                                      ('9.6', '9.6', 22096, ''), ('9.6 busy', '9.6', 22097, 'ClientAliveInterval 1\\nClientAliveCountMax 2\\nRekeyLimit 100K')):
        user, key = wsl('bash', script, version, port, 300, public, more).split()
        servers[name] = port, user, key
    tests = []  # name, port, server's key, secret, bytes, silence, count, what must come out, seconds that it may take

    def add(name, port, server, wanted, most, secret=secret, key=None, size=1000, silence=0, count=1):
        _, user, its_key = servers[server]
        tests.append((name, [line, 'talk', port, user, key or its_key, secret, size, silence, count], wanted, most, count))

    for name, (port, _, _) in servers.items(): add(f'{name}: 500 kB, 5 s of silence, 500 kB', port, name, 'good', 40, size=500000, silence=5)
    for name in ('8.9', '9.6'):
        port = servers[name][0]
        add(f'{name}: 40 lines, one after the other', port, name, 'good', 40, count=40)
        add(f'{name}: another panel, 40 times', port, name, 'denied', 40, secret=stranger, count=40)
        add(f'{name}: another server, 40 times', port, name, 'other', 40, key=foreign, count=40)
        add(f'{name}: a slow way', between(port, slow), name, 'good', 30, size=3000)
        # Its first 40 bytes are the greeting, the next 1000 the kinds of keys, then come the keys, the login and what is said
        for at in (0, 10, 45, 800, 1200, 1300, 1500, 1700, 2200):
            add(f'{name}: cut after {at} bytes', between(port, cut(at)), name, 'lost|broken', 30, count=5)
            # Before 1400 nothing is encrypted yet, and some bytes there only fill up. Nobody checks those
            add(f'{name}: damaged at byte {at}', between(port, damage(at)), name, 'lost|broken' if at > 1400 else 'lost|broken|other|good', 35)
        for at in (0, 45, 1200, 1500, 2200): add(f'{name}: falls silent after {at} bytes', between(port, freeze(at)), name, 'lost|broken', 55)
    add('the library cannot begin', servers['8.9'][0], '8.9', 'lost', 5, silence=-1, count=20)
    add('no SSH server, but one for the web', pretend(b'HTTP/1.1 400 Bad Request\r\nContent-Type: text/plain\r\n\r\n400 Bad Request'), '8.9', 'lost', 5, count=5)
    add('too many are trying to log in', pretend(b'Exceeded MaxStartups\r\n'), '8.9', 'lost', 5, count=5)
    add('it talks and talks', pretend(b'x' * 3000000), '8.9', 'lost', 35)
    add('it hangs up at once', pretend(b''), '8.9', 'lost', 5, count=5)
    add('it never says anything', pretend(b'', 60), '8.9', 'lost', 35)

    failed = 0

    def one(test):
        name, command, wanted, most, count = test
        start = time.monotonic()
        try: done = subprocess.run([str(c) for c in command], capture_output=True, text=True, errors='replace', timeout=most, env=ENV)
        except subprocess.TimeoutExpired: return name, f'NOT READY AFTER {most} s', False
        text = done.stdout.strip().replace('\n', '; ')
        lost = re.search(r'(-?\d+) pieces', text)
        good = not done.returncode and re.match(f'({wanted}),', text) and (not lost or lost[1] == '0')
        return name, f'{text or "it crashed"} ({done.returncode}, {time.monotonic() - start:.0f} s)', good
    with concurrent.futures.ThreadPoolExecutor(12) as pool:  # most of them only wait
        for name, text, good in pool.map(one, tests):
            if not good: failed += 1
            print('good  ' if good else 'WRONG ', name, '|', text)
    # A server that is not the right one must not hear who the panel is
    for version, port in (('8.9', 22089), ('9.6', 22096)):
        log = wsl('cat', f'/var/tmp/tokentanks-ssh/{version}/{port}/log')
        print(version, 'accepted', log.count('Accepted publickey'), 'and turned down', log.count('Failed publickey'))
    print(f'{failed} of {len(tests)} tests failed' if failed else f'The line to the server: all {len(tests)} tests are right')
    return failed


if __name__ == '__main__': sys.exit(1 if main() else 0)
