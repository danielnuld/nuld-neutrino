# NULD Neutrino

> **Support the project.** This fork and NULD are free and made in spare time. If you enjoy them, please consider a
> donation through [GitHub Sponsors](https://github.com/sponsors/danielnuld) or
> [Ko-fi](https://ko-fi.com/danielnuld): it helps keep the project going. Thank you!

The fork of [Neutrino](https://github.com/rickgaiser/neutrino) that [NULD](https://github.com/danielnuld/nuld), a game
launcher for the PlayStation 2, starts its games with. Neutrino runs PS2 games from USB, MX4SIO, the internal HDD, the
network and more. This fork adds what happens **while you play**: a menu over the game, and RetroAchievements checked
and saved by the console itself, without a PC.

**You don't need to download anything here to use NULD:** its
[releases](https://github.com/danielnuld/nuld/releases/latest) already include this build.

## What it adds

### In-game menu
- A button combination pauses the game and opens a menu: **restart, power off or cancel**. Restart goes back to the
  launcher. In Spanish, English and Portuguese.
- It is drawn over the game. Where that is not possible, it is painted as full-width bands of color instead.
- It also works in games whose controller library Neutrino does not recognize: it finds the controller in memory.
- Direct combinations to go back to the launcher or to power off, without the menu.

### RetroAchievements on the console
- The game's achievements are checked on the PS2 every frame, with a notice when one is earned.
- Each unlock is saved at once on the drive the game runs from, so it survives a power off. NULD sends them to your
  account the next time it starts with the network cable in.
- Softcore only. The part that signs in, downloads the sets and sends the unlocks is in
  [nuld-retroachievements](https://github.com/danielnuld/nuld-retroachievements).

### Games and storage
- Compressed **ZSO** images are read by the console itself.
- A game served over UDPFS finds its server again after the link is lost.
- Fixes for virtual memory cards on MX4SIO, and for the memory left to games that load large sound data.

## Options it adds

The rest are Neutrino's own. A `<mask>` is the sum of the pad's button bits: `0x0F09` is L1+L2+R1+R2+START+SELECT.

| Option | What it does |
|---|---|
| `-igrmenu=<mask>` | buttons that open the in-game menu |
| `-igr=<mask>` | buttons that go back to `-igrexit` |
| `-igroff=<mask>` | buttons that power the console off |
| `-igrexit=<elf>` | program to run on return, on a memory card (`rom0:OSDSYS` restarts the console) |
| `-igrlang=<es\|en\|pt>` | language of the menu |
| `-rac=<file>` | the game's achievements, compiled by NULD |
| `-racp=<file>` | file the unlocks are saved to, on the game's own drive |
| `-ra=<file>` | achievements through a client on a PC; NULD no longer uses it since v1.6 |

```
neutrino.elf -dvd=mx4sio:DVD/game.iso -igrmenu=0x0F09 -igrexit=mc0:/BOOT/NULD.ELF -igrlang=en
```

## Known issues

- Restart from the menu can fail in some games (seen in Tekken 5): the console powers off instead.
- Games on a network server have no achievements in NULD yet.

Please report problems with NULD or this fork in [NULD's issues](https://github.com/danielnuld/nuld/issues), not in
Neutrino's.

## Neutrino's documentation

Drivers, supported devices, video modes, compatibility modes, HDD emulation, and the SMB, NFS and UDPFS servers work as
in Neutrino. This fork is based on v1.9.0-beta6 and a few later changes, documented in
[its README](https://github.com/rickgaiser/neutrino/blob/5c1a8d16f8d67b6da15b4f48bab0cf6923bf51b6/README.md).

## Building

As Neutrino, with [ps2max](https://github.com/ps2max32/ps2max); see
[Building](https://github.com/rickgaiser/neutrino/blob/5c1a8d16f8d67b6da15b4f48bab0cf6923bf51b6/README.md#building).
NULD's [`tools/build_neutrino.sh`](https://github.com/danielnuld/nuld/blob/master/tools/build_neutrino.sh) does every
step in the ps2max container, and is how the build in NULD's releases is made.

`tools/menu/test.sh` and `tools/rac/test.sh` test the menu and the achievements on a PC.

## Credits and license

Neutrino is made by [Rick Gaiser](https://github.com/rickgaiser) and its contributors. Thank you: none of this would
exist without it. The achievements follow [rcheevos](https://github.com/RetroAchievements/rcheevos)' format.

[AFL-3.0](LICENSE), as Neutrino.
