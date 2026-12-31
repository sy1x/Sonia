# Foreground ABI for x86-64

This is the initial internal component interface. Call numbers and errors
are defined in [sonia/abi.h](../include/sonia/abi.h). It has no dependency
on the kernel's C headers. The future application language and its output
format remain undecided.

## Image and entry

Use a static little-endian ELF64 ET_EXEC for EM_X86_64 with version 1
headers. The kernel reads the program table only. PT_LOAD entries must
be ordered by increasing address with disjoint 4 KiB page ranges. They
must be readable and may additionally be writable or executable. File
offset and virtual address must agree modulo 4096 and any larger declared
power-of-two alignment. Memory beyond the file bytes starts at zero.
The entry point must be inside the file-backed part of executable code.

PT_NULL, PT_PHDR, PT_NOTE, GNU_EH_FRAME and non-executable GNU_STACK
metadata are accepted. The loader rejects other program types. Dynamic
linking, relocations at load time, TLS and shared libraries are unsupported.

| User virtual range | Purpose |
| --- | --- |
| 0 through 0xfff | Unmapped |
| 0x1000 to below 0x400000000000 | ELF segments |
| 0x400000000000 to below 0x7ffffffee000 | Resizable heap |
| 0x7ffffffee000 to below 0x7ffffffef000 | Stack guard |
| 0x7ffffffef000 to below 0x7ffffffff000 | 64 KiB stack |
| 0x7ffffffff000 to below 0x800000000000 | Unmapped |

Entry is at CPL 3 with interrupts enabled and the direction flag clear.
RSP starts at 0x7ffffffff000, aligned to 16 bytes. Other general registers
start at zero. There is no return address, argument vector or runtime.
Use integer registers only. Floating point and SIMD context switching are
unsupported. Terminate with EXIT.

## System calls

Issue `int $0x80` with RAX holding the call number. Arguments A, B and C
use RDI, RSI and RDX respectively. The signed 64-bit result replaces RAX.
The remaining general registers are preserved on normal return. Ignore
unused arguments. No host system call numbers or handles are accepted.

| RAX | Name | A | B | C | Success |
| ---: | --- | --- | --- | --- | --- |
| 0 | EXIT | Status | | | Returns to shell with low 8 bits |
| 1 | PRINT | Text pointer | Byte count | | Bytes printed |
| 2 | KEY | Flags (0 by default) | | | Next decoded key, blocking |
| 3 | HEAP | Desired total bytes | | | Base address |
| 4 | OPEN | Path pointer | Byte count | Mode | Positive descriptor |
| 5 | READ | Descriptor | Destination | Capacity | Bytes copied, zero at EOF |
| 6 | WRITE | Descriptor | Text pointer | Byte count | Bytes written |
| 7 | SEEK | Descriptor | Absolute byte offset | | Zero |
| 8 | CLOSE | Descriptor | | | Zero |
| 9 | CLEAR | | | | Zero |
| 10 | POSITION | Column | Row | | Zero |
| 11 | CELL | Column | Row | Character and inverse flag | Zero |
| 12 | ARGUMENT | Destination | Capacity | | Launch argument length |
| 13 | PATH | Path pointer | Byte count | Destination | Absolute path length |
| 14 | LIST | Directory path | Byte count | Entry pointer | Entry kind, zero at end |
| 15 | MKDIR | Path pointer | Byte count | | Zero |
| 16 | REMOVE | Path pointer | Byte count | | Zero |
| 17 | MOVE | Source path | Byte count | Destination value pointer | Zero |
| 18 | SAVE | Path pointer | Byte count | Text value pointer | Zero |
| 19 | LAUNCH | Path pointer | Byte count | | Replaces the foreground program |
| 20 | ROWS | | | | Current terminal height in character rows |
| 21 | COPY | Source path | Byte count | Destination value pointer | Zero |
| 22 | STAT | Path pointer | Byte count | Info pointer | Entry kind |
| 23 | COLUMNS | | | | Current terminal width in character cells |
| 24 | DISPLAY | Operation | Output pointer, width or text size | Height for mode changes | Zero on success |

PRINT, OPEN and WRITE take explicit lengths of up to 4095 bytes, excluding
the terminator. Embedded NUL bytes are invalid. READ accepts at most 4096
bytes and writes no terminator. The entire requested destination must be
writable even when the file is shorter. Buffer validation precedes file
offset changes.

OPEN modes are 0 for an existing file read-only, 1 for an existing file
read-write, and 2 for create or truncate with read-write access. Relative
paths start at the shell's working directory at launch. SEEK may position
at EOF. WRITE preserves any suffix beyond the overwritten span. Each call
uses the ordinary mount policy, including durable writes under `/user`.
Descriptors are process-local and closed on any termination.

