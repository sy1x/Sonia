# Architecture

## Boot and memory

The host image builder emits a 33 MiB MBR disk with one FAT16 EFI system
partition. The firmware fallback path is `EFI/BOOT/BOOTX64.EFI`. The boot
volume is separate from the running kernel's file tree.

Clang targets `x86_64-unknown-none-elf` with the kernel code model, no red
zone and general registers only. LLD separates boot requests, executable
code, constants and writable data into page-aligned load segments.
`kernel/arch/x86_64/entry.S` selects a 64 KiB bootstrap stack.
`kernel/boot/limine.c` owns the Limine base revision 3 interface and passes
a display descriptor to the common entry after registering usable memory.

### Physical pages and address translation

Each usable extent stores its allocation bitmap in reserved pages at its
front. The allocator returns zeroed 4 KiB pages through a higher-half
direct mapping. Callers release whole pages. The allocator rejects invalid
releases and returns null on exhaustion. Bootloader-reclaimable frames,
including the previous paging structures, remain reserved.

Sonia uses the loader's translations only to bootstrap the allocator,
read boot responses and construct a new four-level tree. The loader supplies
the kernel's physical and virtual bases and direct-map offset. The linker
defines segment and stack boundaries. Before loading CR3, the boot adapter
copies the display descriptor and maps all usable extents at the same
offset, preserving allocator pointers. No boot response is dereferenced
after the switch.

The kernel root uses supervisor-only 4 KiB mappings. It requires
NX support, sets EFER.NXE and CR0.WP, clears CR4.PGE to discard inherited
global translations, and installs its own PML4. Five-level paging is
unsupported. Its lower half remains unmapped while the shell runs.

| Region | Access | Backing |
| --- | --- | --- |
| Boot requests and constants | Read | Kernel image |
| Application modules | Read | Loader-provided module frames |
| Instructions | Read, execute | Kernel image |
| Data, BSS and stacks | Read, write | Kernel image |
| Direct map | Read, write | Usable RAM only, including page tables |
| Display | Read, write | Framebuffer pages with PCD and PWT set |
| Heap | Read, write | Pages committed on demand by the allocator |

The kernel image has no writable direct-map alias. The direct map still
allows trusted kernel code to access allocator frames and page tables.
These protections catch accidental accesses within a single address space.
They provide no isolation between kernel components.

### Guards and exception delivery

Three downward-growing stacks have a 4 KiB unmapped page below each.
The ordinary stack is 64 KiB. Double faults use IST1 and page faults
use IST2, each with 16 KiB. The page-fault handler can therefore report
a failing push on an exhausted ordinary stack. The build rejects variable
length arrays and warns at 2 KiB static frames with warnings treated as
errors. A guard detects an access to its page. It cannot catch an arbitrary
jump over the page.

### Kernel heap

The PML4 slot beginning at `0xfffffe0000000000` reserves 512 GiB of virtual
space. Its first and last pages stay absent. Only the active heap prefix
is mapped. No physical memory is allocated for the unused address range.

`vm_commit` accepts aligned, empty ranges inside the arena. It allocates
zeroed frames and intermediate tables, rolling back newly created mappings
on collision or exhaustion. `vm_release` removes a fully committed range,
invalidates local translations before reusing frames and prunes empty
tables. Both functions are confined to the heap slot.

`kmalloc` returns 16-byte aligned storage or null for zero, oversized or
unsatisfied requests. Contents of reused blocks are unspecified. A linear
first-fit search splits sufficiently large holes. `kfree` accepts null,
checks membership, coalesces adjacent holes and returns unused whole pages
at the tail. Interior holes remain available for reuse. Page guards do not
separate individual objects. A stale pointer into a still-mapped page may
remain accessible. The heap and frame allocator are single-CPU, foreground
facilities. Hardware interrupt handlers must not allocate.

## Foreground execution

The shell resolves `op path` in its current directory. The default image
packages Editor, Files, Compiler, Browser and Options as separate ELF64 files in the EFI
partition. The image builder lists these and any additional components
as Limine modules and marks the bundled tools in their module strings. The boot
adapter copies their basenames and tool flags,
maps their original frames read-only and non-executable, and publishes
borrowed byte ranges under `/system`. Module bytes remain resident for the
boot session. No module is executed during boot. The persistent filesystem
still stores text only.

