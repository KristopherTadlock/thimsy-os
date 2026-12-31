# Game ports (PortMaster): where the files are

For the people who use Thimsy on Linux.

**Where.** Ports are in `ROMs/ports` on your card: for each one a file `Name.sh` and a folder. You can add, change and
delete them with the card in a computer or over File Transfer. Without a card with games they are on the device.
A card of another system that has its ports in `ports`, not in `ROMs/ports`, keeps using that folder: put new ones there
too. Once `ROMs/ports` has a `.sh` file, Thimsy uses that one and no longer lists the others.

**A port that needs the game's own files.** Put them in the folder of that port, for example `ROMs/ports/<port>`, as
the port's own text says.

**Deleting a port.** Quit it first (also one kept in the background). Delete its folder and its `.sh` file, or use
PortMaster. The space is free at once. What it saved elsewhere is in `ROMs/ports/.home`.

**Saves.** Most ports save in their own folder; the others in `ROMs/ports/.home`. Both go with the card to another
Thimsy device. Switch off or go to the home after playing, before you take the card out.

**Two cards.** Thimsy shows the ports of one card at a time: the one that has ports, and if both have, the card for
the emulators' files or else the one Thimsy starts from.

**What a card's format cannot do.** The usual formats, exFAT and FAT32:

- hold no links. A few ports make one in their own folder and may not work;
- do not take the characters `: * ? " < > |` in a name;
- treat `Save` and `save` as the same name;
- FAT32 also cannot hold a file of 4 GB or more.

**After an update from an older version.** Thimsy kept the ports in one large file before, `Thimsy/PortMaster.img`.
After the update the ports and saves are moved out of it by themselves, and then the file is deleted. That needs as
much free space on the card as your ports take; the file itself is only gone at the end. If the space is too small,
Thimsy says so, moves nothing and keeps the file, and the ports in it are not in the list: make room and restart. If a file could not be moved,
the rest of its port was, `ROMs/ports/.thimsy-move/image/not-moved.txt` says which, and the large file stays too.
Files in `ROMs/ports/from-PortMaster.img`, `ROMs/ports/from-the-device` and `ROMs/ports/.home/older-saves` are other
versions of something that was on the card already: for example a save you made while the card was out.
