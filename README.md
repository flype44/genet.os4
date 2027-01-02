# genet.device for AmigaOS 4

SANA-II driver for the Ethernet port of the Raspberry Pi 4 and 400 (Broadcom GENET v5), for AmigaOS 4.1 Classic under Emu68.

**State: 0.1, runs on a Raspberry Pi 400** (2027-01-02, Roadshow): 1000 Mbit/s, DHCP, files of 2 MB both ways at about
3 MB/s, compared. Not tried: a Pi 4, long runs, other speeds of the link on a board.

- Polled, 250 times a second: no interrupt of the Pi reaches AmigaOS 4 under Emu68 today.
- The controller takes every frame, the driver sorts them. Any multicast address works.
- 10, 100 and 1000 Mbit/s, as negotiated by the PHY.

## Files

| | |
|---|---|
| `src/genet.c` | the controller, without anything of the operating system |
| `src/os4/` | the device for AmigaOS 4 |
| `os3/genetconfig.c` | `GenetConfig`, a command for AmigaOS 3: writes the settings, stops the controller |
| `tests/` | `genet.c` runs `src/genet.c` on the PC against a model of the controller |

## Build

```sh
make docker   # build/genet.device, with the image amigadev/crosstools:ppc-amigaos
make test     # on the PC
```

`GenetConfig` is built with m68k-amigaos-gcc and the headers of Emu68's `devicetree.resource`.

## Use

`genet.device` and `genet.config` go to `DEVS:Networks/`. The settings are read from the device tree under AmigaOS 3:

```
GenetConfig TO <OS4 volume>:Devs/Networks/genet.config
```

```
BASE FD580000
PHY 1
MAC xx:xx:xx:xx:xx:xx
```

`BASE` is hexadecimal, `PHY` decimal. Without `MAC` the driver takes the address left in the controller.

Before the switch to AmigaOS 4, the network of AmigaOS 3 must be down, or the controller goes on writing frames into
memory that AmigaOS 4 uses: stop the TCP/IP stack, then `GenetConfig STOP`.

An interface for Roadshow, in `DEVS:NetInterfaces/`:

```
device=genet.device
unit=0
configure=dhcp
```

## Licence

[MPL-2.0](LICENSE). `src/os4/` derives from `virtionet.device` of AmigaPorts (MPL-2.0). The order of the register accesses
was learned from the GENET drivers of AmiNetXDuo and NetBSD; the register names come from NetBSD.