The process loader borrows a file view for the duration of loading and
validates the ELF header, program table and segment ranges before copying
any code. Each loadable segment uses private zeroed pages. The loader
copies file bytes through the supervisor direct map and installs the final
user permissions immediately. It rejects writable executable segments,
shared boundary pages, reserved addresses and entry points outside
file-backed executable instructions. The [ABI](abi.md) defines the subset.

Every launch creates a fresh PML4 with a private lower half and supervisor
entries copied from the kernel root. The CPU switches CR3 before populating
the lower mappings. Address zero stays absent. A writable non-executable
64 KiB stack has guards on both sides. The heap grows separately from the
ELF image and stack. Shrinking it invalidates translations and reclaims
empty page tables.

The foreground caller saves its nonvolatile registers and flags on the
ordinary kernel stack. TSS.RSP0 marks the lower edge of this saved frame.
IRETQ enters 64-bit ring 3 with clean general registers, user segments
and interrupts enabled. I/O privilege remains zero. CR0.TS prevents normal
floating-point or SIMD use. The kernel has no per-process FPU state.
Only the interrupt gate at vector 128 has DPL 3. SYSCALL and SYSENTER
entry are disabled. A return to ring 3 checks the saved stack pointer.

System calls execute on the kernel stack with hardware interrupts enabled.
The dispatcher checks overflow and all four levels of every user buffer
mapping, including write access for read destinations. It stages bytes
in a kernel buffer before invoking the filesystem. One foreground owner
and no concurrent mapping changes are required for these checks.
Descriptors are per-launch integers. The process starts in the shell's
working directory and shares its file permissions.

Normal exit, user exceptions and Ctrl+C unwind to the suspended caller.
Ctrl+C during a call defers cancellation until the call returns, waking a
blocked keyboard reader when needed. Changes already committed remain.
Cleanup closes open descriptors, propagates any upper-half entries added
or pruned by the kernel heap, switches to the kernel root and frees the
private mappings and page tables. Partial loads follow the same memory
cleanup path. No scheduler, timer preemption or nested execution is present.

## Application boundary

The build links all five executables under `build/apps/` independently.
Each ELF includes its own entry stub and the small terminal and prompt
routines in `apps/ui.c`. Application compilation uses the public include
directory and freestanding compiler headers. The programs use the same
loader, user page protections and interrupt gate as other ELF components.
No application code is linked into the kernel. The C implementation of
these system components does not define the future application language.

The shell accepts a program and at most one argument. It resolves bare
`editor`, `files`, `compiler`, `browser` and `options` names to their system paths. The file tree classifies
direct children of `/system` published from boot modules as executable
candidates. The loader still validates their contents. Directories select
Files, while ordinary documents select Editor. In each case the supplied
path becomes the argument. Associations use node type and location,
independent of file extensions.

The [ABI](abi.md) lets the running program copy its argument, resolve paths,
enumerate children and request filesystem changes. Directory entries expose
names and kinds without leaking kernel pointers. LIST starts at the first
child on each indexed lookup. The interface suits small directories, but
walking a large directory by successive indexes has quadratic total cost.
COPY, MOVE and SAVE validate the outer record and nested byte range before any
mutation. The full path and value are staged separately. SAVE uses one
filesystem transaction, so an unsuccessful write does not first truncate
the document. Storage error and recovery limits apply as described below.

Files keeps an absolute browsing path in user memory. Its navigation
does not change the shell's working directory. Opening a selection copies
the target path to kernel storage and requests LAUNCH. The process exits,
releasing descriptors and pages, before the shell resolves the target in
an iterative loop. There is no suspended Files instance. Exiting Editor
returns to the command prompt.

The user-side terminal code queries COLUMNS and ROWS and allocates the cell cache
from the private user heap. It skips unchanged glyphs. Editor, Compiler
and Files reserve one row each for the title and status, leaving 43 body
rows at the default resolution.

Editor and Compiler link the same document engine into their respective
executables. Each document has a private text buffer, byte cursor, preferred
column and scroll offsets. Compiler uses a document per tab and a draft
document for the shortcut maker. It parses navigation buttons in the live
preview and dispatches console commands against the current project.
Normal close and replacement ask before discarding edits.

