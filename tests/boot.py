"""Exercise the actual PS/2 and display paths via QEMU's stdio monitor."""
import json
import re
from pathlib import Path
import subprocess
import sys
import time

folder = Path(sys.argv[1])
serial = folder / 'serial.log'
serial.write_bytes(b'')
vm = subprocess.Popen(sys.argv[3:] + ['-display', 'none', '-serial',
                      'file:' + str(serial), '-qmp', 'stdio'],
                      stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)


def request(action, **args):
    vm.stdin.write(json.dumps({'execute': action, 'arguments': args}) + '\n')
    vm.stdin.flush()
    while True:
        reply = json.loads(vm.stdout.readline())
        if 'error' in reply:
            raise RuntimeError(reply)
        if 'return' in reply:
            return reply['return']


def expect(suffix, timeout=5, offset=0):
    start = time.monotonic()
    while True:
        data = serial.read_bytes()[offset:].replace(b'\r', b'')
        if data.endswith(suffix.encode()):
            return
        if vm.poll() is not None or time.monotonic() - start > timeout:
            raise AssertionError((suffix, data[-500:]))
        time.sleep(.03)


def press(key):
    keys = [{'type': 'qcode', 'data': k} for k in key.split('+')]
    request('send-key', keys=keys, **{'hold-time': 12})
    time.sleep(.045)


def enter(line, result='', keys=None):
    aliases = {' ': 'spc', '/': 'slash', '"': 'shift+apostrophe', '.': 'dot'}
    for k in (line if keys is None else keys):
        press(aliases.get(k, k))
    press('ret')
    expect('> ' + line + '\n' + result + '> ')


def power_off(command):
    for key in command:
        press(key)
    press('ret')
    assert vm.wait(timeout=10) == 0
    assert serial.read_text().endswith('> ' + command + '\n')


def screen():
    path = folder / 'screen.ppm'
    time.sleep(.15)
    request('screendump', filename=str(path))
    header, dimensions, maximum, pixels = path.read_bytes().split(b'\n', 3)
    assert header == b'P6' and maximum == b'255'
    w, h = map(int, dimensions.split())
    assert len(pixels) == w * h * 3
    assert set(pixels) == {0, 255}
    assert (w, h) == (1280, 720)
    x, y = 0, 0
    for row in range(h):
        scan = pixels[row*w*3:(row+1)*w*3]
        if y <= row < y + 16:
            assert not scan[:x*3].count(255) and not scan[(x+48)*3:].count(255)
        else:
            assert not scan.count(255)
    assert pixels.count(255) > 24
    return pixels


def normal():
    expect('\n> ', 45)
    initial = screen()
    enter('help', 'ls [path|/pgm|/tl]\ncd path\npwd\nmkdir path\nwrite path "text"\ncat path\n'
          'cp source destination\nstat [path]\nmv source destination\nrm path\nmem\n'
          'op path [argument]\noptions\nres [WIDTHxHEIGHT|save|reset]\n'
          'textsize [PIXELS|auto|save|reset]\n'
          'shutdown (or sd)\nrestart (or rs)\nhelp\nclear (or cl)\n',
          ['shift+tab', 'shift+tab'])
    enter('help ls', 'Invalid argument\n')
    enter('resolution', 'Unknown command\n')
    enter('pwd', '/user\n', ['p', 'd', 'left', 'w'])
    enter('pwd', '/user\n', ['up'])
    enter('ls /', 'system/\nuser/\ntmp/\n', ['x', 'esc', 'tab', ' ', '/'])
    enter('ls /tl', 'editor\nfiles\ncompiler\nbrowser\noptions\n')
    enter('ls /pgm')
    enter('mkdir test')
    enter('cd test')
    enter('write "one file" "two words"')
    enter('cat "one file"', 'two words\n')
    enter('mv "one file" /tmp/new')
    enter('cat /tmp/new', 'two words\n')
    enter('rm /tmp/new')
    enter('cat /tmp/new', 'Not found\n')
    enter('write /system/x y', 'Read only\n')
    enter('cd ..')
    enter('rm test')
    enter('pwd', '/user\n', ['p', 'x', 'backspace', 'w', 'd'])
    enter('write long ' + 'a' * 80)
    enter('cat long', 'a' * 80 + '\n')
    enter('rm long')
    enter('clear', keys=['shift+tab'])
    assert screen() == initial
    enter('pwd', '/user\n')
    enter('cl')
    assert screen() == initial
    enter('res 1024x768')
    enter('textsize 20')
    for command in ('restart', 'rs'):
        offset = serial.stat().st_size
        for key in command:
            press(key)
        press('ret')
        expect('\n> ', 45, offset=offset)
        assert b'kernel paging active' in serial.read_bytes()[offset:]
        if command == 'restart':
            enter('res', '1024x768\n')
            enter('textsize', '20 px, range 8-25\n')
            enter('textsize auto')
            enter('res reset')
        else:
            enter('res', '1280x720\n')
            enter('textsize', '16 px (auto), range 8-28\n')
    power_off('shutdown')
    print('UEFI boot, prompt, keyboard, shell and RAM files passed')


