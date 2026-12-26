# RDXFS: how files are kept on the RDX disk

Written before the code (step 2.1 of [PLAN.md](../PLAN.md)); the code is
[src/rdxfs.rs](../src/rdxfs.rs), and `tools/fstest` tries it on the PC.

## What it has to do

- After power is lost at **any** moment the disk is sound, and every file is
  as it was at the last save or at the one before: never half of each.
- Damage is noticed (every block has a checksum), not passed on as data.
- Only what is used is in memory. Files and disks can be larger than memory.
- Saving one small file writes a few blocks, whatever else is on the disk.

## Layout

The disk is divided into blocks of 4096 bytes, numbered from 0. All numbers
are little endian.

| Block | What |
|---|---|
| 0 | Sector 0: the signature `RDXDISK2`; from byte 64 the note for the boot code (`display=1920x1080`). The rest is not used (after a move from the old format it still holds the old headers). |
| 1, 2 | The super block, twice |
| 3 ... | The log, `log_len` blocks (1/16 of the disk, from 64 to 4096) |
| then | The bitmap of group 0, and the root of the tree |
| rest | Tree nodes and file contents, anywhere |

Blocks are counted in **groups** of 32448. The first block of each group
(in group 0: the one after the log) is its bitmap: one bit for each block,
1 = in use. A disk grows by adding groups; only the log moves, to a longer
place, when there is much more room than before.

### Every block of the filesystem's own

| Byte | |
|---|---|
| 0 | u32 kind: `RXSB` super, `RXND` tree node, `RXBM` bitmap, `RXLG` log |
| 4 | u32 CRC-32C of the block, with this field 0 |
| 8 | u64 its own block number (a block written to the wrong place is noticed) |
| 16 | u64 number of the save that wrote it |
| 24 | what the kind needs, up to byte 40 |

### The super block

From byte 40, u64 each: version (1), number of blocks, `log_len`, bitmap of
group 0, root, free blocks, next file number, number of files, bytes in
files, 1 if it was closed properly, first block of the log,
a number made up when it was made (to know the disk again).

### The tree

One B+ tree holds everything that is not file contents. The root never moves.
A node has its level at byte 24 (u16; 0 = leaf), the number of items at 26
(u16) and where their values begin at 28 (u16). From byte 40 there is a list,
sorted by key, of (u64 file, u64 what, u16 where, u16 length); the values fill
the block from its end. In a node above the leaves the value is the number of
the block below, which has the keys from this one up to the next.

The top byte of *what* is the kind of item, the rest its place:

| Kind | Place | Value |
|---|---|---|
| 1 inode | 0 | type (1 file, 2 directory, 3 symbolic link), permissions, owner, group, links, size, changed, made |
| 2 name | hash of the name | one or more of: file number, type, length, name |
| 3 extent | first page | first block, count (up to 192), then the CRC-32C of each block |
| 4 small | 0 | the contents themselves, for files up to 400 bytes; for a link the path it stands for |
| 5 leftover | file number (under file 0) | nothing: the file has no name any more, its blocks are to be freed |

Permissions are nine bits as in Unix (owner, group, others: read, write, run);
owner and group are numbers of accounts, 0 being the system.

File 1 is the root directory. File numbers are not used twice. A page with no
extent reads as zeros.

## Saving

Changes are made in memory first. Once a second at most (or when a program
calls `sync`, or much has piled up) they are saved together:

1. File contents go to blocks that are **free**. What was there before stays
   where it is until the save is complete.
2. Flush. Then all changed blocks of the filesystem's own go to the log, with
   a list of where they belong. Flush. *From here on the save counts.*
3. They are written to where they belong. Flush. The old blocks are free now.

At the next start the log is looked at: if all that its list names is there
with good checksums, step 3 is done again (which does no harm if it had been
done); if not, the save never happened, and nothing of what it wrote is in use.

A drive may do writes between two flushes in any order, or lose some or parts
of them. `tools/fstest` does just that.

A file written whole (`file_write`) gets a new file number, and its name is
changed over in the same save: after a power cut it is the old or the new one.

Deleting only takes away the name and notes a leftover; the blocks are freed
bit by bit in the background, so that deleting a big folder takes no time.

One limit: a single save cannot change more of the tree than fits into the log.
If so much has changed that it does not (hundreds of megabytes in thousands of
pieces), it is saved in several steps, and a power cut between them can find a
file that was being written with its new size and part of its new contents.

## In memory

One thread owns the disk (for a USB drive the USB driver's). Everyone else
works on blocks in memory under a lock, which is never held during a transfer.
A system call that needs a block which is not there asks for it, sleeps, and
is run again once it has come; what it had changed by then is undone first.

## Checking

`fsck` reads the whole tree and compares: blocks in use against the bitmaps,
names against files, sizes and counts. After an unclean stop this is done at
the next start. Repairs keep every item that can be read: the tree and the
bitmaps are built anew beside the old ones and take effect in one save; files that have lost their
name go to `/lost+found`.

## Moving over from the old format (`RDXDISK1`)

The old format has two copies of everything, in the two halves of the disk.

1. If the newer copy is in the first half, it is saved to the second half too
   (in the old way), and read back.
2. RDXFS is made in the **first half only**, and the files are copied into it.
3. All of it is read back from the disk and compared with the old copy.
4. Only then the signature is changed: one sector, one write. Until that
   moment the disk is one in the old format, with its files.
5. RDXFS is grown over the second half.

If anything goes wrong before step 4, the disk stays as it was. `run.cmd`
also keeps a copy of the disk file from before (`build\disk-before-rdxfs.img`).
