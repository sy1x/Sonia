# Sonia

Sonia is a freestanding x86-64 operating system. UEFI loads Limine, which starts
the ELF64 kernel. The initial environment is a single keyboard-driven shell.

## Build and run

On Apple Silicon macOS, use GNU Make, Python 3, Clang, LLD and QEMU with EDK II.
The command line tools provide Make and Python on the development host.
Install missing toolchains with `brew install llvm lld qemu`.

```sh
make -j4
make run
```

The build creates `build/sonia.elf`, the programs under `build/apps/` and
`build/sonia.img`. All boot assets are
in the repository. The image builder writes a regular file without mounts,
device access or elevated privileges. QEMU runs under TCG with networking
disabled, read-only firmware code and temporary overlays for firmware variables
and the boot image. Use the QEMU window for input. Close it to stop the VM.

### Display

Sonia requests **1280×720** at boot. The default grid is 80 columns by
45 rows, with square 16×16 pixel cells. To change the QEMU display, type
a command at the Sonia prompt.

```text
res
res 1024x768
res 1280x720
res 1920x1080
```

`res` alone prints the current pixel dimensions. `resolution` is an alias.
Use a width divisible by eight, at least 640×400 and within the virtual
adapter's limits. A successful change clears the terminal. Changes last
until shutdown. Use 1920×1080 for 24×24 cells or 1280×720 for 16×16
cells. Both use whole-number bitmap scaling. Other sizes may have slightly
uneven stroke widths. The grid always has 80 columns and adapts its row
count to fit the screen.

### Storage

| Mount | Behavior |
| --- | --- |
| `/system` | Read-only boot modules |
| `/user` | Persists between QEMU sessions in `.sonia/user.img` |
| `/tmp` | Cleared at every boot |

`make run` creates the 8 MiB development disk on first use. The guest
commits changes synchronously. Wait for the next prompt before closing
QEMU. Moving a file into `/tmp` removes it from persistent storage.
The boot disk and firmware variables still use temporary overlays.

The user image is disposable, excluded from Git and preserved by
`make clean`. Stop the VM before copying or moving it. To start with an
empty volume, move the existing image to a backup path and run
`make run` again. Do not use physical disks or store irreplaceable data.
The initial volume format is provisional and has no migration tool.

If the volume cannot mount, Sonia displays `/user read only`. Use
`/tmp` for temporary work. Preserve the original disk before investigating
an error. COM1 logs diagnostics, submitted commands and output to the
host terminal. Avoid entering sensitive data.

Override `CC`, `LD`, `QEMU`, `FIRMWARE` and `VARS` on the Make command line
for other installations. Use matching EDK II code and variable templates.
Run `make clean` when changing compilers or build flags.

## Shell

The prompt starts in `/user`. Paths are case-sensitive. Use double quotes
around an argument containing spaces. Quotes do not nest and have no escapes.

| Command | Action |
| --- | --- |
| `ls [path]` | List a directory |
| `pwd`, `cd path` | Print or change the working directory |
| `mkdir path` | Create a directory |
| `write path "text"` | Create or replace a text file |
| `cat path` | Read a file |
| `mv old new` | Move or rename to an unused full destination path |
| `rm path` | Remove a file or empty directory |
| `op path` | Open a text file, browse a directory or run a program |
| `res [WIDTHxHEIGHT]` | Show or change the display resolution |
| `mem` | Show free allocator memory |
| `clear` | Clear the display |

Left and Right move the cursor. Home and End or Ctrl+A and Ctrl+E jump to
the ends. Backspace and Delete remove characters. Up recalls the last line.
Down, Escape or Ctrl+C clear the line. Tab and Shift+Tab cycle commands
from an empty prompt. Enter submits.

## Foreground programs

Editor, Files, Compiler and Browser are independent foreground programs.
Escape closes each program or cancels the active prompt. Ctrl+C forces an immediate exit and can discard
unsaved work. Use Escape to get the normal discard prompt in Editor or Compiler.

