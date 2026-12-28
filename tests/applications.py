"""Exercise the actual application displays and keyboard, including a cold restart."""
import re
import time
from pathlib import Path


def run(mode, folder, press, request, expect, enter):
    font = bytes(int(x, 16) for x in re.findall(r'0x([0-9a-fA-F]{2})',
                 Path('vendor/font8x8/font8x8_basic.h').read_text().split('= {', 1)[1]))
    assert len(font) == 1024

    width, height = 1280, 720

    def capture():
        shot = folder / 'screen.ppm'
        request('screendump', filename=str(shot))
        header, dimensions, maximum, pixels = shot.read_bytes().split(b'\n', 3)
        assert header == b'P6' and maximum == b'255'
        return tuple(map(int, dimensions.split())), pixels

    def check(row, text, inverse=False):
        side = min(width // 80, height // 25)
        x0 = (width - side * 80) // 2
        y0 = (height % side) // 2
        deadline = time.monotonic() + 6
        while time.monotonic() < deadline:
            time.sleep(.09)
            dimensions, pixels = capture()
            if dimensions != (width, height):
                continue
            # Compare every pixel except the final source row under the cursor.
            for index, ch in enumerate(text):
                for v in range(side):
                    y = v * 8 // side
                    # Lowercase rows 2 and 3 start one pixel earlier at 16 px.
                    if 'a' <= ch <= 'z':
                        for boundary in (2, 3):
                            start = (boundary * side + 7) // 8
                            if start - side // 16 <= v < start:
                                y = boundary
                    if y == 7:
                        break
                    off = ((y0 + row * side + v) * width + x0 + index * side) * 3
                    bits = font[ord(ch) * 8 + y] ^ (255 if inverse else 0)
                    expected = bytes(255 if bits & (1 << (x * 8 // side)) else 0
                                     for x in range(side))
                    if pixels[off:off + side * 3:3] != expected:
                        break
                if y != 7:
                    break
            else:
                return
        raise AssertionError((row, text, dimensions, (folder / 'serial.log').read_bytes()[-250:]))

    def resolution(w, h):
        nonlocal width, height
        enter(f'res {w}x{h}')
        width, height = w, h
        check(0, '> ')
        enter('resolution', f'{w}x{h}\n')

    def type_text(s):
        for c in s:
            press({' ': 'spc', '/': 'slash', '\n': 'ret', '.': 'dot'}.get(c, c))

    def open_app(name):
        type_text('op ' + name + '\n')
        expect('> op ' + name + '\n')

    def close():
        press('esc')
        expect('\n> ')

    expect('\n> ', 45)
    if mode == 'apps':
        enter('ls /system', 'editor\nfiles\ncompiler\nbrowser\n')
        open_app('editor')
        check(0, 'Editor', True)
        type_text('ac')
        press('left')
        press('b')
        press('end')
        type_text('\nline')
        check(1, 'abc')
        check(2, 'line')
        press('ctrl+s')
        check(44, 'Save  ')
        type_text('note\n')
        check(44, 'Saved')
        press('ctrl+n')
        check(1, '    ')
        press('ctrl+o')
        type_text('note\n')
        check(1, 'abc')
        press('end')
        press('x')
        press('esc')
        check(44, 'Discard changes?')
        press('n')
        check(1, 'abcx')
        press('backspace')
        press('down')
        press('end')
        press('2')
        press('ctrl+s')
        check(44, 'Saved')
        close()
        enter('cat note', 'abc\nline2\n')
        open_app('files')
        check(0, 'Files    /user')
        check(1, 'note', True)
        press('tab')
        check(0, 'Files    /system')
        press('ctrl+n')
        type_text('test\n')
        check(44, 'Read only')
        press('shift+tab')
        check(0, 'Files    /user')
        press('ctrl+g')
        type_text('docs\n')
        check(1, 'docs/', True)
        press('down')
        check(2, 'note', True)
        press('ctrl+r')
        type_text('docs/new\n')
        check(1, 'docs/', True)
        press('ret')
        check(0, 'Files    /user/docs')
        check(1, 'new', True)
        press('ctrl+n')
        type_text('new\n')
        check(44, 'Exists')
        press('ctrl+n')
        type_text('blank\n')
        check(1, 'blank', True)
        press('ctrl+d')
        press('n')
        check(1, 'blank', True)
        press('ctrl+d')
        press('y')
        check(1, 'new', True)
        press('ret')
        check(0, 'Editor    /user/docs/new', True)
        check(2, 'line2')
        press('end')
        press('z')
        press('ctrl+s')
        check(44, 'Saved')
        close()
        enter('cat docs/new', 'abcz\nline2\n')
        open_app('compiler source')
        check(0, 'Compiler    source', True)
        type_text('first\nsecond')
        check(44, 'Ln 2  Col 7')
        press('ctrl+s')
        check(44, 'Saved')
        close()
        enter('cat source', 'first\nsecond\n')
        open_app('browser')
        time.sleep(.25)
        dimensions, pixels = capture()
        assert dimensions == (1280, 720)
        assert pixels.count(255) == 16 * 2 * 3 and set(pixels) == {0, 255}
        type_text('abc')
        assert capture()[1] == pixels
        close()
        print('Editor, Files, Compiler editing and empty Browser passed')
    else:
        enter('res', '1280x720\n')
        enter('res 0x0', 'Invalid argument\n')
        enter('res 641x480', 'Unsupported resolution\n')
        enter('res 4096x4096', 'Unsupported resolution\n')
        enter('res 1024x768x32', 'Invalid argument\n')
        enter('res', '1280x720\n')
        resolution(1024, 768)
        open_app('compiler source')
        check(0, 'Compiler    source', True)
        check(1, 'first')
        check(2, 'second')
        check(63, 'Ln 1  Col 1')
        press('end')
        press('x')
        press('esc')
        check(63, 'Discard changes?')
        press('y')
        expect('\n> ')
        enter('cat source', 'first\nsecond\n')
        resolution(1920, 1080)
        open_app('files')
        check(0, 'Files    /user')
        check(44, 'Tab Storage')
        close()
        resolution(800, 600)
        open_app('editor docs/new')
        check(1, 'abcz')
        check(59, '^O Open')
        close()
        resolution(1280, 720)
        open_app('docs')
        check(0, 'Files    /user/docs')
        check(1, 'new', True)
        press('backspace')
        check(0, 'Files    /user')
        close()
        open_app('docs/new')
        check(1, 'abcz')
        check(2, 'line2')
        press('ctrl+d')
        check(44, 'Delete file?')
        press('y')
        check(1, '    ')
        close()
        enter('cat docs/new', 'Not found\n')
        enter('rm docs')
        open_app('editor /tmp/a')
        check(44, 'New file')
        type_text('tmp')
        press('ctrl+s')
        check(44, 'Saved')
        close()
        enter('cat /tmp/a', 'tmp\n')
        open_app('editor /system/attempt')
        type_text('kept')
        press('ctrl+s')
        check(44, 'Read only')
        check(0, 'Editor *', True)
        check(1, 'kept')
        press('esc')
        press('y')
        expect('\n> ')
        open_app('editor')
        type_text('a' * 80 + 'b')
        check(1, 'a' * 78 + 'b')
        press('home')
        check(1, 'a' * 80)
        press('end')
        type_text('\n' * 43 + 'bottom')
        check(43, 'bottom')
        press('esc')
        press('y')
        expect('\n> ')
        print('Reopen, associations, deletion, failed save and scrolling passed')
