# decreasemehere

Puts FLOPOS on a hard disk or a CF card, so it starts without the floppy. `DECREASEMEHERE.APP` on the floppy.

It speaks in a mix of Nollywood, viral skits and slang. The keys you can press are always at the
bottom of its window, and any other key backs out.

![decreasemehere offering Full Delulu and Promote me for a disk with FLOPOS on it](../images/decreasemehere.png)

![decreasemehere copying the floppy onto the disk, 64% done](../images/decreasemehere-copy.png)

## Options

| Way | What it does |
|---|---|
| Full Delulu (**f**) | Makes one FAT32 partition over the whole disk and copies the floppy in.<br>**Everything else on that disk is destroyed.** It asks first, twice if the disk holds anything.<br>A disk under 33 MB is too small. |
| Promote me (**p**) | Puts a new system from the floppy on a disk that has FLOPOS already, the old 32 MB kind too.<br>Your inventory, journal, settings, bookmarks and sites stay.<br>Cut short, the old FLOPOS still starts. |

Promote me is only offered for a disk that has FLOPOS on it already.\
Started from the hard disk, `decreasemehere` can promote that disk from the FLOPOS floppy in the
drive, but never wipe it.

## Usage examples

### Put FLOPOS on a disk

1. Type `decreasemehere`. It lists the disks it found.
2. Pick one with **Up** / **Down** and press **Enter**.
3. Press **f** for Full Delulu. It asks before it wipes the disk, twice if the disk holds anything.
4. When it is done, take the floppy out and restart. FLOPOS starts from the disk.

### Update FLOPOS on a disk

1. Start from the floppy with the new FLOPOS on it.
2. Type `decreasemehere`, pick the disk and press **Enter**.
3. Press **p** for Promote me.
4. When it is done, take the floppy out and restart.