def process_test():
    expect('\n> ', 45)
    enter('cd /system')
    tools = 'editor\nfiles\ncompiler\nbrowser\noptions\n'
    programs = ('check\nkernel\nreadonly\nguard\nnx\nprivileged\nloop\nkey\nterm\ndropped\nbadstack\n'
                'short\nmachine\ntable\ndynamic\nwx\noutside\nalign\nentry\noverlap\nrange\nhuge\n')
    enter('ls /tl', tools)
    enter('ls /pgm', programs)
    enter('ls', tools + programs)

    def start(name):
        for k in 'op ' + name:
            press('spc' if k == ' ' else k)
        press('ret')
        expect('> op ' + name + '\n')

    def free_memory():
        previous = serial.stat().st_size
        for k in ['m', 'e', 'm', 'ret']:
            press(k)
        expect(' KiB free\n> ')
        return int(re.search(rb'(\d+) KiB free', serial.read_bytes()[previous:]).group(1))

    before = free_memory()
    for name in 'short machine table dynamic wx outside align entry overlap range'.split():
        enter('op ' + name, 'Invalid executable\n')
    enter('op huge', 'Out of memory\n')
    assert free_memory() == before
    for _ in range(2):
        enter('op check', 'abc\nExit 7\n')
        enter('rm /tmp/test')
        assert free_memory() == before
    enter('op badstack', 'Program fault\n')
    enter('op term')
    start('key')
    press('a')
    expect('Exit 97\n> ')
    for name in ('loop', 'key'):
        start(name)
        press('ctrl+c')
        expect('Interrupted\n> ')
    for name, vector, error in [('kernel', 14, 5), ('readonly', 14, 7),
                                ('guard', 14, 6), ('nx', 14, 21),
                                ('privileged', 13, 0), ('dropped', 14, 4)]:
        previous = serial.stat().st_size
        for k in 'op ' + name:
            press('spc' if k == ' ' else k)
        press('ret')
        expect('Program fault\n> ')
        diagnostic = f'exception {vector:#018x} error {error:#018x}'
        assert diagnostic.encode() in serial.read_bytes()[previous:], name
        if name == 'kernel':
            enter('rm /tmp/test')
        assert free_memory() == before
    enter('pwd', '/system\n')
    print('ELF validation, ring 3, syscalls, cancellation and isolation passed')


