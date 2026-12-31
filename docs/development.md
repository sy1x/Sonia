# Development record

## First boot

Verified on Apple Silicon macOS with GNU Make 3.81, Python 3.9.6,
Homebrew Clang and LLD 23.1.5, QEMU 11.1.3 and its EDK II firmware.
The test machine uses the PC chipset, a single emulated x86-64 CPU,
128 MiB RAM, standard VGA and a PS/2 keyboard.

The normal image reached the shell through UEFI. QMP sent key events
through the emulated keyboard and checked COM1 output. Tests covered
line editing, history, command cycling, quoted arguments, a line wider
than the terminal, directory navigation, file moves and removal, and
rejection of writes under /system. The captured monochrome prompt matched
pixel for pixel after clearing. A separate build executed UD2 and reported
vector 6, a zero error code and a higher-half instruction address.

Native tests exercised page exhaustion, reuse and zeroing, failed file
allocation rollback, directory cycle prevention, inverse cells, framebuffer
stride, wrapping and scrolling. Independent image builds matched under the
same toolchain. The ELF had no unresolved symbols. At first boot, the only deliberately triggered exception was UD2.

## External material

- [Limine 9.6.7](https://github.com/limine-bootloader/Limine/tree/v9.x-binary)
  supplies the EFI executable and protocol header. Its license accompanies
  the executable in `vendor/limine`. BOOTX64.EFI SHA-256 is
  `c1d6c34cf827e0c5cb0f3546d2db8568dd29aae26833a6332db5532b823503c3`.
- [Daniel Hepper's font8x8](https://github.com/dhepper/font8x8)
  supplies the public-domain basic Latin bitmaps. The source header retains
  the attribution.

## Kernel memory milestone

Sonia now switches to a fresh four-level paging hierarchy before entering
the shell. The loader's active tables are retired but their frames have not
been reclaimed. The kernel enforces write protection and NX. Page faults
have a separate reporting stack. The shell's 4 KiB input buffer moved out
of the ordinary stack to avoid a frame larger than its guard.

The new heap serves RAM filesystem nodes and text buffers. The native suite
uses a bounded virtual arena and the page allocator to test 5,000 deterministic
allocation and release steps, data integrity and frame accounting.

The headless QEMU suite uses the same PC, 128 MiB and EDK II setup as first
boot. The ordinary image exercises the display, keyboard, shell and RAM
files after the CR3 switch. Each diagnostic image first checks alignment,
bounds, duplicate mappings, partial rollback on exhaustion, a 513-page
mapping crossing a page-table boundary, zeroed frames, splitting, merging,
reuse, oversized allocations and restoration of free-page counts.

Each diagnostic guest then deliberately stops on one exception. The harness
checks the vector and error code, and compares CR2 against the intended
address for every page fault. For NX, RIP must also equal that address.

| Case | Operation | Expected vector and error |
| --- | --- | --- |
| 1 | Invalid opcode after switching tables | 6, 0 |
| 2–3 | Write to instructions or constants | 14, 0x03 |
| 4 | Fetch an instruction from the heap | 14, 0x11 |
| 5 | Push past the ordinary stack bottom | 14, 0x02 |
| 6–7 | Write to each exception stack guard | 14, 0x02 |
| 8–9 | Write to either heap boundary guard | 14, 0x02 |
| 10 | Write through a released heap mapping | 14, 0x02 |
| 11 | Write to address zero | 14, 0x02 |

The native suite, ordinary boot and all 11 diagnostic boots passed.
An independent rebuild produced a byte-identical disk image.

The fault tests verify guard mappings and page-fault delivery. They do
not induce a double fault. Physical hardware, SMP, user address spaces,
boot memory reclamation and alternative firmware remain untested.

## Keyboard, handles and storage milestone

The foreground shell now consumes decoded keyboard events from IRQ1.
File handles track access mode, independent offsets and node lifetime.
The mount layer keeps `/system` read-only, stores `/tmp` in RAM and commits
`/user` to a dedicated secondary IDE master. The interactive image lives
outside the build tree. A separate temporary image is used for automation.

Seven headless QEMU boots exercised the following cases on the PC machine
with 128 MiB of RAM and EDK II. Each restart used a new QEMU process.

| Boot | Verification |
| --- | --- |
| Normal | Prompt pixels, keyboard editing, quoted paths, cross-mount moves and clearing |
| Write | Handle offsets, seek bounds, read-only access, rename while open, busy deletion, queue overflow and four queued keys before the shell starts |
| Reopen | Temporary file absent, overwritten text intact, sibling order preserved, all 4095 bytes of a multi-sector file matched |
| Verify | Directory rename and file deletion persisted after a second restart |
| Recover | Damaging the latest payload restored the preceding generation |
| Invalid | Unrecognized media stayed byte-identical, user writes failed and temporary files worked |
| Missing | Boot reached the shell with a read-only user mount and writable temporary storage |

Native tests exercised a full snapshot slot and a simulated device write
failure. The failed update preserved the previous text and handle offset.
Subsequent writes to that mount were rejected. The volume creation tool
preserved an existing regular image and rejected a symbolic link. The
interactive run target also reached the prompt with its own empty volume.

All seven storage boots, eleven memory and exception regressions and the
native tests passed. An independent boot image rebuild matched byte for byte.

The current format targets small development workloads. Recovery testing
covered corrupted payloads, not physical power loss. A final flush failure
can leave an ambiguous commit. No physical disk was attached to a VM.
The format and handle API remain internal.

## Isolated foreground execution

`op path` now loads a static x86-64 ELF64 component and suspends the shell
until exit, Ctrl+C or a user fault. Each invocation has private user pages,
a guarded stack, a resizable heap and its own descriptor list. The kernel
enters CPL 3 with IRETQ. The [internal ABI](abi.md) documents twelve calls
through interrupt vector 128. The default boot volume includes no programs.
Optional components arrive as separate Limine modules under `/system`.

The process suite built a separate image and booted it in QEMU without
the user disk. Its assembly fixtures were launched through the shell.
The suite checked the following behaviors.

- Ten malformed images were rejected. Cases covered a short header,
  wrong machine, invalid program table, dynamic linking, writable code,
  bad file bounds, invalid alignment, non-executable entry, overlapping
  segments and a kernel address. An oversized memory request failed
  after earlier segments had loaded.
- A repeated launch verified CPL 3, stack alignment, zeroed BSS, heap
  growth and shrinkage, text and file calls, invalid descriptors, unknown
  calls and rejection of kernel, cross-page and read-only buffers.
  The program printed back the file contents and returned status 7.
- Terminal calls ran, keyboard input returned the expected key, and
  Ctrl+C interrupted a busy loop and a blocked key read.
- Kernel reads, code writes, a stack overflow, stack execution, CLI and
  reading a released heap page produced the expected exception vectors
  and error codes. An invalid user return stack was rejected. The shell
  could remove the file left open by a faulting component.
- The allocator returned to the baseline after failed loading, repeated
  runs with temporary file cleanup and the protection tests. The shell
  remained usable throughout.

The native suite and 19 guest boots passed, including seven storage and
eleven memory regressions. A second build produced an identical image.
A same-second module removal initially left a stale image under GNU Make
3.81. The image builder now checks the desired bytes on each build and
atomically replaces changed images. Adding and removing a module restored
the original image byte for byte.

This is a single-CPU execution boundary for trusted internal components.
Programs inherit the shell's filesystem access. There are no resource
quotas, scheduling guarantees, separate user identities or FPU contexts.
The user volume still holds text only. No physical hardware was tested.

## Editor and Files milestone

The default boot image now includes the two independent programs
`/system/editor` and `/system/files`. The shell still starts at a blank
prompt. File and directory associations select the appropriate program.
Files hands off a selection by terminating before the next launch.

The internal ABI gained calls 12 through 19 for launch arguments,
canonical paths, directory enumeration, directory creation, removal,
moves, whole-document saves and foreground replacement. Existing calls
retain their numbers. The kernel stages user strings and validates nested
buffers. The storage format did not change.

Two headless boots ran the normal application image against the same
temporary virtual disk. Tests injected PS/2 input, compared framebuffer
cells to the bitmap font and checked the resulting file bytes in the shell.

| Area | Verified behavior |
| --- | --- |
| Editor | Insertion, multiline navigation, blank document, reopen, save, canceled discard and confirmed deletion |
| Display | Application titles, inverse selection, status messages and horizontal and vertical scrolling |
| Files | Storage switching, parent navigation, directory and file creation, duplicate rejection, move and delete confirmation |
| Handoff | Opening a selected file in Editor, saving changes and returning to the shell |
| Restart | Opening the persisted directory and document via `op`, then deleting the document |
| Failure handling | Read-only creation denied, failed save retained edits, invalid directory result and nested save buffers rejected |

The native tests and all 21 QEMU boots passed. These included two
application boots, one process suite, seven storage boots and eleven
memory diagnostics. A forced independent rebuild matched both program
ELFs and the complete boot image byte for byte. Neither application
had undefined symbols.

The memory diagnostic images omit application modules because their tests
exercise an empty kernel heap before any module nodes are allocated.
The normal boot and storage tests use the packaged applications.

The editor supports one 4095-byte printable ASCII document with line feeds.
Tab inserts spaces. There is no undo history. Ctrl+C is a forced exit.
Files keeps its selection only for the current process. The shell and
applications share permissions. No new language, compiler or networking
behavior has been introduced.

## Compiler, Browser and display milestone

The image now includes all four requested applications. Compiler shares
the document engine with Editor, adds line and column reporting and
accepts an optional source path. It assigns no meaning to the source.
There is no compiler command, placeholder language, generated output or
language-specific file association. Browser presents an empty terminal,
ignores ordinary input and returns on Escape. Networking remains disabled.

The previous renderer stretched the 8×8 font to 8×16. The new renderer
uses square cells. The boot request changed from 640×480 to 1280×720.
The shell's `res` command changes QEMU's standard VGA mode under kernel
control. The new ROWS call lets each foreground program size its cache and
position its status line. Existing call numbers are unchanged.

| Resolution | Square cell side | Columns × rows |
| --- | ---: | ---: |
| 800×600 | 10 px | 80×60 |
| 1024×768 | 12 px | 80×64 |
| 1280×720 | 16 px | 80×45 |
| 1920×1080 | 24 px | 80×45 |

The application tests used a disposable image. Compiler saved two lines,
reopened them in a fresh guest and discarded an unsaved change without
altering the saved bytes. Browser's captured screen contained only the
underline cursor and stayed unchanged after typed text. The display tests
checked actual capture dimensions, bitmap pixels, selection inversion and
terminal layout across the four modes above. Invalid syntax, unsupported
width and insufficient video memory preserved the prior resolution.

Native tests and all 21 automated QEMU boots passed across the application,
storage, process and memory suites. A forced rebuild reproduced the boot
image and each of the four ELF programs byte for byte.

At this milestone, resolution changes lasted for one session. Dynamic changes depend on
the QEMU standard VGA adapter. Other adapters retain the boot framebuffer.
The tests did not exercise physical displays or a failure during hardware
rollback. Fractional bitmap magnification can give individual strokes
uneven thickness even though both axes use identical sampling.

## Display recovery, document editing and storage

The shell saves resolution and text size automatically. The user volume
header holds optional, independently checksummed display settings.
Boot reads it after mounting the newest valid file tree. `res reset`
returns to the firmware dimensions and clears the resolution preference.

Editor and Compiler share undo, redo and case-sensitive text search.
History grows in the foreground process heap. Both programs now read
documents in chunks and save up to 65,534 bytes in one transaction.
This uses the full existing 16-bit length field, including one byte for
the terminator. Writable file buffers are allocated according to content.
Older kernels may reject snapshots containing larger files.

The new `editing-test` suite uses five cold boots on disposable images.
It checks the exact bytes and checksum of a maximum-size save, rejection
of another character, undo across a save, redo invalidation, tab and
newline edits, highlighted search and wraparound. A fresh guest reopened
the document in Compiler at the saved 1024×768 resolution. After reset,
a new guest used 1280×720. Separate trials with an unsupported mode and
a damaged settings checksum retained the latest file generation and
left the disk unchanged.

The storage guest checks extension across a page boundary and the file
offset after a rejected write. The process fixture checks oversized SAVE
and a range crossing into a released heap page. The native disk test
rejects publication of a new header after the payload write and verifies
rollback of the live file and its cursor. A separate host stress run
replayed 15,956 edits under address and undefined behavior sanitizers.

Native tests and all 26 QEMU boots passed. A forced rebuild reproduced
the boot image and all four ELF applications byte for byte.

History and searches are local to the open document. Saves still serialize
the entire user tree. Display tests cover QEMU standard VGA. A device
failure during hardware mode rollback remains untested.

## File copies and storage accounting

The shell gained `cp` and `stat`. Files uses Ctrl+P for copy and Ctrl+T
for details. Ctrl+C remains reserved for foreground cancellation. COPY
and STAT append calls 21 and 22 to the application interface. No volume
format change was needed.

A copy stages a separate tree, preserves sibling order and commits the
destination once. It never replaces an existing name. The kernel tracks
the validated snapshot length to report usable space without serializing
the volume for a query. File sizes exclude the terminator. Directory
counts include only immediate children.

Three disposable QEMU boots exercise this milestone. The first copies a
nested directory from temporary storage in Files, verifies the displayed
sizes, changes the source and checks the copy independently. It also
checks a quoted destination name, rejected copies and a return copy into
temporary storage. A fresh guest verifies the persistent files, sibling
order, restored capacity and empty temporary storage. The last guest
tries a directory copy with ten payload bytes left. The copy fails,
the source remains readable and the entire disk image matches its
pre-boot bytes.

Native tests exercise allocation failure, capacity rollback, empty text
files and copying from a mount that became read-only. The foreground
fixture checks both new calls with records crossing an unmapped page.

The clean build passed the native suite and all 29 QEMU boots. The
boot image and four ELF programs matched the forced rebuild byte for byte.

Copying requires memory for the full duplicate. Persistent copies still
rewrite one complete snapshot. System executables and mount roots are
excluded. No language or network behavior changed.

## Incremental disk allocation and recovery

Volume v2 retains the two header locations and replaces contiguous file
snapshots with a checksummed index and individually allocated 512-byte
file sectors. The first successful persistent change on a v1 volume
converts it. Conversion protects the occupied v1 sectors until publication.
New images start at v2. No application call numbers changed.

A commit reserves the active allocation map, reuses unchanged file sectors,
writes and verifies changed sectors and a new index, then flushes before
publishing the alternate header. The kernel verifies and flushes that
header before exposing the new allocation map. Removed sectors are
reusable in the next transaction. Failed moves and removals now restore
the original sibling position. STAT reports sector usage after conversion.

### Verification

The native suite and all 39 QEMU boots passed in a clean build. A forced
rebuild reproduced the boot image and all four application binaries byte
for byte.

The new `make allocation-test` suite uses ten QEMU guests. Its disposable
264-sector image holds a 65,534-byte document and three index sectors,
filling the 131-sector generation budget. QEMU block statistics measured
the following writes.

| Operation | File sectors | Index and header sectors | Bytes written |
| --- | ---: | ---: | ---: |
| Rename | 0 | 4 | 2048 |
| Create another nonempty file at capacity | 0 | 0 | 0 |
| Replace the first byte in Editor | 1 | 4 | 2560 |

An independent reader checked both generations, data and index checksums,
and all 127 retained data addresses. Moving the file out to temporary
storage released the allocation budget. After intervening writes, moving
it back preserved the complete edited text.

QEMU blkdebug rejected the alternate header write. The guest retained the
original name, rejected further persistent writes and kept temporary
storage writable. A separate pre-publication image recovered v1. Corrupting
the newest data block, header root, index chain or block ownership caused
fallback to the older text. The ownership test duplicated a reference and
recomputed both checksums. Corrupting a shared data sector disabled the
mount without changing the disk.

### Limits

At this milestone every commit still rewrote the directory index. Small files consume at
least one data sector when nonempty. A packed v1 tree may need more space
than the v2 budget. Downgrade requires a separate backup. Hardware power
loss and the behavior of physical write caches were outside the test
environment.

## Incremental metadata and read recovery

Volume v3 replaces the linked index with individually checksummed pages.
The header stores up to 59 references. Larger indexes use groups of 64
references per parent page. Numbering leaves from the end preserves
complete trailing pages when root entries are added. The writer reuses
identical leaves and parent pages and publishes the new root only after
checking and flushing the writes. V1 and v2 images remain readable.
The first successful persistent change converts the active tree to v3.

A device read error during mount now allows recovery from another valid
generation in read-only mode. Serial output distinguishes a failed header
read, a failed generation read and a recovered tree. A failed persistent
write still disables subsequent writes to that mount.

### QEMU measurements

A fresh build passed all 47 automated QEMU boots and the native suite.
The native suite also passed with address and undefined behavior
sanitizers. The rebuilt boot image and four application binaries matched
byte for byte. Separate QEMU injections on the newest header and a
private file data sector both recovered a readable earlier generation.

The allocation fixture uses the same 65,534-byte file as the v2 tests.
The new metadata fixture starts with a v2 index containing two files and
130 directories. After conversion its index spans 67 leaves and two
parent pages. The table reports guest disk writes measured with QMP.

| Operation | Index leaves | Parent pages | Data sectors | Header | Bytes |
| --- | ---: | ---: | ---: | ---: | ---: |
| Rename the large document | 1 | 0 | 0 | 1 | 1024 |
| Replace the first byte in Editor | 1 | 0 | 1 | 1 | 1536 |
| Save display settings on v3 | 0 | 0 | 0 | 1 | 512 |
| Prepend a root directory | 1 | 1 | 0 | 1 | 1536 |
| Replace the last file's three bytes | 1 | 1 | 1 | 1 | 2048 |

An independent reader validated both generations. The two changes to the
larger index replaced leaves 66 and 0 respectively. Each kept the other
66 leaf addresses and the unaffected parent address. Injecting an error
on the new parent write preserved both headers and the old text, including
after a cold boot. Corrupting the new parent checksum also recovered the
previous text. The suite rejected a cyclic v2 index without writing to it.

The metadata read fault test opens the recovered document, checks that
deletion is denied and copies it into temporary storage. One early
parallel run exposed an empty read-only mount instead of the older file.
After adding serial diagnostics the same fault passed 18 consecutive
replays, including six simultaneous guests. The initial cause was not
established.

### Limits

A commit still assembles the logical index in memory. Variable-length
changes can shift several pages. Both generations can share file and
index sectors, so independent backups remain necessary. The tests use
virtual disks and cover direct references and one level of indirection.
Physical power loss and deeper trees remain untested.

## ATA read recovery under latency

The v3 kernel reproduced the empty mount on a disposable two-generation
image at four read I/O operations per second. It rejected a valid header
and could not load the remaining generation. Throttling alone could
trigger the failure. A separate replay with an injected index read error
also produced the empty mount. An instrumented baseline logged two
expirations of the polling loop before the mount failed. This established a reproducible failure
path. The original intermittent incident had too little ATA tracing to
confirm that it followed the same path.

The old driver expired waits after a fixed number of port reads. That
loop could expire during ordinary QEMU block latency. It could also
return while a command was still in progress. The new driver polls
alternate status against a PIT deadline and resets the secondary
channel before returning a failed read. The volume layer retains the
original error and exposes another validated generation read-only.

The `read-recovery-test` suite checks the newest text on a healthy
throttled disk. It injects asynchronous read errors independently into the
newest header, index, and file data. Each faulted guest must expose the
older text, reject deletion, and allow copying to temporary storage.
The host compares the entire disk after every boot. All 51 QEMU boots
and the native suite passed. The forced rebuild matched the boot image
and all four ELF binaries byte for byte. The tests used disposable
virtual disks and QEMU's IDE controller.

## Remaining decisions

The project owner will specify the language and execution model before
compiler development proceeds. Network protocols and Browser behavior
remain a separate milestone. The internal component ABI and volume format
remain provisional.
