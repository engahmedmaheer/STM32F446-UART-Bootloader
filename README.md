# STM32F446 UART Bootloader

A bootloader for the NUCLEO-F446RE board. It receives commands from a computer over UART, writes new firmware to flash, and starts the application only if its CRC is correct.

> **Status:** builds with the STM32 HAL, and `host.py` passed update and interrupted-update tests against the bootloader code in a PC simulation. Not yet tested on a real board.

## How it starts

1. If button B1 is pressed at reset, the bootloader waits for commands.
2. Otherwise it checks the CRC of the whole application.
3. If the check passes, the application starts. If not, the bootloader waits for commands.

An update that stops halfway leaves the application without a valid record, so it does not start.

## Flash layout

| Address | Content |
|---|---|
| `0x08000000` | Bootloader (sectors 0 and 1, 32 KB) |
| `0x08008000` | Application |
| `0x0807FFF0` | Application record: magic, size, CRC |

The erase and write commands refuse to touch the bootloader sectors.

## Packet format

USART2, 115200 baud, 8N1. Values are little-endian.

| Byte | Meaning |
|---|---|
| 0 | Number of bytes that follow |
| 1 | Command code |
| 2 ... | Command data |
| last 4 | CRC of everything before it |

A valid packet gets `0xA5` and the reply length, then the reply. An invalid packet gets `0x7F`.

The CRC is the STM32 hardware CRC-32 (polynomial `0x04C11DB7`, initial value `0xFFFFFFFF`, no reflection, no final XOR). For packets, each byte is fed in as one 32-bit word.

## Commands

| Code | Command | Data |
|---|---|---|
| `0x51` | Bootloader version | |
| `0x52` | Supported commands | |
| `0x53` | Chip ID | |
| `0x54` | Read protection level | |
| `0x55` | Jump to address | address (4) |
| `0x56` | Erase sectors | first sector (1), count (1). First sector `0xFF` erases the whole application area |
| `0x57` | Write memory | address (4), length (1), bytes |
| `0x58` | Enable sector protection | sectors, one bit each (1), mode (1) |
| `0x59` | Read memory | address (4), length (1) |
| `0x5A` | Sector protection status | |
| `0x5B` | Read OTP block | block 0 to 15 (1) |
| `0x5C` | Remove write protection | |

`0x55` does not check the application CRC.

> **Warning:** `0x58` with mode 2 (read and write protection) can only be undone by erasing the whole flash. It also stops the application from starting if used on its sectors.

## Host tool

`host.py` sends the commands from a computer. It needs Python 3 and pyserial:

```
pip install pyserial
python host.py ports
python host.py -p COM5 version
python host.py -p COM5 flash app.bin
```

Hold B1 while pressing reset before using it. `python host.py -h` lists every command.

`flash` erases the old application, writes the new one, reads it back to check it, then writes the record. The `protect` command uses write protection only (mode 1).

## Updating the application

`host.py flash` does these steps:

1. Erase with `0x56` and first sector `0xFF`.
2. Pad the binary with `0xFF` to a multiple of 4 bytes, then write it from `0x08008000` with `0x57`.
3. Write the record at `0x0807FFF0`, as three 32-bit values: `0x41505031`, the padded size, and the CRC. For this CRC the binary is fed in as 32-bit little-endian words.

In the application's linker script, set flash to start at `0x08008000` with length `0x77FF0`.

## Test application

[`blink`](blink) is a small application that blinks LD2 every 200 ms, linked for `0x08008000`. It uses no HAL. A ready `blink.bin` is included:

```
python host.py -p COM5 flash blink/blink.bin
```

To see an update working, change `BLINK_MS` in `blink.c`, run `blink/build.bat` and flash it again.

## Building the bootloader

1. Create a CubeMX project for NUCLEO-F446RE with USART2 and CRC enabled.
2. Replace its `main.c` with the one here, and add `bootloader.c` and `bootloader.h`.
3. In the linker script, limit flash to 32 KB.

## Roadmap

The next version will move from UART to CAN and work in a similar way to UDS (ISO 14229), the diagnostic protocol used in cars. None of this is implemented yet.

- [ ] Test the current version on a real board
- [ ] Receive commands over CAN
- [ ] Add ISO-TP (ISO 15765-2), which splits long messages into CAN frames
- [ ] Replace the custom commands with UDS-style services:

| Current command | Planned UDS service |
|---|---|
| `0x51` Bootloader version | `0x22` ReadDataByIdentifier |
| `0x56` Erase sectors | `0x31` RoutineControl |
| `0x57` Write memory | `0x34` RequestDownload, `0x36` TransferData, `0x37` RequestTransferExit |
| None | `0x10` DiagnosticSessionControl |
| None | `0x11` ECUReset |
| None | `0x27` SecurityAccess |

## Author

Ahmed Maher, mechatronics and embedded systems engineer