try:
    assert 'QMP' in json.loads(vm.stdout.readline())
    request('qmp_capabilities')
    mode = sys.argv[2]
    if mode in ('allocate', 'badblock', 'badroot', 'badpage', 'readerror', 'alias', 'reclaim',
                'apps', 'documents', 'copying', 'copied', 'editing', 'restore', 'reset', 'unsupported', 'damaged'):
        from applications import run
        run(mode, folder, press, request, expect, enter)
    elif mode in ('slow', 'slow-header', 'slow-index', 'slow-data'):
        degraded = mode != 'slow'
        expect('/user read only\n> ' if degraded else '\n> ', 45)
        enter('cat note', 'older\n' if degraded else 'newer\n')
        access = '  Read only' if degraded else ''
        enter('stat note', f'File  5 bytes{access}  2560 of 3584 bytes free\n')
        if degraded:
            enter('rm note', 'Read only\n')
            enter('cp note /tmp/saved')
            enter('cat /tmp/saved', 'older\n')
        print(mode + ' ATA read recovery passed')
    elif mode in ('index', 'indexedit', 'indexfail', 'indexrecover', 'indexbad', 'indexverify'):
        def written():
            return next(d['stats']['wr_bytes'] for d in request('query-blockstats')
                        if d.get('device') == 'userdisk')

        expect('\n> ', 45)
        if mode == 'index':
            enter('cat alpha', 'old\n')
            enter('mv alpha bravo')
            before = written()
            enter('res save')
            assert written() - before == 512
            before = written()
            enter('mkdir top')
            assert written() - before == 3 * 512
        else:
            enter('cat bravo', 'old\n')
            enter('ls top')
            enter('cat tail', 'new\n' if mode == 'indexverify' else 'old\n')
            if mode == 'indexfail':
                enter('write tail new', 'Disk error\n')
                enter('cat tail', 'old\n')
                enter('rm tail', 'Read only\n')
            if mode == 'indexedit':
                before = written()
                enter('write tail new')
                assert written() - before == 4 * 512
        print(mode + ' multi-level metadata passed')
    elif mode == 'writeerror':
        expect('\n> ', 45)
        enter('mv large note', 'Disk error\n')
        enter('ls', 'large\n')
        enter('rm large', 'Read only\n')
        enter('write /tmp/ok yes')
        enter('cat /tmp/ok', 'yes\n')
        print('Injected header write failure and read-only transition passed')
    elif mode == 'migrate':
        expect('\n> ', 45)
        enter('res save')
        enter('stat large', 'File  65534 bytes  0 of 67072 bytes free\n')
        print('Legacy volume conversion passed')
    elif mode == 'legacy':
        expect('\n> ', 45)
        enter('stat large', 'File  65534 bytes  1524 of 67072 bytes free\n')
        print('Interrupted conversion recovery passed')
    elif mode == 'full':
        expect('\n> ', 45)
        enter('stat large', 'File  3560 bytes  10 of 3584 bytes free\n')
        enter('mkdir /tmp/src')
        enter('write /tmp/src/a kept')
        enter('cp /tmp/src back', 'No space\n')
        enter('cat /tmp/src/a', 'kept\n')
        enter('stat back', 'Not found\n')
        enter('stat', 'Directory  1 entry  10 of 3584 bytes free\n')
        print('Full-volume copy rollback passed')
    elif mode == 'process':
        process_test()
    elif mode == 'normal':
        normal()
    elif mode == 'write':
        expect('handles passed\noverflow test\n', 45)
        for _ in range(128):
            press('x')
        expect('queue ready\n')
        enter('pwd', '/user\n')
        enter('mkdir dir')
        enter('write dir/note first')
        enter('write dir/note second')
        enter('write /tmp/volatile gone')
        enter('write /system/test denied', 'Read only\n')
        print('Buffered input, handles and initial disk writes passed')
    elif mode == 'reopen':
        expect('\n> ', 45)
        enter('ls', 'dir/\nlarge\n')
        enter('cat /tmp/volatile', 'Not found\n')
        enter('cat dir/note', 'second\n')
        enter('cat large', ''.join(chr(97 + i % 26) for i in range(4095)) + '\n')
        enter('rm large')
        enter('mv dir renamed')
        enter('write retained value')
        enter('rm renamed/note')
        print('Reopen, multi-sector reads, rename and deletion passed')
    elif mode in ('verify', 'recover'):
        expect('\n> ', 45)
        enter('cat retained', 'value\n')
        enter('ls renamed', '' if mode == 'verify' else 'note\n')
        enter('cat large', 'Not found\n')
        print(mode + ' snapshot passed')
    elif mode in ('invalid', 'missing', 'shared', 'brokenv2'):
        expect('/user read only\n> ', 45)
        enter('res save', 'Read only\n')
        enter('textsize 20', 'Display setting applied but not saved. Read only\n')
        enter('textsize', '20 px, range 8-28\n')
        enter('write x y', 'Read only\n')
        enter('write /tmp/x ok')
        enter('cat /tmp/x', 'ok\n')
        if mode == 'missing':
            power_off('sd')
        print(mode + ' media passed')
    else:
        case = int(mode)
        names = ['invalid opcode', 'text write', 'constant write', 'heap execution',
                 'stack overflow', 'page fault stack guard', 'double fault stack guard',
                 'lower heap guard', 'upper heap guard', 'released heap page', 'null write']
        expect('panic: cpu fault\n', 45)
        data = serial.read_text(errors='replace')
        assert 'kernel paging active\n' in data and 'memory checks passed\n' in data
        fault = re.search(r'exception (0x\w+) error (0x\w+) rip (0x\w+)(?: cr2 (0x\w+))?', data)
        assert fault, data
        vector, error, rip, cr2 = [int(v, 16) if v else None for v in fault.groups()]
        if case == 1:
            assert (vector, error, cr2) == (6, 0, None)
        else:
            target = int(re.search(r'target (0x\w+)', data).group(1), 16)
            expected = 3 if case in (2, 3) else 17 if case == 4 else 2
            assert (vector, error, cr2) == (14, expected, target), fault.group()
            if case == 4:
                assert rip == target
        print('VM, heap and ' + names[case - 1] + ' passed', flush=True)
finally:
    if vm.poll() is None:
        vm.terminate()
    try:
        vm.wait(timeout=5)
    except subprocess.TimeoutExpired:
        vm.kill()
        vm.wait()
