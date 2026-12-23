"""
host.py - computer side of the STM32F446RE UART bootloader

Author: Ahmed Maher

Needs pyserial:  pip install pyserial

Examples:
  python host.py ports
  python host.py -p COM5 version
  python host.py -p COM5 flash app.bin
"""

import argparse
import struct
import sys

ACK = 0xA5
NACK = 0x7F

GET_VER = 0x51
GET_HELP = 0x52
GET_CID = 0x53
GET_RDP = 0x54
GO_TO_ADDR = 0x55
FLASH_ERASE = 0x56
MEM_WRITE = 0x57
EN_PROTECT = 0x58
MEM_READ = 0x59
SECTOR_STATUS = 0x5A
OTP_READ = 0x5B
DIS_PROTECT = 0x5C

APP_START = 0x08008000
APP_INFO_ADDR = 0x0807FFF0
APP_MAGIC = 0x41505031
APP_MAX_SIZE = APP_INFO_ADDR - APP_START

RAM_START = 0x20000000
RAM_SIZE = 128 * 1024

ERASE_ALL = 0xFF
MODE_WRITE = 1
CHUNK = 128             # bytes sent or read per packet
REPLY_TIMEOUT = 2       # seconds
ERASE_TIMEOUT = 40      # erasing the big sectors takes several seconds


class BootloaderError(Exception):
    pass


# ---------------------------------------------------------------- CRC

def _make_table():
    table = []
    for byte in range(256):
        crc = byte << 24
        for _ in range(8):
            crc = (crc << 1) ^ 0x04C11DB7 if crc & 0x80000000 else crc << 1
        table.append(crc & 0xFFFFFFFF)
    return table


_TABLE = _make_table()


def crc_words(words):
    """Same result as the STM32 CRC unit fed with these 32-bit words."""
    crc = 0xFFFFFFFF
    for word in words:
        for byte in word.to_bytes(4, "big"):
            crc = ((crc << 8) & 0xFFFFFFFF) ^ _TABLE[(crc >> 24) ^ byte]
    return crc


def packet_crc(data):
    """Packets: every byte is fed in as one 32-bit word."""
    return crc_words(data)


def image_crc(image):
    """Application: fed in as little-endian 32-bit words."""
    return crc_words(word for (word,) in struct.iter_unpack("<I", image))


# ---------------------------------------------------------------- Protocol

class Bootloader:
    """link needs read(count), write(data) and a timeout attribute."""

    def __init__(self, link):
        self.link = link

    def _read(self, count):
        data = self.link.read(count)
        if len(data) != count:
            raise BootloaderError(
                "no reply from the board. Hold B1, press reset, then try again")
        return data

    def command(self, code, data=b"", timeout=REPLY_TIMEOUT):
        """Send one command and return the bytes of its reply."""
        # The length byte counts the command, the data and the CRC
        body = bytes([1 + len(data) + 4, code]) + data
        self.link.timeout = timeout
        self.link.write(body + struct.pack("<I", packet_crc(body)))

        answer = self._read(1)[0]
        if answer == NACK:
            raise BootloaderError(f"command 0x{code:02X} was rejected by the board")
        if answer != ACK:
            raise BootloaderError(f"unexpected reply 0x{answer:02X}")
        return self._read(self._read(1)[0])

    def action(self, code, data=b"", timeout=REPLY_TIMEOUT):
        """Send a command that replies with a status byte, 0 means OK."""
        status = self.command(code, data, timeout)[0]
        if status != 0:
            raise BootloaderError(f"command 0x{code:02X} failed on the board")

    def erase(self, first, count):
        self.action(FLASH_ERASE, bytes([first, count]), ERASE_TIMEOUT)

    def write(self, address, data, progress=None):
        for offset in range(0, len(data), CHUNK):
            part = data[offset:offset + CHUNK]
            self.action(MEM_WRITE,
                        struct.pack("<IB", address + offset, len(part)) + part)
            if progress:
                progress(offset + len(part), len(data))

    def read(self, address, size, progress=None):
        data = b""
        while len(data) < size:
            count = min(CHUNK, size - len(data))
            data += self.command(MEM_READ,
                                 struct.pack("<IB", address + len(data), count))
            if progress:
                progress(len(data), size)
        return data

    def flash(self, image):
        """Install an application. The record goes last, so an update that
        stops halfway leaves an application the bootloader will not start."""
        image = prepare_image(image)

        print("Erasing...")
        self.erase(ERASE_ALL, 0)
        self.write(APP_START, image, show_progress("Writing"))
        if self.read(APP_START, len(image), show_progress("Checking")) != image:
            raise BootloaderError("flash content differs from the file")
        self.write(APP_INFO_ADDR,
                   struct.pack("<III", APP_MAGIC, len(image), image_crc(image)))


def prepare_image(image):
    """Pad the file to whole words and refuse one that cannot run."""
    image += b"\xFF" * (-len(image) % 4)
    if not 8 <= len(image) <= APP_MAX_SIZE:
        raise BootloaderError(f"file must be 8 to {APP_MAX_SIZE} bytes")

    stack, entry = struct.unpack_from("<II", image)
    if not RAM_START < stack <= RAM_START + RAM_SIZE:
        raise BootloaderError("not an STM32F446RE .bin file (bad stack address)")
    if not APP_START <= entry < APP_START + len(image):
        raise BootloaderError(
            f"the application is not linked for 0x{APP_START:08X}. "
            "Change the flash start address in its linker script")
    return image


