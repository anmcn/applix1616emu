# HOWTO: the disk library

The other HOWTOs and `make test` use the Applix 1616 disk images preserved by
the Microbee Software Preservation Project (MSPP). They are not in this
repository: download them from the MSPP, then unpack them into a library with
`tools/disklib.py import`.

## Download

The MSPP keeps the Applix 1616 documentation, EPROM images and software at
[microbee-mspp.org,
Vintage/Applix_1616](https://www.microbee-mspp.org/repository/?repo=retro&path=Vintage%2FApplix_1616).
The link opens the RETRO repository of the MSPP's repository browser. Before it
shows any folder, the browser asks you to accept the repository's terms: tick
the box and press Submit, once per browser session. In summary, the files are
supplied as they are, with no warranty, you use them at your own risk, and the
MSPP and others are not liable for any loss from using them.

Click a folder to open it; each file has its own Download button. The search box
finds files by part of their name (`applix_a0082`, say), which is quicker than
browsing for a few disks.

Download the three collections of disk images and keep their folder names.
Put them under a directory called `microbee-mspp`, in a `software` directory
beside the repository (or inside it):

```
software/microbee-mspp/
  Collection_A/   applix_a0001.zip ... applix_a0108.zip (32 zips)
                  applix_disk_collection_a.txt, applix_disk_dir_collection_a.txt
  Collection_B/   applix_001.zip ... applix_196.zip (114 zips)
                  applix_disk_collection_b.txt, applix_disk_dir_collection_b.txt
  Shareware/      applix_shareware_01.zip ... applix_shareware_31.zip (30 zips)
                  applix_shareware_disks.txt, applix_shareware_disks_dir.txt
```

Each zip holds one disk as a raw 800 KB image (`.raw`) with an `md5` file,
which `import` checks. Get the `.txt` files too. The first one in each folder
lists the disk titles, which `import` needs for the IDs and file names the
HOWTOs use: without it, a082 becomes `a82-mgr-boot.raw` instead of
`a082-mgr-boot-disk-1.raw`. The second lists every disk's files.

Downloads have per-minute and per-hour limits: after about ten files the browser
asks you to wait a while before the next. Browsing and searching still work
during the wait. The whole set (182 files) takes many rounds. `import` can be
run after each round, since it adds only the new images. To start with fewer,
get the title files and the zips for what you want to run:

| For | Zips |
|---|---|
| `docs/howto/mgr.md` | Collection_A: a0081, a0082 |
| `docs/howto/sseg.md` | Collection_A: a0001; Collection_B: 057 |
| `docs/howto/minix.md` | Collection_B: 067, 069 (066 has the documentation, 068 more source) |
| `docs/howto/system-disk.md` | Collection_A: a0001, a0077, a0083, a0095; Collection_B: 006, 057, 077; Shareware: 09, 20, 23, 24, 31 |
| `make test` | Collection_A: a0001, a0013, a0026, a0070, a0086; Collection_B: 067, 069, 176 |

The zip names add the collection's prefix to these numbers, for example
`Collection_A/applix_a0082.zip`, `Collection_B/applix_057.zip` and
`Shareware/applix_shareware_09.zip`.

The repository's pages could not be read by script (they answer 403), so
the folder names above are the ones in a working copy, not checked against
the site.

## Unpack

From the repository root:

```sh
python3 tools/disklib.py import ../software/microbee-mspp --lib ../software/disks
```

This takes about a second and reports "176 images added, 176 in
../software/disks". The library holds one read-only image per disk, named by
ID and title (`a001-boot-disk-with-support.raw`), and a catalogue in
`INDEX.md` and `index.json`. IDs come from the folder names: `Collection_A`
gives `a001`, `Collection_B` gives `b001` and `Shareware` gives `sw01`.
Running `import` again keeps the images already there.

The HOWTOs read the library through `$APPLIX_DISKS`, or `software/disks` by
default:

```sh
export APPLIX_DISKS=../software/disks
python3 tools/disklib.py list               # the catalogue
python3 tools/disklib.py ls a082 /          # a disk's root directory
python3 tools/disklib.py work a082          # a writable copy to boot from
```

`make test` looks for `software/` in the repository, then beside it, or
uses `$APPLIX_SOFTWARE`. It reads some zips under `microbee-mspp` and some
images under `disks`, and skips the tests whose disks are missing.

## Checking

`python3 tools/disklib.py check IMAGE...` reads every file on the disks
named. Three files on sw04 and sw08 have block numbers past the end of the
disk; the catalogue marks those two disks. The damage was on the original
disks (`docs/emulator-design.md`, "Disk library").

`python3 tools/disklib.py fsck [-v] IMAGE...` checks the structure of a
1616/OS file system without changing it, and works on a drive's partition as
`drive.img@0`. It checks the root block, every directory entry, every file's
block map and blocks, and the bitmap against what the files own. It exits 1
for an error: a block outside the disk, a block claimed by two files
(cross-linked), a block a file owns that the bitmap calls free, or a
directory or block map that does not fit the disk. A block marked used that
no file owns is only a warning (a001 has one). A small file whose first blocks
are listed in its directory entry still has a block map block, which the OS
allocates and `fscheck` counts as the file's; `fsck` counts it too. The
1616/OS command `fscheck` does a similar job on the machine itself, much more
slowly (it searches every file for every block).

To repair the bitmap, stop the emulator, then:

```
python3 tools/disklib.py fsck --fix --backup hdd.img.bak hdd.img@0
```

`--fix` rewrites the bitmap as `fscheck` does when you answer yes: it marks
the blocks the files own and frees used blocks that nothing owns. It changes
no file or directory. It frees nothing while the check shows errors, because a
directory that does not parse hides its files, but it still marks owned blocks
that the bitmap calls free. It needs `--backup FILE` (a copy of the whole
image, made first, never overwritten) or `--no-backup`, and an image file, not
a library ID. The OS keeps a copy of the bitmap in memory and writes it back,
so run it with the emulator stopped and start the emulator again afterwards.
Blocks shared by two files and other structure errors need a person; `fsck`
only reports them.