Both editors read chunks of up to 4096 bytes into a staging buffer and
validate the complete ASCII document before replacing the active buffer.
A single SAVE submits the complete text. Compiler saves multi-tab projects
and shortcuts as length-prefixed text records under a versioned header.
Projects consisting of a single Main tab can use plain text. The user heap
holds the cell cache followed by each document's history. Each record stores
the edit position, prior cursor, character and signed repetition count.
Tab padding is one edit. Undo applies the inverse operation and restores
the prior cursor. Redo reapplies the edit. Saving marks a history position.
Editing after undo discards the redo branch and invalidates the saved
position if that branch contained it. History ends with the document.
Literal search uses a prefix table and a linear scan. It retains the first
match for wraparound and highlights the selected occurrence until the
next key.

Browser clears the terminal, reads keys and exits on Escape. The ordinary
terminal cursor remains visible. The virtual machine has networking
disabled. No network interfaces or simulated pages are present.

## CPU and devices

The bootstrap CPU installs a GDT, a TSS with exception stacks
and gates for exceptions 0 through 31. Assembly normalizes error codes.
Exceptions log vector, error code, RIP and, for page faults, CR2 to
COM1 at 115200 8N1. Ordinary user faults stop the application. Kernel
faults, NMIs, double faults and machine checks halt the CPU. Early faults before table installation
cannot use this path.

The dual PIC exposes only keyboard IRQ1. The driver enables i8042
translation and decodes US set 1 keys. The assembly interrupt stub saves
caller-saved registers and aligns the stack for C. IRQ1 drains the controller,
tracks modifiers and places decoded presses into a ring with 127 usable
entries before acknowledging the PIC. The foreground reader masks interrupts
only for queue access and uses STI/HLT to wait without a lost wakeup.
On overflow it discards the queue and reports an error. The shell cancels
the partial command and discards input through Enter or Escape.

The secondary IDE master is the only storage target. The x86-64 ATA driver
checks IDENTIFY for LBA support and the QEMU serial `SONIA-USER`. It performs
polled 28-bit PIO transfers and FLUSH CACHE with keyboard interrupts
enabled. The driver measures a five-second deadline per wait with PIT
channel 2 and polls the ATA alternate status register. The PIT runs
with the speaker disconnected. Transfer speed and host scheduling can
change how many polls fit inside a deadline.

A failed read triggers a software reset on the secondary ATA channel.
The reset aborts an outstanding command before the next read. The
driver keeps ATA interrupts masked and observes the reset assertion
and settling delays. It reports the original failure to the volume
layer, which can validate the other generation. The block interface exposes
capacity in 512-byte sectors, single-sector reads and writes, and a flush
operation. The guest never formats
a disk. The serial selects the intended device and is not authentication.

## Terminal and files

The console owns a heap-allocated grid. Each cell stores a 32-bit character
and an inverse attribute. Automatic sizing keeps 80 columns and sets the
cell side to the smaller of floor(width / 80) and floor(height / 25).
With an explicit `textsize`, all complete rows and columns fit into a
centered grid. The renderer limits the side to keep at least 40 columns
and 25 rows while retaining the requested size for future mode changes.
At 1280×720 the default is 16×16 cells and 45 rows. The renderer samples
an 8×8 ASCII bitmap and raises the lowercase x-height by one pixel per
16 pixels of cell size.
The cursor inverts the last source row. The renderer respects the stride
returned at boot and skips unchanged cells during edits and scrolling.

### Display mode changes

Limine requests 1280×720 at 32 bits per pixel. QEMU uses standard VGA.
The x86-64 driver checks PCI bus 0 for the QEMU VGA identity, matches the
framebuffer address against BAR0 and verifies the Bochs display interface
and pixel depth. Only a matching adapter permits mapping the full video
memory aperture. Otherwise the kernel maps only the supplied framebuffer
and retains its boot mode. Video memory stays supervisor-only and NX.

The shell parses `res WIDTHxHEIGHT`. Width must be
a multiple of eight. The minimum is 640×400. The driver checks the mode
against adapter limits and available video memory. The console allocates a
replacement grid before switching. The driver programs the linear display,
checks the reported geometry and stride, and attempts to restore the prior
mode on a mismatch. An unsuccessful restoration is fatal. A successful
change swaps the grids, releases the old allocation and clears the display.
The console retains the original firmware dimensions. After mounting
`/user`, the kernel tries the saved mode before starting the shell. Rejected
modes leave the boot display active and generate a serial diagnostic.
Applications query geometry on launch and never access display registers
or framebuffer memory. The shell and Options share the same functions for
applying a resolution or text size and committing the preference. Options
queries the geometry again after each change and resizes its cell cache. The explicit
`res save` and `textsize save` commands remain available for retries.
`res reset` switches back to the boot mode
before clearing the preference. If the commit fails, the live mode still
changes and the shell reports the error. Text size changes reuse the grid
allocation path without programming the adapter. The kernel applies a
saved text size after the resolution. Each save or reset preserves the
other saved setting.