# ---------------------------------------------------------------- Command line

def show_progress(label):
    def show(done, total):
        end = "\n" if done == total else ""
        print(f"\r{label}: {done * 100 // total}%", end=end, flush=True)
    return show


def number(text):
    """Accepts 123 and 0x7B."""
    return int(text, 0)


def sector(text):
    value = int(text)
    if not 0 <= value <= 7:
        raise argparse.ArgumentTypeError("sector must be 0 to 7")
    return value


def parse_args(argv):
    parser = argparse.ArgumentParser(description="STM32F446RE UART bootloader tool")
    parser.add_argument("-p", "--port", help="serial port, for example COM5")
    parser.add_argument("-b", "--baud", type=int, default=115200)
    sub = parser.add_subparsers(dest="name", required=True, metavar="command")

    sub.add_parser("ports", help="list the serial ports of this computer")
    sub.add_parser("version", help="bootloader version")
    sub.add_parser("commands", help="commands the bootloader supports")
    sub.add_parser("chip", help="chip ID")
    sub.add_parser("rdp", help="read protection level")
    sub.add_parser("status", help="protection of each sector")

    cmd = sub.add_parser("flash", help="install an application (.bin)")
    cmd.add_argument("file")

    cmd = sub.add_parser("erase", help="erase the application, or some sectors")
    cmd.add_argument("first", type=sector, nargs="?", help="first sector, 2 to 7")
    cmd.add_argument("count", type=int, nargs="?", default=1, choices=range(1, 7))

    cmd = sub.add_parser("read", help="read memory")
    cmd.add_argument("address", type=number)
    cmd.add_argument("size", type=number)
    cmd.add_argument("-o", "--output", help="save to this file")

    cmd = sub.add_parser("write", help="write a file to an address, without a record")
    cmd.add_argument("address", type=number)
    cmd.add_argument("file")

    cmd = sub.add_parser("otp", help="read one OTP block")
    cmd.add_argument("block", type=int, choices=range(16))

    cmd = sub.add_parser("go", help="run the code at an address")
    cmd.add_argument("address", type=number)

    cmd = sub.add_parser("protect", help="write-protect these sectors only")
    cmd.add_argument("sectors", type=sector, nargs="+")

    sub.add_parser("unprotect", help="remove write protection from all sectors")

    args = parser.parse_args(argv)
    if args.name != "ports" and not args.port:
        parser.error("choose the port with -p, the ports command lists them")
    return args


def run(board, args):
    name = args.name
    if name == "version":
        print("Bootloader version:", board.command(GET_VER)[0])
    elif name == "commands":
        print(" ".join(f"0x{code:02X}" for code in board.command(GET_HELP)))
    elif name == "chip":
        chip, = struct.unpack("<H", board.command(GET_CID))
        print(f"Chip ID: 0x{chip:03X}" + (" (STM32F446)" if chip == 0x421 else ""))
    elif name == "rdp":
        value = board.command(GET_RDP)[0]
        level = {0xAA: 0, 0xCC: 2}.get(value, 1)
        print(f"Read protection level: {level} (0x{value:02X})")
    elif name == "status":
        state, = struct.unpack("<H", board.command(SECTOR_STATUS))
        read_write = bool(state & 0x8000)
        for index in range(8):
            # Write mode: 0 means protected. Read/write mode: 1 means protected
            protected = bool(state >> index & 1) == read_write
            kind = "read/write protected" if read_write else "write protected"
            print(f"Sector {index}: {kind if protected else 'not protected'}")
    elif name == "flash":
        with open(args.file, "rb") as file:
            board.flash(file.read())
        print("Done. Press reset without holding B1 to start the application")
    elif name == "erase":
        if args.first is None:
            board.erase(ERASE_ALL, 0)
        else:
            board.erase(args.first, args.count)
        print("Erased")
    elif name == "read":
        if args.output:
            data = board.read(args.address, args.size, show_progress("Reading"))
            with open(args.output, "wb") as file:
                file.write(data)
        else:
            data = board.read(args.address, args.size)
            for offset in range(0, len(data), 16):
                print(f"{args.address + offset:08X}  {data[offset:offset + 16].hex(' ')}")
    elif name == "write":
        with open(args.file, "rb") as file:
            board.write(args.address, file.read(), show_progress("Writing"))
    elif name == "otp":
        print(board.command(OTP_READ, bytes([args.block])).hex(" "))
    elif name == "go":
        board.action(GO_TO_ADDR, struct.pack("<I", args.address))
        print("Jumped")
    elif name == "protect":
        mask = sum(1 << index for index in set(args.sectors))
        board.action(EN_PROTECT, bytes([mask, MODE_WRITE]))
        print("Protected")
    elif name == "unprotect":
        board.action(DIS_PROTECT)
        print("Protection removed")


def main(argv=None):
    args = parse_args(argv)
    try:
        import serial
        import serial.tools.list_ports
    except ImportError:
        sys.exit("pyserial is missing. Install it with: pip install pyserial")

    if args.name == "ports":
        for port in serial.tools.list_ports.comports():
            print(port.device, "-", port.description)
        return

    try:
        with serial.Serial(args.port, args.baud, timeout=REPLY_TIMEOUT) as link:
            link.reset_input_buffer()
            run(Bootloader(link), args)
    except (BootloaderError, serial.SerialException, OSError) as error:
        sys.exit(f"Error: {error}")


if __name__ == "__main__":
    main()
