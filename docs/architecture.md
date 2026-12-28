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
packages Editor, Files, Compiler and Browser as separate ELF64 files in the EFI
partition. The image builder lists both and any additional components
as Limine modules. The boot adapter copies their basenames,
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

The build links all four executables under `build/apps/` independently.
Each ELF includes its own entry stub and the small terminal and prompt
routines in `apps/ui.c`. Application compilation uses the public include
directory and freestanding compiler headers. The programs use the same
loader, user page protections and interrupt gate as other ELF components.
No application code is linked into the kernel. The C implementation of
these system components does not define the future application language.

The shell accepts a program and at most one argument. It resolves bare
`editor`, `files`, `compiler` and `browser` names to their system paths. The file tree classifies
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
MOVE and SAVE validate the outer record and nested byte range before any
mutation. The full path and value are staged separately. SAVE uses one
filesystem transaction, so an unsuccessful write does not first truncate
the document. Storage error and recovery limits apply as described below.

Files keeps an absolute browsing path in user memory. Its navigation
does not change the shell's working directory. Opening a selection copies
the target path to kernel storage and requests LAUNCH. The process exits,
releasing descriptors and pages, before the shell resolves the target in
an iterative loop. There is no suspended Files instance. Exiting Editor
returns to the command prompt.

The user-side terminal code queries ROWS and allocates the cell cache
from the private user heap. It skips unchanged glyphs. Editor, Compiler
and Files reserve one row each for the title and status, leaving 43 body
rows at the default resolution.

Editor and Compiler link the same document engine into their respective
executables. Each process has a private text buffer, byte cursor, preferred
column and scroll offsets. It stages a newly opened document before
replacing the current one. Normal close and replacement ask before
discarding edits. Forced interruption bypasses these prompts. Compiler
also reports the current line and column. No parser, language rules,
source extensions, compiler backend or generated artifacts are involved.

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
bounded, polled 28-bit PIO transfers and FLUSH CACHE with keyboard interrupts
enabled. The block interface exposes capacity in 512-byte sectors, single
sector reads and writes, and a flush operation. The guest never formats
a disk. The serial selects the intended device and is not authentication.

## Terminal and files

The console owns a heap-allocated grid with 80 columns. Each cell stores
a 32-bit character and an inverse attribute. The cell side in pixels is the
smaller of floor(width / 80) and floor(height / 25). The grid uses as many
complete rows as fit, centered over any remaining pixels. Both axes use
the same nearest-neighbor sampling of the 8×8 ASCII bitmap. At 1280×720
each bitmap pixel is a 2×2 square, giving 16×16 cells and 45 rows.
The cursor inverts the last source row. The renderer respects the stride
returned at boot and skips unchanged cells during edits and scrolling.

### Display mode changes

Limine requests 1280×720 at 32 bits per pixel. QEMU uses standard VGA.
The x86-64 driver checks PCI bus 0 for the QEMU VGA identity, matches the
framebuffer address against BAR0 and verifies the Bochs display interface
and pixel depth. Only a matching adapter permits mapping the full video
memory aperture. Otherwise the kernel maps only the supplied framebuffer
and retains its boot mode. Video memory stays supervisor-only and NX.

The shell parses `res WIDTHxHEIGHT` or its `resolution` alias. Width must be
a multiple of eight. The minimum is 640×400. The driver checks the mode
against adapter limits and available video memory. The console allocates a
replacement grid before switching. The driver programs the linear display,
checks the reported geometry and stride, and attempts to restore the prior
mode on a mismatch. An unsuccessful restoration is fatal. A successful
change swaps the grids, releases the old allocation and clears the display.
Only the shell can switch modes. Applications query geometry on launch and
never access display registers or framebuffer memory. No user file or
firmware variable records the session setting.

## Mounts and handles

The namespace has a fixed root and three mount roots. The RAM tree owns
nodes for all mounts. Policy is resolved through the top-level ancestor,
so a moved subtree and its open handles follow its new mount. The shell
borrows directory pointers. The current directory and its ancestors cannot
be removed. Root entries cannot be replaced or moved.

| Mount | Policy | Commit behavior |
| --- | --- | --- |
| `/system` | Read-only application modules | None |
| `/user` | Writable after a successful volume load | Synchronous snapshot |
| `/tmp` | Writable | RAM only |

A move between the two writable mounts relinks the subtree and commits
the changed user tree once. A failed commit restores the previous parent
and name. Moves between two distinct disk-backed mounts are unsupported.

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
component. Each writable text file owns a 4 KiB buffer, including the trailing NUL.
Shell lines allow 4095 bytes including command syntax. Node pointers and handle structures remain private to the kernel.

## User volume v1

The interactive raw image is separate from the EFI disk. It has two
equal slots of 4 MiB each. The first sector of each slot is a little-endian
header. A newly created image has one empty generation numbered 1.

| Offset | Field |
| --- | --- |
| 0 | Eight bytes `SNIAFS01` |
| 8 | 64-bit generation, zero invalid |
| 16 | 32-bit payload size in bytes |
| 20 | CRC-32 of the payload, excluding padding |
| 24 | CRC-32 of the first 24 header bytes |
| 28 | Reserved through byte 511 |

The payload is a preorder traversal excluding the mount root. Each record
begins with a 32-bit depth and two 16-bit lengths for name and text. Name
bytes have no terminator. Zero text length denotes a directory. Otherwise
the length includes the trailing NUL. The loader checks bounds, hierarchy,
duplicate names and checksums before exposing the tree. It tries the older
generation if the newest fails validation. Device read failures and
allocation failures leave the mount read-only.

A mutation writes a complete snapshot to the inactive slot, flushes the
data, writes the new header and flushes again. Failure rolls back the
in-memory mutation. A device error also disables further writes to that
mount. A failed final flush leaves the on-disk outcome uncertain. A valid
header may already have reached storage. Recovery assumes reliable device
flushes and detects corruption using CRC-32. This is not a backup system.

The payload budget is 4 MiB minus one sector, including record overhead.
The live tree plus a temporary serialized copy must fit in memory. Each
commit scales with the entire tree. There is no incremental block allocation,
background writeback, or support for simultaneous writers.