ARGUMENT returns a single string, empty if omitted. PATH resolves an
existing path, including `.` and `..`. Provide a 4096-byte destination
for PATH. Both calls append a NUL and exclude it from the returned length.
ARGUMENT capacity includes the terminator. All path inputs use explicit
lengths of 1 to 4095 bytes. They are resolved against the launch directory.

LIST takes a writable, eight-byte-aligned `struct sonia_entry` as defined
in the public header. Set its 64-bit index to a zero-based child ordinal.
On success it fills the 256-byte name field with a NUL-terminated name.
The result is 1 for a text file, 2 for a directory, or 3 for a boot
program. End of directory returns zero without writing a name. Restart
enumeration after mutations. Ordering follows the live directory.

MOVE, COPY and SAVE take an eight-byte-aligned `struct sonia_value` with a
64-bit pointer and a 64-bit byte count. The nested value excludes its
terminator and cannot contain NUL. MOVE and COPY require an unused destination.
COPY takes the exact new name, including its parent path if needed.
It duplicates a text file or directory tree in one filesystem transaction.
A destination inside the source tree returns `SONIA_INVALID`. Existing
destinations return `SONIA_EXISTS`. Mount roots, system program sources
and read-only destinations return `SONIA_DENIED`.

STAT requires a writable, eight-byte-aligned `struct sonia_info` and
returns the same positive kind codes as LIST. The four unsigned 64-bit
fields are written in the following order.

| Field | Meaning |
| --- | --- |
| `size` | File bytes excluding a text terminator, executable bytes, or immediate directory entries |
| `capacity` | Maximum allocation per generation in bytes, zero without a mounted volume |
| `free_bytes` | Capacity minus committed usage, zero without a mounted volume |
| `read_only` | One if the mount rejects writes, zero otherwise |

Versions 2 and 3 count allocated 512-byte data and index sectors.
Version 3 also counts indirect reference pages. A read error at mount can
leave a validated older tree accessible with `read_only` set. Reading
and copying out are allowed. Mutations return `SONIA_DENIED`.
Version 1 reports packed payload bytes until the first successful
conversion. Free bytes measure room for growth. Replacing existing data
can succeed at zero free bytes. Index growth and sector rounding can
exhaust the budget before the sum of file lengths reaches capacity.
The caller must still handle `SONIA_FULL` and `SONIA_IO`.

SAVE creates or replaces a text file in one filesystem operation and
accepts 0 through `SONIA_TEXT_MAX` (65,534) bytes. The kernel stages the
entire value before replacing any data. SAVE and WRITE return `SONIA_FULL`
if the resulting text would exceed that limit. The smaller per-call WRITE
limit still applies. Multiple READ calls can consume a large document.
REMOVE requires a file without live handles or an empty directory outside
the shell's current ancestor chain. Mount permissions apply to all calls.

LAUNCH checks that the supplied path exists and copies it before exiting.
An error during this initial lookup returns to the caller. After handoff
the shell resolves the path using the same associations as `op`. Errors
from loading the next program appear at the shell. No caller is suspended.

HEAP rounds up to pages, zeroes newly mapped pages and revokes released
pages. Shrinking within a page retains its bytes. Size zero releases the
whole heap. Failed growth leaves existing mappings intact.

Coordinates are zero-based. The terminal has at least 40 columns and 25
rows. Query COLUMNS and ROWS at startup. Geometry stays fixed during a foreground
invocation except for the built-in Options tool. Only that tool can call
DISPLAY. GET fills a writable `struct sonia_display`, MODE applies width
and height, and TEXT applies a pixel size or zero for automatic sizing.
Changes take effect before persistence, so the tool queries the display
again even after a storage error.
The default 1280×720 display has 45 rows. CELL takes a 7-bit ASCII
value with bit 8 set for inverse display. KEY returns ASCII including
Enter (10), Escape (27) and Backspace (8). Values 256 through 264 denote
Left, Right, Up, Down, Home, End, Delete, Shift+Tab and overflow
respectively. Set bit 0 of KEY's flags to receive 265 when Shift is
pressed and released on its own. Set bit 1 to return 0 after approximately
half a second when no key arrives. Ctrl+C terminates the foreground
program. There is no mouse or background event loop.

| Return | Meaning |
| ---: | --- |
| -1 | Invalid argument or unsupported file operation |
| -2 | Invalid user buffer or insufficient page permissions |
| -3 | Unknown call |
| -4 | Allocation failure |
| -5 | Invalid descriptor |
| -6 | File missing |
| -7 | Read-only mount or handle |
| -8 | Device error |
| -9 | File or volume capacity exhausted, or filesystem allocation failure |
| -10 | Destination exists |
| -11 | Node busy or directory occupied |
| -12 | Directory required |
| -13 | Target is a directory |