```text
op editor
op editor "notes for today"
op files
op compiler
op compiler "source file"
op browser
op /user
op "/user/notes for today"
```

The four short program names select the system programs. Use an
explicit relative path such as `./editor` for a document with that name.
`op files path` opens a directory. `op editor path` can start a new file
at a missing path. A new file is created on the first successful save.

### Editor

| Key | Action |
| --- | --- |
| Arrows, Home, End | Move through the document or current line |
| Enter, Tab | Insert a newline or spaces to the next four-column tab stop |
| Backspace, Delete | Remove the previous or following character |
| Ctrl+O, Ctrl+N | Open a path or start a blank document |
| Ctrl+S | Save, prompting for a path if unnamed |
| Ctrl+D | Delete the current file after confirmation |
| Escape | Cancel a prompt or close Editor |

An asterisk marks unsaved edits. The editor accepts printable ASCII and
line feeds, up to 4095 bytes. Long lines scroll horizontally. Paths in
application prompts are literal, including spaces. Omit shell quotes there.

### Files

| Key | Action |
| --- | --- |
| Up, Down, Home, End | Select an entry |
| Enter | Open a directory, document or program |
| Right, Left or Backspace | Enter the selected directory or go to its parent |
| Tab, Shift+Tab | Cycle through user, system and temporary storage |
| Ctrl+N, Ctrl+G | Create an empty file or directory |
| Ctrl+R | Rename or move to an unused destination path |
| Ctrl+D | Delete a file or empty directory after confirmation |
| Escape | Cancel a prompt or close Files |

Paths entered in Files are relative to the displayed directory unless
they start with `/`. Browsing leaves the shell's working directory intact.
Opening a document replaces Files with Editor. Closing Editor returns to
the shell. Only Y confirms deletion, replacement or discarding changes.

### Compiler

`op compiler [path]` opens the source editing interface. It shares Editor's
keys, file limits and save behavior. The status line shows the one-based
line and column. Use Ctrl+O to open an existing source document or Ctrl+S
to name and save a new one. No language, syntax, build command, output
format or compilation result is defined. Opening a text path directly
with `op` still selects Editor.

### Browser

`op browser` opens an empty terminal. Escape returns to the shell.
There is no address field, content, network device or request handling.

### Additional components

To package a compatible
internal component, pass a space-separated list of ELF file paths in
`MODULES`. For example, given an existing file named `tool.elf`, use
`make run MODULES=tool.elf` and then `op /system/tool.elf` at the Sonia
prompt. Use unique basenames consisting of letters, digits, dots, hyphens
and underscores, starting with a letter, digit or underscore. Avoid spaces
in build paths. Running plain `make run` again omits optional modules.

The shell displays a nonzero exit
status or a short error. See the [internal ABI](docs/abi.md) for executable
layout and system calls. Run only trusted components. Programs inherit
access to the terminal and writable files, including persistent user data.

## Checks

- `make -j4 test` runs native, application, process and storage tests, plus 11 headless
  QEMU memory and exception cases. Each memory diagnostic
  deliberately faults. Its serial log stays in `build/fault-N/serial.log`.
  The ordinary guest log and prompt capture stay in `build/boot-normal/`.
- `make -j4 apps-test` drives all four programs through QEMU's keyboard,
  checks square glyphs and selection highlighting, changes resolutions
  and reopens documents after a cold restart on a disposable volume.
- `make -j4 process-test` builds a separate image with assembly fixtures
  and malformed ELF files. It tests ring 3, system calls, fault recovery
  and cleanup without attaching the user disk. See `build/programs/serial.log`.
- `make -j4 storage-test` runs seven QEMU boots covering the terminal,
  input queue, handles, persistence and recovery. Test disks live in a
  temporary directory under `build/`. Logs stay in `build/boot-*/`.
- `make -j4 memory-test` runs the diagnostic guests alone. For one case,
  use `make memory-case-5` with the number from the development record.
- `make reproducible` forces a second build and compares disk images byte for byte.
- `make clean` removes the default build tree.

See [architecture](docs/architecture.md) and [development record](docs/development.md).