## Mounts and handles

The namespace has a fixed root and three mount roots. The RAM tree owns
nodes for all mounts. Policy is resolved through the top-level ancestor,
so a moved subtree and its open handles follow its new mount. The shell
borrows directory pointers. The current directory and its ancestors cannot
be removed. Root entries cannot be replaced or moved.

| Mount | Policy | Commit behavior |
| --- | --- | --- |
| `/system` | Read-only application modules | None |
| `/user` | Writable after a successful volume load | Synchronous copy-on-write commit |
| `/tmp` | Writable | RAM only |

A move between the two writable mounts relinks the subtree and commits
the changed user tree once. A failed commit restores the previous parent,
name and sibling position. Moves between two distinct disk-backed mounts are unsupported.

### Copy and metadata

The shell's `cp` and Files' COPY call share `fs_copy`. The destination
must be a new path outside the source subtree. Mount roots and system
programs cannot be duplicated. Ordinary documents can still be copied
from a mount that became read-only after a device error.

The kernel constructs an independent tree under a temporary parent.
It walks source and copy together using parent links, so nesting does
not increase kernel stack use. Child insertion prepends a node. Reversing
each completed sibling list preserves the order seen by LIST. New nodes
start with zero open handles and have their own text buffers.

Only the complete copy is linked into the destination. Single foreground
execution prevents other filesystem operations from seeing the intermediate
state. The destination mount commits once. Failure frees the staged tree
or detaches and frees the linked copy, leaving the source and open handles
unchanged. The final flush caveat below still applies. Sufficient memory
must be available for the duplicate and the new volume index.

`fs_info` reads file length or counts the directory's immediate children.
STAT copies this information and the mount policy to a checked user
buffer. Volume usage comes from the allocation map rebuilt at mount and
changes only after a successful commit. No traversal of the full tree is
needed to report free space. A zero capacity indicates that disk accounting
does not apply.

### Open files

`fs_open` returns an opaque handle to an existing text file. Each handle
owns an independent byte offset and write permission. `fs_read` copies up
to the requested byte count, returns zero at EOF and adds no terminator.
`fs_seek` accepts positions from zero through the current length. A handle
past a newly shortened file must seek back before writing. `fs_write`
overwrites from the cursor, preserving the suffix and extending as necessary.
Only successful writes advance the cursor. `fs_close` releases the reference
and invalidates the handle. Open files can be renamed but cannot be deleted.

The shell reads via handles. Its `write` command uses whole-file creation
or replacement. Directories and file names are limited to 255 bytes per
component. Writable files own buffers sized to their text plus a trailing NUL.
The 16-bit volume length allows 65,534 bytes of text. Writes allocate
replacement storage and retain the old buffer until the commit succeeds.
Shell lines allow 4095 bytes including command syntax. Node pointers and handle structures remain private to the kernel.

## User volume v3

The user disk has two 512-byte headers at LBA zero and the midpoint.
All other sectors form a shared allocation pool. New images start with
one empty generation numbered 1. Fields are little-endian.

| Offset | Field |
| --- | --- |
| 0 | Eight bytes `SNIAFS03` |
| 8 | 64-bit generation, zero invalid |
| 16 | 32-bit index length in bytes |
| 20 | CRC-32 of the logical index, excluding padding and reference pages |
| 24 | CRC-32 of bytes 0–23 concatenated with bytes 40–511 |
| 28 | Optional `RES1` or `TX` followed by a 16-bit text size |
| 32 | Unsigned 16-bit width in pixels |
| 34 | Unsigned 16-bit height in pixels |
| 36 | CRC-32 of bytes 32–35 for `RES1` or 28–35 for `TX` |
| 40 | Up to 59 root references, unused bytes zero |

### Metadata pages

Each reference contains a 32-bit sector address and a 32-bit CRC-32 of
that entire sector. The header protects the root addresses and checksums
independently of the display preference. An empty tree has zero references.

The logical index is divided into 512-byte leaf pages starting at its end.
Leaf zero holds the last 512 bytes, or the entire index if shorter.
The highest-numbered leaf holds the initial bytes with trailing zero
padding. This numbering keeps complete pages in place when a new entry
is prepended to the root directory.

Up to 59 leaves fit directly in the header's reference array. For a larger
index, group child references in ascending page order into sectors of 64
references each, padding the final sector with zeros. Repeat until the
top level fits in the header. The index length determines every level's
size. Mount reads the levels from the roots down. It checks ownership,
checksums and padding before using each page. It then verifies the
logical index checksum and decodes the records.

Records can span leaves and follow preorder, excluding the mount root.
A record contains a 32-bit
depth, 16-bit name length, 16-bit text length and raw name bytes. A zero
text length denotes a directory. Otherwise the length counts a logical
terminator, so one denotes an empty file. The terminator is implicit.

Each file record ends with one pair of unsigned 32-bit values per 512
bytes of text, rounding up after excluding the terminator. Each pair
holds a data LBA and CRC-32 of its full sector including zero padding.
Empty files use no data sectors. Settings retain their own checksum and
can be discarded independently of the file tree.

### Allocation and commit

The generation budget is half the disk minus one header, or 8191 sectors
on the 8 MiB development disk. This guarantees room to replace a full
generation without writing into its live sectors. STAT counts both data
and metadata sectors, including reference pages. No persistent free
list needs a separate transaction.

1. Walk the tree to measure index and data allocation. Reject overflow,
   insufficient space or exhausted generation numbers before writing.
   Allocate a new bitmap and index while retaining the committed pair.
2. Match files to records by generation and index offset. A rename keeps
   these references. A copied node starts without references. A subtree
   that left the volume has a stale generation and receives fresh blocks
   on return. For a replacement, compare the previous and new file buffers
   sector by sector. Only unchanged ranges of equal length reuse an LBA.
3. Allocate changed sectors by scanning past both headers and every sector
   reachable from the active generation. The new bitmap records each
   retained or allocated sector once. Write changed file sectors and
   assemble the candidate index in memory.
4. Compare each leaf to its committed bytes at the same page number.
   Reuse its address and checksum only for an exact match in length
   and content. Allocate a new sector for each changed page. Apply the
   same comparison to parent reference pages from the bottom up. Verify
   each write by reading it back. Flush before publishing the root.
5. Write and verify the alternate header, then flush again. Only then
   publish the bitmap, index, generation and node offsets in memory.
   Unreferenced sectors become available to the next transaction.

Changing preferences alone writes only the header on v3. A change
inside a fixed-size record typically rewrites one leaf and its ancestors.
A record can cross page boundaries. Length changes or moves deep in the
packed stream may shift many earlier pages. Each commit still walks the
tree and builds the complete logical index in memory. Both versions of
the index, their reference arrays, allocation bitmaps and any staged
file buffers must fit in RAM. There is one synchronous writer.

### Recovery and compatibility

Mount validates the headers and tries the highest generation first.
It reconstructs the bitmap from reachable sectors. Reserved or out-of-range
LBAs, repeated claims, cycles, incorrect chain length, checksum failures,
invalid paths and malformed tree records invalidate the candidate. Partial
trees are released before trying the older generation. Serial diagnostics
record rejected headers and generations. A read error on a header,
metadata page or file sector triggers an attempt to use the other
generation. A successful recovery after an I/O error exposes the verified
tree read-only to prevent writes over potentially newer data. Insufficient
memory stops mounting. Without a usable tree, `/user` stays empty and read-only.

A failed commit rolls back the in-memory mutation. I/O failures disable
further persistent writes. If the header reached storage before an error
during verification or the final flush, the next boot may see that new
generation. Readback checks detect mismatched bytes, while durability still
depends on the device honoring flushes. Both generations can reference
the same unchanged data and metadata. Corruption in a shared sector can
invalidate both generations.

### Earlier images

The v1 reader recognizes `SNIAFS01`, the original CRC over header bytes
0–23 and the contiguous checksummed payload after that header. V1 record
text follows the name directly and includes its stored terminator.
The v2 reader recognizes `SNIAFS02`. Its header checksum covers bytes
0–23 followed by bytes 40–43. The latter field points to a linked index
with a 32-bit next address and 508 payload bytes per sector. The last
link must be zero. Its logical records and file references match v3.

Mount alone performs no conversion. The first successful persistent
change publishes a v3 header. Conversion protects all active v1 or v2
sectors until publication and can reuse unchanged v2 file data. Before
conversion, STAT reports usage under the original format. A packed v1
tree or the additional references for a large v2 tree may exceed the v3
budget. An oversized transaction leaves the old generation intact.
Older kernels cannot safely operate on upgraded images.
