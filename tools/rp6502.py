#!/usr/bin/env python3
#
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
# SPDX-License-Identifier: Unlicense

# RP6502-RIA Developer tool

# Keep this file working on Python 3.9 for macOS.

import io
import os
import re
import time
import binascii
import codecs
import collections
import argparse
import configparser
import platform
import sys
import select
import ctypes
import json
import glob
import shlex
import socket
import struct
import subprocess
import concurrent.futures
from typing import Union

# POSIX
try:
    import tty
    import termios
    import fcntl
except ImportError:
    pass

# Windows
try:
    kernel32 = ctypes.windll.kernel32
    from ctypes import wintypes
except (ImportError, AttributeError):
    pass

# Rename this file for use on other platforms.
SCRIPT_FILE = os.path.basename(__file__)
SCRIPT_NAME = os.path.splitext(SCRIPT_FILE)[0].upper()

# Two seconds is generous but not
# so short that it becomes suspect.
RESPONSE_TIMEOUT = 2.0


class SerialDevice:
    """Cross-platform serial port implementation."""

    def __init__(self, port: str):
        self._port = port
        self._baudrate = 115200
        self._fd = None
        self._handle = None
        self._is_posix = "tty" in globals()

    def open(self):
        """Open the serial port."""
        if self._is_posix:
            self._open_posix()
        else:
            self._open_windows()

    def _open_posix(self):
        """Open serial port on POSIX systems (Linux, macOS, BSD)."""
        self._fd = os.open(self._port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        # Configure termios
        try:
            attrs = termios.tcgetattr(self._fd)
            # Set baud rate
            baud_constant = getattr(termios, f"B{self._baudrate}", None)
            if baud_constant is None:
                raise OSError(f"Unsupported baud rate: {self._baudrate}")
            attrs[0] = 0  # Input flags: no processing
            attrs[1] = 0  # Output flags: no processing
            attrs[2] = (
                termios.CS8  # 8 data bits, no parity, 1 stop bit
                | termios.CREAD  # Enable receiver
                | termios.CLOCAL  # No modem control
            )
            attrs[3] = 0  # Local flags: raw mode
            attrs[4] = baud_constant  # Input baud rate
            attrs[5] = baud_constant  # Output baud rate
            termios.tcsetattr(self._fd, termios.TCSANOW, attrs)  # Set attributes
            termios.tcflush(self._fd, termios.TCIOFLUSH)
        except:
            os.close(self._fd)
            self._fd = None
            raise

    def _open_windows(self):
        """Open serial port on Windows."""
        # Open COM port
        port_name = (
            f"\\\\.\\{self._port}"
            if not self._port.startswith("\\\\.\\")
            else self._port
        )
        GENERIC_READ_WRITE = 0xC0000000
        OPEN_EXISTING = 3
        self._handle = kernel32.CreateFileW(
            port_name, GENERIC_READ_WRITE, 0, None, OPEN_EXISTING, 0, None
        )
        # Mimic POSIX error here
        if self._handle in (-1, 0):
            raise FileNotFoundError(f"No such device: '{self._port}'")

        # Configure DCB (Device Control Block)
        class DCB(ctypes.Structure):
            _fields_ = [
                ("DCBlength", wintypes.DWORD),
                ("BaudRate", wintypes.DWORD),
                ("fBinary", wintypes.DWORD, 1),
                ("fParity", wintypes.DWORD, 1),
                ("fOutxCtsFlow", wintypes.DWORD, 1),
                ("fOutxDsrFlow", wintypes.DWORD, 1),
                ("fDtrControl", wintypes.DWORD, 2),
                ("fDsrSensitivity", wintypes.DWORD, 1),
                ("fTXContinueOnXoff", wintypes.DWORD, 1),
                ("fOutX", wintypes.DWORD, 1),
                ("fInX", wintypes.DWORD, 1),
                ("fErrorChar", wintypes.DWORD, 1),
                ("fNull", wintypes.DWORD, 1),
                ("fRtsControl", wintypes.DWORD, 2),
                ("fAbortOnError", wintypes.DWORD, 1),
                ("fDummy2", wintypes.DWORD, 17),
                ("wReserved", wintypes.WORD),
                ("XonLim", wintypes.WORD),
                ("XoffLim", wintypes.WORD),
                ("ByteSize", ctypes.c_ubyte),
                ("Parity", ctypes.c_ubyte),
                ("StopBits", ctypes.c_ubyte),
                ("XonChar", ctypes.c_char),
                ("XoffChar", ctypes.c_char),
                ("ErrorChar", ctypes.c_char),
                ("EofChar", ctypes.c_char),
                ("EvtChar", ctypes.c_char),
                ("wReserved1", wintypes.WORD),
            ]

        dcb = DCB()
        dcb.DCBlength = ctypes.sizeof(DCB)
        if not kernel32.GetCommState(self._handle, ctypes.byref(dcb)):
            kernel32.CloseHandle(self._handle)
            raise OSError(f"Could not get COM state for {self._port}")
        # Set 8N1 format with DTR/RTS enabled
        dcb.BaudRate = self._baudrate
        dcb.ByteSize = 8
        dcb.Parity = 0
        dcb.StopBits = 0
        dcb.fBinary = 1
        dcb.fParity = 0
        dcb.fDtrControl = 1
        dcb.fRtsControl = 1
        dcb.fOutxCtsFlow = 0
        dcb.fOutxDsrFlow = 0
        if not kernel32.SetCommState(self._handle, ctypes.byref(dcb)):
            kernel32.CloseHandle(self._handle)
            raise OSError(f"Could not set COM state for {self._port}")

        # Configure read/write timeouts
        class COMMTIMEOUTS(ctypes.Structure):
            _fields_ = [
                ("ReadIntervalTimeout", wintypes.DWORD),
                ("ReadTotalTimeoutMultiplier", wintypes.DWORD),
                ("ReadTotalTimeoutConstant", wintypes.DWORD),
                ("WriteTotalTimeoutMultiplier", wintypes.DWORD),
                ("WriteTotalTimeoutConstant", wintypes.DWORD),
            ]

        timeouts = COMMTIMEOUTS()
        timeouts.ReadIntervalTimeout = 0
        timeouts.ReadTotalTimeoutMultiplier = 0
        timeouts.ReadTotalTimeoutConstant = 1
        timeouts.WriteTotalTimeoutMultiplier = 0
        timeouts.WriteTotalTimeoutConstant = 0
        if not kernel32.SetCommTimeouts(self._handle, ctypes.byref(timeouts)):
            kernel32.CloseHandle(self._handle)
            raise OSError(f"Could not set timeouts for {self._port}")

    def write(self, data: bytes):
        """Write data to the serial port."""
        if self._is_posix:
            total_written = 0
            while total_written < len(data):
                try:
                    written = os.write(self._fd, data[total_written:])
                    total_written += written
                except BlockingIOError:
                    select.select([], [self._fd], [])
        else:
            written = wintypes.DWORD()
            buffer = ctypes.create_string_buffer(bytes(data))
            if not kernel32.WriteFile(
                self._handle, buffer, len(data), ctypes.byref(written), None
            ):
                raise OSError("kernel32.WriteFile failed")

    def read(self, size: int = 1, timeout: float = RESPONSE_TIMEOUT) -> bytes:
        """Read up to size bytes; gives up after `timeout` of silence. On
        Windows the port's own timeout, a millisecond, is the only one."""
        if self._is_posix:
            return self._read_posix(size, timeout)
        else:
            return self._read_windows(size)

    def _read_posix(self, size: int, timeout: float) -> bytes:
        """Read with timeout on POSIX systems."""
        start = time.monotonic()
        data = b""
        while len(data) < size:
            if time.monotonic() - start > timeout:
                break
            try:
                chunk = os.read(self._fd, size - len(data))
                if chunk:
                    data += chunk
                    start = time.monotonic()
                else:
                    time.sleep(0.001)
            except BlockingIOError:
                time.sleep(0.001)
        return data

    def _read_windows(self, size: int) -> bytes:
        """Read with timeout on Windows."""
        buffer = ctypes.create_string_buffer(size)
        bytes_read = wintypes.DWORD()
        success = kernel32.ReadFile(
            self._handle, buffer, size, ctypes.byref(bytes_read), None
        )
        return buffer.raw[: bytes_read.value] if success else b""

    def read_until(self, delimiter: bytes = b"\n") -> bytes:
        """Read until delimiter is found or timeout occurs."""
        start = time.monotonic()
        buffer = b""
        while True:
            if delimiter in buffer:
                return buffer
            if time.monotonic() - start > RESPONSE_TIMEOUT:
                return buffer
            chunk = self.read(1)
            if chunk:
                buffer += chunk
            else:
                time.sleep(0.001)

    def flush_read_bufs(self):
        """Discard all pending input data."""
        if self._is_posix:
            termios.tcflush(self._fd, termios.TCIFLUSH)
        else:
            kernel32.PurgeComm(self._handle, 0x0008)  # PURGE_RXCLEAR

    def send_break(self):
        """Send a break signal."""
        duration = 0.1  # works down to 300bps
        if self._is_posix:
            if platform.system() == "Darwin":
                TIOCSBRK, TIOCCBRK = 0x2000747B, 0x2000747A
            else:
                TIOCSBRK, TIOCCBRK = 0x5427, 0x5428
            try:
                fcntl.ioctl(self._fd, TIOCSBRK)
                time.sleep(duration)
                fcntl.ioctl(self._fd, TIOCCBRK)
            except Exception:
                termios.tcsendbreak(self._fd, 0)
        else:
            try:
                kernel32.EscapeCommFunction(self._handle, 8)  # SETBREAK
                time.sleep(duration)
            finally:
                kernel32.EscapeCommFunction(self._handle, 9)  # CLRBREAK

    def fileno(self) -> int:
        """Return the file descriptor (POSIX only, for select())."""
        if self._is_posix:
            return self._fd
        raise NotImplementedError("fileno() not supported on Windows")

    def close(self):
        """Close the serial port."""
        if self._is_posix and self._fd is not None:
            os.close(self._fd)
            self._fd = None
        elif not self._is_posix and self._handle is not None:
            kernel32.CloseHandle(self._handle)
            self._handle = None


class TelnetDevice:
    """Telnet connection per RFC 854/855 with Q-method (RFC 1143) negotiation."""

    # IAC and commands (RFC 854)
    IAC = 0xFF
    DONT = 0xFE
    DO = 0xFD
    WONT = 0xFC
    WILL = 0xFB
    SB = 0xFA
    SE = 0xF0
    BRK = 0xF3
    # Options (RFC 856 binary transmission)
    BINARY = 0x00

    # Q-method states. We never initiate disable, so WANT_NO is unused.
    _NO, _YES, _WANT_YES = 0, 1, 2

    def __init__(self, host: str, port: int, key: str):
        self._host = host
        self._port = port
        self._key = key
        self._sock = None
        self._read_buf = b""
        self._iac_pending = b""
        # Per-option negotiation state: opt -> [us, him]
        self._opts = {}

    # --- low-level send ---

    def _send_raw(self, data: bytes):
        """Send raw bytes, waiting on backpressure via select."""
        total = 0
        while total < len(data):
            try:
                total += self._sock.send(data[total:])
            except BlockingIOError:
                select.select([], [self._sock], [])

    def _send_iac(self, *parts: int):
        """Send IAC followed by one or more command bytes."""
        self._send_raw(bytes((self.IAC, *parts)))

    # --- option negotiation (RFC 1143 Q-method) ---

    def _want(self, opt: int) -> bool:
        """Policy: which options we accept on either side."""
        return opt == self.BINARY

    def _opt(self, opt: int) -> list:
        if opt not in self._opts:
            self._opts[opt] = [self._NO, self._NO]
        return self._opts[opt]

    def _offer_will(self, opt: int):
        """Request to enable `opt` on our side."""
        s = self._opt(opt)
        if s[0] == self._NO:
            s[0] = self._WANT_YES
            self._send_iac(self.WILL, opt)

    def _offer_do(self, opt: int):
        """Request to enable `opt` on peer's side."""
        s = self._opt(opt)
        if s[1] == self._NO:
            s[1] = self._WANT_YES
            self._send_iac(self.DO, opt)

    def _recv_do(self, opt: int):
        s = self._opt(opt)
        if s[0] == self._NO:
            if self._want(opt):
                s[0] = self._YES
                self._send_iac(self.WILL, opt)
            else:
                self._send_iac(self.WONT, opt)
        elif s[0] == self._WANT_YES:
            s[0] = self._YES

    def _recv_dont(self, opt: int):
        s = self._opt(opt)
        if s[0] == self._YES:
            s[0] = self._NO
            self._send_iac(self.WONT, opt)
        elif s[0] == self._WANT_YES:
            s[0] = self._NO

    def _recv_will(self, opt: int):
        s = self._opt(opt)
        if s[1] == self._NO:
            if self._want(opt):
                s[1] = self._YES
                self._send_iac(self.DO, opt)
            else:
                self._send_iac(self.DONT, opt)
        elif s[1] == self._WANT_YES:
            s[1] = self._YES

    def _recv_wont(self, opt: int):
        s = self._opt(opt)
        if s[1] == self._YES:
            s[1] = self._NO
            self._send_iac(self.DONT, opt)
        elif s[1] == self._WANT_YES:
            s[1] = self._NO

    # --- IAC scanner ---

    def _strip_iac(self, data: bytes) -> bytes:
        """Extract user data from incoming bytes, handling telnet commands."""
        data = self._iac_pending + data
        self._iac_pending = b""
        out = bytearray()
        negotiators = {
            self.DO: self._recv_do,
            self.DONT: self._recv_dont,
            self.WILL: self._recv_will,
            self.WONT: self._recv_wont,
        }
        i, n = 0, len(data)
        while i < n:
            if data[i] != self.IAC:
                out.append(data[i])
                i += 1
                continue
            if i + 1 >= n:
                self._iac_pending = data[i:]
                break
            cmd = data[i + 1]
            if cmd == self.IAC:
                # IAC IAC = literal 0xFF
                out.append(0xFF)
                i += 2
            elif cmd in negotiators:
                if i + 2 >= n:
                    self._iac_pending = data[i:]
                    break
                negotiators[cmd](data[i + 2])
                i += 3
            elif cmd == self.SB:
                # IAC SB ... IAC SE -- skip subnegotiation payload
                j = i + 2
                while j + 1 < n:
                    if data[j] == self.IAC:
                        if data[j + 1] == self.SE:
                            j += 2
                            break
                        j += 2  # IAC IAC = escaped 0xFF inside subneg
                    else:
                        j += 1
                else:
                    self._iac_pending = data[i:]
                    break
                i = j
            else:
                # 2-byte commands without option (NOP, DM, BRK, IP, AO, AYT, EC, EL, GA, SE)
                i += 2
        return bytes(out)

    # --- connection lifecycle ---

    def open(self):
        """Connect and perform passkey login."""
        self._sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self._sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self._sock.settimeout(RESPONSE_TIMEOUT)
        try:
            self._sock.connect((self._host, self._port))
            # Request BINARY transmission on both sides (RFC 856)
            # while still in blocking mode so the offers get out promptly.
            self._offer_will(self.BINARY)
            self._offer_do(self.BINARY)
            self._sock.setblocking(False)
            self.read_until(b":")
            self.write(self._key.encode("ascii") + b"\r\n")
            # The passkey comes back as asterisks, then "Connected" on a line
            # of its own. A wrong passkey gets "?Access denied" and the
            # connection is closed, so silence and a close both end the wait.
            reply = b""
            while not reply.endswith(b"Connected\r\n"):
                chunk = self.read(1)
                if not chunk:
                    lines = reply.decode("ascii", errors="replace").splitlines()
                    denied = [l.strip() for l in lines if l.strip().startswith("?")]
                    raise RuntimeError(denied[0] if denied else
                                       f"No telnet login response from {self._host}")
                reply += chunk
        except Exception:
            self._sock.close()
            self._sock = None
            raise

    # --- public I/O ---

    def write(self, data: bytes):
        """Write data, escaping IAC (0xFF) per telnet spec."""
        self._send_raw(data.replace(b"\xff", b"\xff\xff"))

    def read(self, size: int = 1, timeout: float = RESPONSE_TIMEOUT) -> bytes:
        """Read up to `size` bytes; gives up after `timeout` of silence."""
        deadline = time.monotonic() + timeout
        while len(self._read_buf) < size:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                break
            try:
                # Only recv what we still need so fileno() readiness stays in
                # sync with _read_buf -- callers select() on us for terminals.
                chunk = self._sock.recv(size - len(self._read_buf))
                if not chunk:
                    break  # peer closed
                self._read_buf += self._strip_iac(chunk)
                deadline = time.monotonic() + timeout
            except BlockingIOError:
                ready, _, _ = select.select([self._sock], [], [], remaining)
                if not ready:
                    break
            except OSError:
                break
        result = self._read_buf[:size]
        self._read_buf = self._read_buf[size:]
        return result

    def read_until(self, delimiter: bytes = b"\n") -> bytes:
        """Read until delimiter is found or timeout occurs."""
        start = time.monotonic()
        buffer = b""
        while True:
            if delimiter in buffer:
                return buffer
            if time.monotonic() - start > RESPONSE_TIMEOUT:
                return buffer
            chunk = self.read(1)
            if chunk:
                buffer += chunk
            else:
                time.sleep(0.001)

    def flush_read_bufs(self):
        """Discard all pending input data."""
        self._read_buf = b""
        self._iac_pending = b""
        while True:
            try:
                if not self._sock.recv(4096):
                    break
            except (BlockingIOError, OSError):
                break

    def send_break(self):
        """Send telnet BREAK (RFC 854)."""
        self._send_iac(self.BRK)

    def fileno(self) -> int:
        """Return the socket file descriptor for select()."""
        return self._sock.fileno()

    def close(self):
        """Close the telnet connection."""
        if self._sock is not None:
            self._sock.close()
            self._sock = None


class Console:
    """Manages the RIA console over a serial connection."""

    def default_device():
        # Hint at where the USB CDC mounts on various OSs
        if platform.system() == "Windows":
            return "COM1"
        elif platform.system() == "Darwin":
            devices = sorted(glob.glob("/dev/cu.usbmodem*"))
            if devices:
                return devices[0]
            return "/dev/cu.usbmodem"
        elif platform.system() == "Linux":
            return "/dev/ttyACM0"
        else:
            return "/dev/tty"

    def __init__(self, port):
        """Initialize console over serial or telnet connection."""
        self.serial = port
        self._code_page = None
        self.serial.open()

    def code_page(self, timeout: float = RESPONSE_TIMEOUT) -> str:
        """Fetch (and cache) the device code page for terminal/filename encoding."""
        if self._code_page is None:
            self.serial.write(b"set cp\r")
            self.wait_for_prompt(":", timeout)
            result = self.serial.read_until().decode("ascii")
            self.wait_for_prompt("]", timeout)
            self._code_page = f"cp{re.sub(r'[^0-9]', '', result)}"
        return self._code_page

    def quote(self, s: str) -> str:
        """Quote a name/arg for the monitor parser (LOAD/UPLOAD/CD)."""
        encoding = "ascii" if s.isascii() else self.code_page()
        try:
            raw = s.encode(encoding, "replace")
        except LookupError:
            raw = s.encode("ascii", "replace")  # unknown code page; degrade
        out = ['"']
        for byte in raw:
            if byte in (0x22, 0x5C):  # " and backslash
                out.append("\\" + chr(byte))
            elif 0x20 <= byte < 0x7F:
                out.append(chr(byte))
            else:
                out.append(f"\\{byte:03o}")
        out.append('"')
        return "".join(out)

    def terminal(self, cp):
        """Dispatch to the correct terminal emulator"""
        print("Console terminal. CTRL-A then B for break or X for exit.")
        # We also accept CTRL-A F and CTRL-A Q for minicom habits.
        if "tty" in globals():
            self.term_posix(cp)
        else:
            self.term_windows(cp)

    def term_posix(self, cp: str):
        """POSIX terminal emulator for Linux, BSD, MacOS, etc."""
        fd = sys.stdin.fileno()
        saved = termios.tcgetattr(fd) if sys.stdin.isatty() else None
        if saved:
            tty.setraw(fd)
        # A keystroke arrives a byte at a time and only a whole character can
        # be spelled in the device code page.
        decoder = codecs.getincrementaldecoder("utf-8")("ignore")
        try:
            ctrl_a_pressed = False
            while True:
                ready, _, _ = select.select([sys.stdin, self.serial], [], [], None)
                if sys.stdin in ready:
                    char = decoder.decode(os.read(fd, 1))
                    if not char:
                        continue  # a character still arriving
                    if char == "\x01":  # CTRL-A
                        ctrl_a_pressed = True
                        self.serial.write(char.encode(cp, "replace"))
                    elif ctrl_a_pressed and char.lower() in "bf":
                        self.send_break()  # eats prompt
                        sys.stdout.write("\r\n]")  # fake prompt
                        ctrl_a_pressed = False
                    elif ctrl_a_pressed and char.lower() in "xq":
                        sys.stdout.write("\r\n")
                        break
                    else:
                        ctrl_a_pressed = False
                        self.serial.write(char.encode(cp, "replace"))
                if self.serial in ready:
                    data = self.serial.read(1)
                    if len(data) > 0:
                        try:
                            sys.stdout.write(data.decode(cp))
                        except UnicodeDecodeError:
                            sys.stdout.write(f"\\x{data[0]:02x}")
                        sys.stdout.flush()
        finally:
            if saved:
                termios.tcsetattr(fd, termios.TCSADRAIN, saved)

    def term_windows(self, cp):
        """Windows terminal emulator using Console API"""
        ctrl_a_pressed = False
        while True:
            try:
                data = self.serial.read(1, timeout=0.001)
                if len(data) > 0:
                    try:
                        sys.stdout.write(data.decode(cp))
                    except UnicodeDecodeError:
                        sys.stdout.write(f"\\x{data[0]:02x}")
                    sys.stdout.flush()
                else:
                    key_in = self.term_windows_keyboard()
                    if key_in:
                        if key_in == "\x01":  # CTRL-A
                            ctrl_a_pressed = True
                            self.serial.write(key_in.encode(cp, "replace"))
                        elif ctrl_a_pressed and key_in.lower() in "bf":
                            self.send_break()  # eats prompt
                            sys.stdout.write("\r\n]")  # fake prompt
                            ctrl_a_pressed = False
                        elif ctrl_a_pressed and key_in.lower() in "xq":
                            sys.stdout.write("\r\n")
                            break
                        else:
                            ctrl_a_pressed = False
                            self.serial.write(key_in.encode(cp, "replace"))
                    else:
                        time.sleep(0.001)
            except KeyboardInterrupt:
                self.serial.write(b"\x03")

    def term_windows_keyboard(self) -> Union[str, None]:
        """Get a key event as ANSI using Windows Console API"""
        if not hasattr(self, "_stdin_handle"):
            self._stdin_handle = ctypes.windll.kernel32.GetStdHandle(-10)

        class KEY_EVENT_RECORD(ctypes.Structure):
            _fields_ = [
                ("bKeyDown", wintypes.BOOL),
                ("wRepeatCount", wintypes.WORD),
                ("wVirtualKeyCode", wintypes.WORD),
                ("wVirtualScanCode", wintypes.WORD),
                ("uChar", wintypes.WCHAR),
                ("dwControlKeyState", wintypes.DWORD),
            ]

        class INPUT_RECORD(ctypes.Structure):
            _fields_ = [
                ("EventType", wintypes.WORD),
                ("Event", KEY_EVENT_RECORD),
            ]

        # Check if input is available
        events_available = wintypes.DWORD()
        ctypes.windll.kernel32.GetNumberOfConsoleInputEvents(
            self._stdin_handle, ctypes.byref(events_available)
        )
        if events_available.value == 0:
            return None

        # Read input event
        input_record = INPUT_RECORD()

        if not ctypes.windll.kernel32.ReadConsoleInputW(
            self._stdin_handle,
            ctypes.byref(input_record),
            1,
            ctypes.byref(wintypes.DWORD()),
        ):
            return None

        # Only process key down events (EventType 1 = KEY_EVENT)
        if input_record.EventType != 1 or not input_record.Event.bKeyDown:
            return None

        # Modifier state
        alt = bool(input_record.Event.dwControlKeyState & (0x0001 | 0x0002))
        ctrl = bool(input_record.Event.dwControlKeyState & (0x0004 | 0x0008))
        shift = bool(input_record.Event.dwControlKeyState & 0x0010)
        modifier = 1
        if shift:
            modifier += 1
        if alt:
            modifier += 2
        if ctrl:
            modifier += 4
        if modifier == 1:
            modifier = False

        # Virtual key codes
        vk_code = input_record.Event.wVirtualKeyCode
        if vk_code == 0x0D:  # Enter/Return
            return "\r"
        elif vk_code == 0x08:  # Backspace
            return "\b"
        elif vk_code == 0x57 and ctrl:  # Ctrl+Backspace
            return "\b"
        elif vk_code == 0x09:  # Tab
            return "\t"
        elif vk_code == 0x1B:  # Escape
            return "\x1b"
        elif vk_code == 0x20:  # Space
            return " "
        elif vk_code == 0x70:  # F1
            return f"\x1b[1;{modifier}P" if modifier else "\x1bOP"
        elif vk_code == 0x71:  # F2
            return f"\x1b[1;{modifier}Q" if modifier else "\x1bOQ"
        elif vk_code == 0x72:  # F3
            return f"\x1b[1;{modifier}R" if modifier else "\x1bOR"
        elif vk_code == 0x73:  # F4
            return f"\x1b[1;{modifier}S" if modifier else "\x1bOS"
        elif vk_code == 0x74:  # F5
            return f"\x1b[15;{modifier}~" if modifier else "\x1b[15~"
        elif vk_code == 0x75:  # F6
            return f"\x1b[17;{modifier}~" if modifier else "\x1b[17~"
        elif vk_code == 0x76:  # F7
            return f"\x1b[18;{modifier}~" if modifier else "\x1b[18~"
        elif vk_code == 0x77:  # F8
            return f"\x1b[19;{modifier}~" if modifier else "\x1b[19~"
        elif vk_code == 0x78:  # F9
            return f"\x1b[20;{modifier}~" if modifier else "\x1b[20~"
        elif vk_code == 0x79:  # F10
            return f"\x1b[21;{modifier}~" if modifier else "\x1b[21~"
        elif vk_code == 0x7A:  # F11
            return f"\x1b[23;{modifier}~" if modifier else "\x1b[23~"
        elif vk_code == 0x7B:  # F12
            return f"\x1b[24;{modifier}~" if modifier else "\x1b[24~"
        elif vk_code == 0x26:  # Up arrow
            return f"\x1b[1;{modifier}A" if modifier else "\x1b[A"
        elif vk_code == 0x28:  # Down arrow
            return f"\x1b[1;{modifier}B" if modifier else "\x1b[B"
        elif vk_code == 0x27:  # Right arrow
            return f"\x1b[1;{modifier}C" if modifier else "\x1b[C"
        elif vk_code == 0x25:  # Left arrow
            return f"\x1b[1;{modifier}D" if modifier else "\x1b[D"
        elif vk_code == 0x24:  # Home
            return f"\x1b[1;{modifier}H" if modifier else "\x1b[H"
        elif vk_code == 0x23:  # End
            return f"\x1b[1;{modifier}F" if modifier else "\x1b[F"
        elif vk_code == 0x21:  # Page Up
            return f"\x1b[5;{modifier}~" if modifier else "\x1b[5~"
        elif vk_code == 0x22:  # Page Down
            return f"\x1b[6;{modifier}~" if modifier else "\x1b[6~"
        elif vk_code == 0x2D:  # Insert
            return f"\x1b[2;{modifier}~" if modifier else "\x1b[2~"
        elif vk_code == 0x2E:  # Delete
            return f"\x1b[3;{modifier}~" if modifier else "\x1b[3~"

        # ASCII codes
        char = input_record.Event.uChar
        if ctrl and not alt:
            if char:
                ch = ord(char)
                if ord("`") <= ch <= ord("~"):
                    return chr(ch - 96)
                elif ord("@") <= ch <= ord("_"):
                    return chr(ch - 64)
            # Ctrl+A through Ctrl+Z using virtual key codes
            if 65 <= vk_code <= 90:
                return chr(vk_code - 64)
            return None
        if char and ord(char) != 0:
            return char
        return None

    def send_break(self):
        """Stop the 6502 and return to monitor."""
        # Try twice in case RIA is writing
        # What arrives first can be the tail of an escape sequence the
        # program was sending, so it is not the start of a line.
        try:
            self.serial.flush_read_bufs()
            self.serial.send_break()
            self.wait_for_prompt("]", at_line_start=False)
        except TimeoutError:
            self.serial.flush_read_bufs()
            self.serial.send_break()
            self.wait_for_prompt("]", at_line_start=False)

    def command(self, cmd: str, timeout: float = RESPONSE_TIMEOUT):
        """Send one command and wait for next monitor prompt."""
        self.serial.write(bytes(cmd, "ascii"))
        self.serial.write(b"\r")
        self.wait_for_prompt("]", timeout)

    def binary(self, addr: int, data: bytes):
        """Send data to memory using BINARY command."""
        command = f"BINARY ${addr:04X} ${len(data):03X} ${binascii.crc32(data):08X}\r"
        self.serial.write(bytes(command, "utf-8"))
        self.serial.write(data)
        self.wait_for_prompt("]")

    def upload(self, file, name: str):
        """Upload readable file to remote file "name"."""
        self.serial.write(bytes(f"UPLOAD {self.quote(name)}\r", "ascii"))
        self.wait_for_prompt("}")
        file.seek(0)
        while True:
            chunk = file.read(1024)
            if len(chunk) == 0:
                break
            command = f"${len(chunk):03X} ${binascii.crc32(chunk):08X}\r"
            self.serial.write(bytes(command, "ascii"))
            self.serial.read_until(b"\n")
            self.serial.write(chunk)
            self.wait_for_prompt("}")
        self.serial.write(b"END\r")
        self.wait_for_prompt("]")

    def load(self, name: str, args=()):
        """Load a previously uploaded ROM file, passing args as its argv."""
        line = f"LOAD {self.quote(name)}"
        for arg in args:
            line += f" {self.quote(arg)}"
        self.serial.write(f"{line}\r".encode("ascii"))
        self.serial.read_until()

    def reset(self):
        """Start the 6502."""
        self.serial.write(b"RESET\r")
        self.serial.read_until()

    def send_rom(self, rom):
        """Send rom."""
        addr, data = rom.next_rom_data(0)
        while data is not None:
            self.binary(addr, data)
            addr += len(data)
            addr, data = rom.next_rom_data(addr)

    def wait_for_prompt(self, prompt: str, timeout: float = RESPONSE_TIMEOUT,
                        at_line_start: bool = True):
        """Wait for a specific prompt from the device."""
        prompt_bytes = bytes(prompt, "ascii")
        start = time.monotonic()
        while True:
            if len(prompt) == 1:
                data = self.serial.read(1)
                if at_line_start and data == b"?":
                    monitor_result = data.decode("ascii")
                    monitor_result += self.serial.read_until().decode("ascii").strip()
                    raise RuntimeError(monitor_result)
                at_line_start = data == b"\n" or data == b"\r"
            else:
                data = self.serial.read_until()
                if data.startswith(b"?"):
                    monitor_result = data.decode("ascii")
                    monitor_result += self.serial.read_until().decode("ascii").strip()
                    raise RuntimeError(monitor_result)
            if data.strip().lower() == prompt_bytes.lower():
                break
            if len(data) == 0:
                if time.monotonic() - start > timeout:
                    raise TimeoutError("Timeout: console did not respond")


class ROMException(Exception):
    """Custom exception for ROM-related errors."""


class ROM:
    """Virtual ROM builder."""

    @staticmethod
    def parse_int(s: str) -> int:
        """Parse a numeric string with support for MOS $FFFF format."""
        s = re.sub(r"^\$", "0x", s)
        if not re.match(r"^(0x)?[0-9A-Fa-f]+$", s):
            raise ValueError(f"Invalid hex address: {s!r}")
        return int(s, 0)

    def __init__(self, replace=()):
        """Sparse array of virtual ROM with optional named assets."""
        self.data = {}
        self.alloc = {}
        self.assets = []  # list of (name, bytes)
        self.replace = set(replace)

    def add_asset(self, name: str, data: bytes):
        """Append a named asset to the ROM."""
        for i, (n, _) in enumerate(self.assets):
            if n == name:
                if name not in self.replace:
                    raise ROMException(f"Asset name already exists: {name}")
                self.assets[i] = (name, data)
                return
        self.assets.append((name, data))

    def add_binary_data(self, data: bytes, addr: int):
        """Add binary data to ROM."""
        length = len(data)
        self.allocate_rom(addr, length)
        for i in range(length):
            self.data[addr + i] = data[i]

    def add_nmi_vector(self, addr: int):
        """Set NMI vector in $FFFA and $FFFB."""
        if not (0 <= addr <= 0xFFFF):
            raise ROMException(f"Invalid NMI vector: ${addr:04X}")
        self.allocate_rom(0xFFFA, 2)
        self.data[0xFFFA] = addr & 0xFF
        self.data[0xFFFB] = addr >> 8

    def add_reset_vector(self, addr: int):
        """Set reset vector in $FFFC and $FFFD."""
        if not (0 <= addr <= 0xFFFF):
            raise ROMException(f"Invalid reset vector: ${addr:04X}")
        self.allocate_rom(0xFFFC, 2)
        self.data[0xFFFC] = addr & 0xFF
        self.data[0xFFFD] = addr >> 8

    def add_irq_vector(self, addr: int):
        """Set IRQ vector in $FFFE and $FFFF."""
        if not (0 <= addr <= 0xFFFF):
            raise ROMException(f"Invalid IRQ vector: ${addr:04X}")
        self.allocate_rom(0xFFFE, 2)
        self.data[0xFFFE] = addr & 0xFF
        self.data[0xFFFF] = addr >> 8

    def add_binary_file(self, file: str, **addr):
        """Add binary memory data from file. The addr kwargs are: data, nmi, reset, and irq."""
        """Data is where to load the data, the rest are CPU vectors for $FFFA-$FFFF."""
        """Addresses should be an int, None to not provide, or True to read from the file."""
        """Vectors are read from the file in the order listed above."""
        with open(file, "rb") as f:
            data = f.read()
        if addr["data"] is None:
            raise ROMException("Address for data is required.")
        if addr["data"] is True:
            if len(data) < 2:
                raise ROMException("No data address found in file.")
            addr["data"] = data[0] + data[1] * 256
            data = data[2:]
        if addr["nmi"] is True:
            if len(data) < 2:
                raise ROMException("No nmi address found in file.")
            addr["nmi"] = data[0] + data[1] * 256
            data = data[2:]
        if addr["nmi"] is not None:
            self.add_nmi_vector(addr["nmi"])
        if addr["reset"] is True:
            if len(data) < 2:
                raise ROMException("No reset address found in file.")
            addr["reset"] = data[0] + data[1] * 256
            data = data[2:]
        if addr["reset"] is not None:
            self.add_reset_vector(addr["reset"])
        if addr["irq"] is True:
            if len(data) < 2:
                raise ROMException("No irq address found in file.")
            addr["irq"] = data[0] + data[1] * 256
            data = data[2:]
        if addr["irq"] is not None:
            self.add_irq_vector(addr["irq"])
        self.add_binary_data(data, addr["data"])

    def _parse_memory_chunks(self, data: bytes):
        """Parse classic memory chunk binary data and load into ROM."""
        i = 0
        while i < len(data):
            try:
                end = data.index(b"\n", i)
            except ValueError:
                raise ROMException("Truncated memory chunk header")
            line = data[i:end].decode("ascii").rstrip()
            i = end + 1
            m = re.match(r"^(\S+)\s+(\S+)\s+(\S+)$", line)
            if not m:
                raise ROMException(f"Invalid memory chunk header: {line!r}")
            try:
                addr = ROM.parse_int(m.group(1))
                length = ROM.parse_int(m.group(2))
                crc = ROM.parse_int(m.group(3))
            except ValueError as e:
                raise ROMException(str(e)) from e
            chunk = data[i : i + length]
            if len(chunk) != length or binascii.crc32(chunk) != crc:
                raise ROMException(f"Invalid CRC in block address: ${addr:04X}")
            self.add_binary_data(chunk, addr)
            i += length

    def add_rom_file(self, file: str):
        """Add ROM data from file."""
        with open(file, "rb") as f:
            # Decode first line as cp850 because binary garbage can
            # raise here before our better message gets to the user.
            command = f.readline().decode("cp850")
            if not re.match(f"^#!.*{SCRIPT_NAME}", command, re.IGNORECASE):
                raise ROMException(f"Invalid ROM file: {file}")
            while True:
                line = f.readline()
                if not line:
                    break  # EOF
                header = line.decode("ascii").rstrip("\r\n")
                if not header:
                    break  # empty line signals end
                if not header.startswith("#>"):
                    raise ROMException(f"Invalid ROM file: {file}")
                parts = header[2:].split(None, 2)
                if len(parts) < 2:
                    raise ROMException(f"Invalid asset header: {header!r}")
                try:
                    asset_len = ROM.parse_int(parts[0])
                    # CRC is present for tooling but not verified at load time
                except ValueError as e:
                    raise ROMException(str(e)) from e
                asset_name = parts[2].strip() if len(parts) > 2 else None
                asset_data = f.read(asset_len)
                if len(asset_data) != asset_len:
                    raise ROMException(
                        f"Truncated asset data{f' for: {asset_name}' if asset_name else ''}"
                    )
                if asset_name is None:
                    self._parse_memory_chunks(asset_data)
                else:
                    self.add_asset(asset_name, asset_data)

    def allocate_rom(self, addr: int, length: int):
        """Marks a range of memory as used."""
        if addr + length > 0x1000000 or addr < 0 or length < 0:
            raise ROMException(
                f"ROM address invalid ${addr:04X} or length ${length:03X}"
            )
        for i in range(length):
            if self.alloc.get(addr + i):
                raise ROMException(f"ROM data already exists at ${addr+i:04X}")
            self.alloc[addr + i] = 1

    def has_reset_vector(self) -> bool:
        """Returns true if $FFFC and $FFFD have been set."""
        return bool(self.alloc.get(0xFFFC) and self.alloc.get(0xFFFD))

    def next_rom_data(self, addr: int):
        """Find next up-to-1k chunk starting at addr, never crossing 64k page."""
        # Bounded by what was allocated rather than by the address space: the
        # scan to $1000000 costs a third of a second per image, which every
        # generated ROM and every send_rom was paying to find nothing.
        for addr in range(addr, max(self.alloc, default=-1) + 1):
            if self.alloc.get(addr):
                page_end = (addr | 0xFFFF) + 1
                length = 0
                while self.alloc.get(addr + length):
                    length += 1
                    if length == 1024 or addr + length == page_end:
                        break
                return addr, bytearray(self.data[addr + i] for i in range(length))
        return None, None

    def to_bytes(self) -> bytes:
        """The .rp6502 image: the magic line, the memory chunks as one null
        asset, then the named ones."""
        out = f"#!{SCRIPT_NAME}\r\n".encode("ascii")
        chunks = b""
        addr, data = self.next_rom_data(0)
        while data is not None:
            header = f"${addr:04X} ${len(data):03X} ${binascii.crc32(data):08X}\r\n"
            chunks += header.encode("ascii") + bytes(data)
            addr += len(data)
            addr, data = self.next_rom_data(addr)
        if chunks:
            out += f"#>${len(chunks):08X} ${binascii.crc32(chunks):08X}\r\n".encode(
                "ascii"
            )
            out += chunks
        for asset_name, asset_data in self.assets:
            out += (
                f"#>${len(asset_data):08X} "
                f"${binascii.crc32(asset_data):08X} {asset_name}\r\n"
            ).encode("ascii")
            out += asset_data
        return out

    def write(self, path) -> int:
        """The image on disk. Returns its length."""
        data = self.to_bytes()
        with open(path, "wb") as file:
            file.write(data)
        return len(data)


class Elf:
    """A little-endian ELF32 file: the sections and symbols of a program. One
    that is read can get more sections, and keeps all that it had."""

    MACHINE = 6502
    # What llvm-mos writes for a W65C02S.
    FLAGS = 0x3B
    SYMTAB, STRTAB, NOBITS = 2, 3, 8
    MEMORY = 0x80006502  # of .mos.memory, a kind for the use of programs
    WRITE, ALLOC, EXEC, ZEROPAGE = 1, 2, 4, 0x10000000
    ABSOLUTE = 0xFFF1  # the section of a symbol that is only a number

    class Section:
        """data is None for one that has only a size, as bss."""

        def __init__(self, name, data, kind=1, flags=0, addr=0, size=None, link=0, info=0, align=1, entry=0):
            self.name, self.data, self.kind, self.flags, self.addr = name, data, kind, flags, addr
            self.size = len(data) if size is None else size
            self.link, self.info, self.align, self.entry = link, info, align, entry
            self.offset = None  # its place in the file that was read

    # kind is "object", "function" or None, and section the index of one.
    Symbol = collections.namedtuple("Symbol", "name value size kind section")

    def __init__(self, data=None, entry=0):
        self.sections = [Elf.Section("", b"", 0, align=0)]
        self.entry = entry
        self.start = data  # the file that was read
        if data is None:
            return
        if data[:6] != b"\x7fELF\x01\x01":
            raise ValueError("not a little-endian ELF32 file")
        (self.entry, _, table) = struct.unpack_from("<3I", data, 24)
        entsize, count, names = struct.unpack_from("<3H", data, 46)
        rows = [struct.unpack_from("<10I", data, table + i * entsize) for i in range(count)]
        self.sections = []
        for name, kind, flags, addr, offset, size, link, info, align, entry in rows:
            name = Elf._string(data, rows[names][4] + name)
            content = None if kind == Elf.NOBITS else data[offset : offset + size]
            section = Elf.Section(name, content, kind, flags, addr, size, link, info, align, entry)
            section.offset = offset
            self.sections.append(section)

    @staticmethod
    def read(path):
        with open(path, "rb") as f:
            return Elf(f.read())

    @staticmethod
    def _string(data, at):
        return data[at : data.index(b"\0", at)].decode()

    def section(self, name):
        """The first section with a name, or None."""
        return next((s for s in self.sections if s.name == name), None)

    def add(self, name, data, **fields):
        """Adds a section and returns its index."""
        self.sections.append(Elf.Section(name, data, **fields))
        return len(self.sections) - 1

    def append(self, name, data):
        """Adds bytes to the end of a section, or makes it. Returns where
        they begin in it."""
        section = self.section(name)
        if not section:
            self.add(name, data)
            return 0
        at = section.size
        section.data += data
        section.size += len(data)
        section.offset = None
        return at

    def symbols(self):
        """Each Symbol of the symbol table, without those of sections and
        files."""
        found = []
        for table in self.sections:
            if table.kind != Elf.SYMTAB:
                continue
            strings = self.sections[table.link].data
            for name, value, size, info, _, home in struct.iter_unpack("<IIIBBH", table.data):
                if name and info & 0xF not in (3, 4):
                    kind = {1: "object", 2: "function"}.get(info & 0xF)
                    found.append(Elf.Symbol(Elf._string(strings, name), value, size, kind, home))
        return found

    def add_symbols(self, symbols, strings):
        """Adds the symbol table, and the Strings that its names go in."""
        rows = [bytes(16)]
        for name, value, size, kind, home in symbols:
            info = {"object": 1, "function": 2}.get(kind, 0)
            rows.append(struct.pack("<IIIBBH", strings.add(name), value, size, info, 0, home))
        self.add(".symtab", b"".join(rows), kind=Elf.SYMTAB, link=len(self.sections) + 1,
                 info=len(rows), align=4, entry=16)  # fmt: skip
        self.add(".strtab", bytes(strings.data), kind=Elf.STRTAB)

    def add_memory(self, rows, strings):
        """Adds .mos.memory, which says of each section what the ELF
        standard has no place for. A row is six 32-bit words: the index of the
        section; its memory, 0 for RAM and 1 for XRAM; the names of the overlay
        that it is in and of the region where that takes turns with others, 0
        without; and where the unit in .debug_info and the CIE in .debug_frame
        are that are about this overlay alone, 0xFFFFFFFF without. Call it
        before add_symbols(), which adds the Strings."""
        data = b"".join(
            struct.pack("<6I", section, memory, *(strings.add(n) if n else 0 for n in names), *offsets)
            for section, memory, names, offsets in rows
        )
        self.add(".mos.memory", data, kind=Elf.MEMORY, link=len(self.sections) + 2, align=4, entry=24)

    def to_bytes(self) -> bytes:
        out = bytearray(self.start or bytes(52))
        if not self.section(".shstrtab"):
            self.add(".shstrtab", b"", kind=Elf.STRTAB)
        names = Strings()
        offsets = [names.add(s.name) if s.name else 0 for s in self.sections]
        table = next(i for i, s in enumerate(self.sections) if s.name == ".shstrtab")
        home = self.sections[table]
        home.data, home.size, home.offset = bytes(names.data), len(names.data), None
        rows = []
        for name, s in zip(offsets, self.sections):
            offset = s.offset
            if offset is None and s.kind:
                out += bytes(-len(out) % (s.align or 1))
                offset = len(out)
                out += s.data or b""
            rows.append((name, s.kind, s.flags, s.addr, offset or 0, s.size, s.link, s.info, s.align, s.entry))
        out += bytes(-len(out) % 4)
        at = len(out)
        for row in rows:
            out += struct.pack("<10I", *row)
        if self.start is None:
            # An EXEC file without program headers: a ROM loads the program.
            out[:52] = struct.pack("<4s5B7x2H5I6H", b"\x7fELF", 1, 1, 1, 0, 0, 2, Elf.MACHINE, 1,
                                   self.entry, 0, at, Elf.FLAGS, 52, 32, 0, 40, len(rows), table)  # fmt: skip
        else:
            struct.pack_into("<I", out, 32, at)
            struct.pack_into("<2H", out, 48, len(rows), table)
        return bytes(out)


class Strings:
    """A string table of an ELF file."""

    def __init__(self):
        self.data = bytearray(1)
        self.known = {}

    def add(self, text):
        if text not in self.known:
            self.known[text] = len(self.data)
            self.data += text.encode() + b"\0"
        return self.known[text]


class Dwarf:
    """Writes DWARF 5: units with their tree of Dies and their lines, and call
    frame information. add_to() puts all of it in an Elf, after what is there."""

    # Tags, attributes and forms, by their names in the DWARF 5 standard.
    TAGS = dict(array_type=0x01, label=0x0A, member=0x0D, compile_unit=0x11, structure_type=0x13,
                union_type=0x17, subrange_type=0x21, base_type=0x24, constant=0x27, subprogram=0x2E,
                variable=0x34)  # fmt: skip
    ATTRIBUTES = dict(location=0x02, name=0x03, byte_size=0x0B, stmt_list=0x10, low_pc=0x11, high_pc=0x12,
                      language=0x13, comp_dir=0x1B, const_value=0x1C, producer=0x25, count=0x37,
                      data_member_location=0x38, decl_file=0x3A, decl_line=0x3B, encoding=0x3E,
                      external=0x3F, address_class=0x33, type=0x49, ranges=0x55)  # fmt: skip
    ADDR, DATA2, DATA4, DATA8, STRING, UDATA, SDATA = 0x01, 0x05, 0x06, 0x07, 0x08, 0x0F, 0x0D
    REF4, SEC_OFFSET, EXPRLOC, FLAG_PRESENT = 0x13, 0x17, 0x18, 0x19
    UNSIGNED = 0x07  # an encoding of a base type
    ASSEMBLER = 0x8001  # DW_LANG_Mips_Assembler, the one that assemblers write

    class Die:
        """A tag, its attributes by name, and its children. An attribute is
        text, a number, True, bytes that are an expression, another Die, or
        a form and a number."""

        def __init__(self, tag, **attributes):
            self.tag = tag
            self.attributes = {k: v for k, v in attributes.items() if v is not None}
            self.children = []
            self.offset = None

        def add(self, tag, **attributes):
            die = Dwarf.Die(tag, **attributes)
            self.children.append(die)
            return die

    class Unit(Die):
        """A compile unit. lines are runs of code: each a list of (address,
        file, line), and the address where it ends."""

        def __init__(self, name, directory, producer, language):
            super().__init__("compile_unit", producer=producer, language=(Dwarf.DATA2, language),
                             name=name, comp_dir=directory)  # fmt: skip
            self.lines = []
            self.at = None  # where it is in .debug_info, once it is written

    def __init__(self):
        self.units = []
        self.frames = bytearray()
        self._abbrevs = {}

    def unit(self, name, directory, producer, language=ASSEMBLER):
        self.units.append(Dwarf.Unit(name, directory, producer, language))
        return self.units[-1]

    @staticmethod
    def uleb(value):
        out = bytearray()
        while value > 0x7F:
            out.append(value & 0x7F | 0x80)
            value >>= 7
        return bytes(out + bytes([value]))

    @staticmethod
    def sleb(value):
        out = bytearray()
        while not -0x40 <= value < 0x40:
            out.append(value & 0x7F | 0x80)
            value >>= 7
        return bytes(out + bytes([value & 0x7F]))

    @staticmethod
    def _encode(value):
        """The form and the bytes of an attribute; a Die has its offset."""
        if value is True:
            return Dwarf.FLAG_PRESENT, b""
        if isinstance(value, str):
            return Dwarf.STRING, value.encode() + b"\0"
        if isinstance(value, bytes):
            return Dwarf.EXPRLOC, Dwarf.uleb(len(value)) + value
        if isinstance(value, Dwarf.Die):
            return Dwarf.REF4, struct.pack("<I", value.offset or 0)
        if isinstance(value, tuple):
            form, value = value
            return form, value.to_bytes(2 if form == Dwarf.DATA2 else 4, "little")
        if value < 0:
            return Dwarf.SDATA, Dwarf.sleb(value)
        return Dwarf.UDATA, Dwarf.uleb(value)

    def _die(self, die, out):
        """Writes a Die and its children. Its offset is right after the first
        time, since no size depends on one."""
        die.offset = len(out)
        encoded = [(Dwarf.ATTRIBUTES[name], *Dwarf._encode(value)) for name, value in die.attributes.items()]
        shape = Dwarf.TAGS[die.tag], bool(die.children), tuple((at, form) for at, form, _ in encoded)
        out += Dwarf.uleb(self._abbrevs.setdefault(shape, len(self._abbrevs) + 1))
        for _, _, data in encoded:
            out += data
        for child in die.children:
            self._die(child, out)
        if die.children:
            out.append(0)

    @staticmethod
    def _lines(unit):
        """The line number program of a unit."""
        used = (file for rows, _ in unit.lines for _, file, _ in rows)
        files = list(dict.fromkeys([unit.attributes["name"], *used]))
        number = {file: i for i, file in enumerate(files)}
        base, span, first = -5, 14, 13
        program = bytearray()
        for rows, end in unit.lines:
            program += b"\0\5\2" + struct.pack("<I", rows[0][0])  # DW_LNE_set_address
            at, file, line = rows[0][0], 1, 1
            for addr, name, to in rows:
                if number[name] != file:
                    file = number[name]
                    program += b"\4" + Dwarf.uleb(file)  # DW_LNS_set_file
                step, more = addr - at, to - line
                if not base <= more < base + span:
                    program += b"\3" + Dwarf.sleb(more)  # DW_LNS_advance_line
                    more = 0
                if step * span + more - base + first > 255:
                    program += b"\2" + Dwarf.uleb(step)  # DW_LNS_advance_pc
                    step = 0
                program.append(step * span + more - base + first)
                at, line = addr, to
            program += b"\2" + Dwarf.uleb(end - at) + b"\0\1\1"  # DW_LNE_end_sequence
        # A path, and the directory that it is from: always the first. File 0
        # is that of the unit.
        table = b"\1\1\x08\1" + unit.attributes["comp_dir"].encode() + b"\0"
        table += b"\2\1\x08\2\x0b" + Dwarf.uleb(len(files))
        for file in files:
            table += file.encode() + b"\0\0"
        head = struct.pack("<BBBbBB", 1, 1, 1, base, span, first) + bytes([0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1]) + table
        body = struct.pack("<HBBI", 5, 4, 0, len(head)) + head + program
        return struct.pack("<I", len(body)) + body

    @staticmethod
    def stack_rules(pushed, interrupt=False):
        """The rules of a place where a routine has pushed so many bytes, as
        the implementation guide of llvm-mos has them: how to find the CFA, the
        caller's PC and S, and in an interrupt handler P."""
        def spot(offset):  # an address in the stack, whatever S is
            return b"\x74" + Dwarf.sleb(offset) + b"\x08\xff\x1a\x0a\x00\x01\x21"

        def rule(op, register, expression):
            return bytes([op, *register]) + Dwarf.uleb(len(expression)) + expression

        low = pushed + 1 + interrupt
        # Two bytes, and 1 more after a jsr, which pushes the address before
        # the one that rts goes to.
        pc = spot(low) + b"\x94\1" + spot(low + 1) + b"\x94\1\x08\x08\x24\x21" + b"\x23\1" * (not interrupt)
        rules = rule(0x0F, b"", spot(low + 2)) + rule(0x16, b"\5", pc) + rule(0x16, b"\4", spot(low + 1))
        return rules + rule(0x10, b"\3", spot(pushed + 1)) * interrupt

    # The caller's PC is not known, and in the second not its S either.
    OUTERMOST = b"\x07\5\x08\4"
    UNKNOWN = b"\x07\5\x07\4"

    def _frame(self, id, data):
        data += bytes(-len(data) % 4)  # DW_CFA_nop
        at = len(self.frames)
        self.frames += struct.pack("<II", len(data) + 4, id) + data
        return at

    def common_frame(self):
        """Adds a CIE and returns where it is in .debug_frame."""
        return self._frame(0xFFFFFFFF, b"\4\0\4\0\1\x7f\5" + Dwarf.stack_rules(0))

    def frame(self, common, start, end, rows):
        """Adds an FDE. rows are pairs of an address and the rules from there
        on."""
        out = bytearray(struct.pack("<II", start, end - start))
        for addr, rules in rows:
            if addr > start:
                out += b"\4" + struct.pack("<I", addr - start)  # DW_CFA_advance_loc4
            start = addr
            out += rules
        self._frame(common, bytes(out))

    def add_to(self, elf):
        """Adds all units to an Elf."""
        abbrevs = elf.section(".debug_abbrev")
        abbrevs = abbrevs.size if abbrevs else 0
        for unit in self.units:
            if unit.lines:
                unit.attributes["stmt_list"] = Dwarf.SEC_OFFSET, elf.append(".debug_line", self._lines(unit))
            # Twice, as a Die can refer to a later one.
            for _ in range(2):
                out = bytearray(struct.pack("<IHBBI", 0, 5, 1, 4, abbrevs))
                self._die(unit, out)
            struct.pack_into("<I", out, 0, len(out) - 4)
            unit.at = elf.append(".debug_info", bytes(out))
        table = bytearray()
        for (tag, children, attributes), code in self._abbrevs.items():
            table += Dwarf.uleb(code) + Dwarf.uleb(tag) + bytes([children])
            for pair in attributes:
                table += b"".join(map(Dwarf.uleb, pair))
            table += b"\0\0"
        elf.append(".debug_abbrev", bytes(table) + b"\0")
        if self.frames:
            elf.append(".debug_frame", bytes(self.frames))


class Symbols(dict):
    """The symbols of a .sym file. A name can have more than one line: a
    #define and an address, or one line for each source file. The dict
    holds each name whose lines agree on one value. A missing file gives an
    empty table.

    A lookup takes a name, or a source file's path from the project folder,
    a /, and a name, as in "src/game.c/events". A path picks the lines of
    that file. A name with no line of its own in the file is the name of
    the whole program."""

    # One line: a name, a kind, a value, a size, a count and a path. None is
    # the - of what a line does not have. The path is last, so it can hold
    # spaces.
    Line = collections.namedtuple("Line", "name kind value size count path")

    # What each lookup reads, and why a line does not have it.
    _FORMS = {
        "": ("value", None),
        "address": ("value", "is a #define"),
        "define": ("value", "is not a #define"),
        "sizeof": ("size", "has no size"),
        "countof": ("count", "is not an array"),
    }

    def __init__(self, path):
        super().__init__()
        self.lines = {}
        # A .sym of a name and a value a line, from older tools.
        self.old = False
        try:
            with open(path) as f:
                for number, text in enumerate(f, 1):
                    line = Symbols._parse(text)
                    if not line:
                        raise ValueError(f"cannot read '{path}' line {number}")
                    self.old = self.old or line.kind is None
                    self.lines.setdefault(line.name, []).append(line)
        except FileNotFoundError:
            pass
        for name in self.lines:
            try:
                self[name] = self._find("", name)
            except KeyError:
                pass

    @staticmethod
    def _parse(text):
        """The Line of a line of a .sym file, or None."""
        words = text.rstrip("\r\n").split(" ", 5)
        # 2026-11-24: reads the old two-column .sym, so projects built with older tools keep running their tests.
        if len(words) == 2 and words[0]:
            try:
                return Symbols.Line(words[0], None, int(words[1], 0), None, None, None)
            except ValueError:
                return None
        if len(words) != 6 or not words[0] or words[1] not in ("define", "address"):
            return None
        try:
            numbers = [None if w == "-" else int(w, 0) for w in words[2:5]]
        except ValueError:
            return None
        if words[1] == "define" and numbers[0] is None:
            return None
        path = None if words[5] == "-" else words[5]
        return Symbols.Line(words[0], words[1], *numbers, path)

    def _find(self, form, text):
        """The value that a lookup gives. A lookup that fails raises KeyError
        with the message that the emulator gives for it."""
        where, slash, name = text.rpartition("/")
        # A message starts with what was asked, unless that is the name.
        asked = f"{form}({text}): " if form else f"{text}: " if slash else ""
        if self.old and (form or slash):
            raise KeyError(
                f"{asked}the .sym was written by older tools; "
                "rebuild the project with the new ones"
            )
        lines = self.lines.get(name, [])
        if slash:
            lines = [s for s in lines if s.path == where] or [
                s for s in lines if s.path is None
            ]
        if not lines:
            raise KeyError(f"unknown name '{text}'")
        field, why = Symbols._FORMS[form]
        if form:
            kind = "define" if form == "define" else "address"
            kept = [s for s in lines if s.kind == kind]
        else:
            kept = lines
        values = {getattr(s, field) for s in kept}
        # A size or a count that one line has and another has not is
        # ambiguous, so it is refused only when no line has it.
        if not kept or values == {None} and form in ("sizeof", "countof"):
            raise KeyError(f"{asked}{name} {why}")
        if len(values) == 1 and None not in values:
            return values.pop()
        # Only an address can be missing.
        if None in values and (form == "address" or len(kept) == 1):
            if any(s.path for s in kept if s.value is None):
                raise KeyError(
                    f"{asked}{name} is in more than one file, "
                    "so its address is not known; rename one"
                )
            raise KeyError(f"{asked}{name} is not in the linked program")
        paths = list(dict.fromkeys(f"{s.path}/{name}" for s in kept if s.path))
        raise KeyError(f"ambiguous name '{text}'" + (": " + " ".join(paths) if paths else ""))

    def __missing__(self, name):
        return self._find("", name)

    def address(self, name):
        """The address of a variable, a function or a label."""
        return self._find("address", name)

    def define(self, name):
        """The value of a #define."""
        return self._find("define", name)

    def sizeof(self, name):
        """The size of a C object in bytes."""
        return self._find("sizeof", name)

    def countof(self, name):
        """The number of elements of a C array."""
        return self._find("countof", name)

    @staticmethod
    def text(value: int) -> str:
        """The text of a value in a .sym file: hex from 0x0000 to 0xFFFF, else decimal."""
        return f"0x{value:04X}" if 0 <= value <= 0xFFFF else str(value)

    @staticmethod
    def write(path, lines):
        """Writes Lines as a .sym file and returns them in their order.
        Repeated Lines make one line. Values outside int64 are left out."""
        lines = sorted(
            {s for s in lines if s.value is None or -(1 << 63) <= s.value < (1 << 63)},
            key=lambda s: (s.name, s.path or "", s.kind, -1 if s.value is None else s.value),
        )
        with open(path, "w") as f:
            for s in lines:
                value = "-" if s.value is None else Symbols.text(s.value)
                words = [s.name, s.kind, value]
                words += ["-" if n is None else str(n) for n in (s.size, s.count)]
                f.write(" ".join(words + [s.path or "-"]) + "\n")
        return lines

    @staticmethod
    def _split_command(command: str) -> list:
        """The words of a command from compile_commands.json."""
        if os.name != "nt":
            return shlex.split(command)
        # Windows commands use Windows quoting, and shlex removes the backslashes.
        parse = ctypes.windll.shell32.CommandLineToArgvW
        parse.argtypes = [wintypes.LPCWSTR, ctypes.POINTER(ctypes.c_int)]
        parse.restype = ctypes.POINTER(wintypes.LPWSTR)
        argc = ctypes.c_int()
        argv = parse(command, ctypes.byref(argc))
        words = [argv[i] for i in range(argc.value)]
        kernel32.LocalFree(argv)
        return words

    @staticmethod
    def _sources(commands: str, objects: str) -> list:
        """The compile_commands.json entries of the C sources that have their
        object under the objects folder, each with the words before its -o."""
        with open(commands) as f:
            entries = json.load(f)
        objects = os.path.abspath(objects) + os.sep
        sources = []
        for entry in entries:
            words = Symbols._split_command(entry["command"])
            at = len(words) - 1 - words[::-1].index("-o")
            obj = os.path.normpath(os.path.join(entry["directory"], words[at + 1]))
            if obj.startswith(objects) and entry["file"].endswith(".c"):
                sources.append((entry, words[:at]))
        return sources

    @staticmethod
    def _make_deps(path: str, directory: str) -> list:
        """The prerequisites in a Make dependency file, as absolute paths."""
        with open(path) as f:
            text = re.sub(r"\\\r?\n", " ", f.read())
        deps = []
        for word in re.split(r"(?<!\\)\s+", text):
            if word and not word.endswith(":"):
                word = word.replace("\\ ", " ").replace("\\#", "#").replace("$$", "$")
                deps.append(os.path.normpath(os.path.join(directory, word)))
        return deps

    @staticmethod
    def _first_line(files: list, pattern: str):
        """The path:line of the first line that matches pattern, or None."""
        regex = re.compile(pattern)
        for path in files:
            with open(path, errors="replace") as f:
                for number, line in enumerate(f, 1):
                    if regex.match(line):
                        return f"{path}:{number}"
        return None

    @staticmethod
    def _run_compiler(argv: list, cwd: str):
        """Runs a compiler, with its stderr in its stdout."""
        return subprocess.run(
            argv, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True
        )

    @staticmethod
    def _ask(argv: list, directory: str, stub: str, include: str, asm: str,
             questions: list):
        """Compiles a stub that includes the source and asks one question a
        line. A question with an error is left out, and the stub is
        compiled again. Returns the assembly and the questions that stay."""
        live = list(range(len(questions)))
        while True:
            with open(stub, "w") as f:
                f.write(f'#include "{include}"\n')
                f.writelines(questions[i] + "\n" for i in live)
            result = Symbols._run_compiler(argv, directory)
            if result.returncode == 0:
                break
            # Line 2+k of the stub holds the question live[k].
            bad = set()
            for match in re.finditer(
                r"^(.+?):(\d+):(?:\d+:)? (?:fatal error|error|fatal):",
                result.stdout,
                re.M | re.I,
            ):
                k = int(match.group(2)) - 2
                path = os.path.normpath(os.path.join(directory, match.group(1)))
                if path == stub and 0 <= k < len(live):
                    bad.add(live[k])
            if not bad:
                sys.exit(result.stdout.rstrip("\n"))
            live = [i for i in live if i not in bad]
        with open(asm) as f:
            return f.read(), live

    @staticmethod
    def _read_source(entry: dict, flags: list, cc65: bool, work: str, n: int):
        """The (name, value) pairs of the integer macros of one C source, the
        (size, count) of each variable and function that it defines, the size
        the compiler gives each variable in its assembly, the files that its
        compile reads, and an error for each struct over
        65535 bytes. A function has no size, and only an array has a count."""
        directory, source = entry["directory"], entry["file"]

        # A function-like macro has "(" after its name, so it does not match.
        listing = os.path.join(work, f"{n}.dm")
        mode = ["-E", "-Wc", "-dM"] if cc65 else ["-dM", "-E"]
        result = Symbols._run_compiler(
            flags + mode + ["-o", listing, source], directory
        )
        if result.returncode:
            sys.exit(result.stdout.rstrip("\n"))
        names = []
        with open(listing, errors="replace") as f:
            for line in f:
                match = re.match(r"#define ([A-Za-z_]\w*) +\S", line)
                if match:
                    names.append(match.group(1))

        stub = os.path.join(work, f"{n}.c")
        asm = os.path.join(work, f"{n}.s")
        dep = os.path.join(work, f"{n}.d")
        wide = "unsigned long" if cc65 else "unsigned long long"
        if cc65:
            mode = ["--create-full-dep", dep]
        else:
            # The assembly keeps the variables that nothing uses, as cc65's does.
            mode = ["-fno-lto", "-ferror-limit=0", "-fno-color-diagnostics"]
            mode += ["-fkeep-persistent-storage-variables", "-MD", "-MF", dep]
        # CMake 3.21 reads a -S in the cc65 wrapper call as its own option, which
        # takes the next word as a folder, so -S comes right before the stub.
        # cc65 aborts on an error message with a long file name, so the stub is
        # named by its path from the compile folder.
        argv = flags + ["-I", os.path.dirname(source)] + mode
        argv += ["-o", asm, "-S", os.path.relpath(stub, directory)]
        # The stub includes the source by its real path from the stub's folder,
        # so the compiler opens this source and no other file of the same name.
        include = os.path.relpath(os.path.realpath(source), os.path.realpath(work))
        include = include.replace(os.sep, "/")
        # The source alone, compiled, shows what it defines. cc65 puts _
        # before a C name, and a function in .proc.
        text, _ = Symbols._ask(argv, directory, stub, include, asm, [])
        if cc65:
            pattern = r"^(\.proc\s+)?_([A-Za-z_]\w*):"
        else:
            pattern = r"^\s*\.type\s+([A-Za-z_]\w*),@(function|object)"
        functions, objects = {}, {}
        for m in re.finditer(pattern, text, re.M):
            kind, name = m.groups() if cc65 else m.groups()[::-1]
            (objects if kind in (None, "object") else functions)[name] = None
        objects = list(objects)
        # The size the compiler gives each object, which the link keeps. It
        # can be more than sizeof, as for an initialized flexible array member.
        emitted = {} if cc65 else {
            m.group(1): int(m.group(2))
            for m in re.finditer(r"^\s*\.size\s+([A-Za-z_]\w*),\s*(\d+)\s*$", text, re.M)
        }

        # Each macro becomes two constants: its value, and 1 if it is negative.
        # "| 0" is an error for floats and pointers. Each variable becomes its
        # size and, for an array, its count. An array, unlike a pointer, is
        # not of the type of a pointer to its first element, and that pointer
        # is a constant. cc65 has no __typeof__, and clang takes a const
        # pointer to a string as a constant, so each compiler has its test.
        if cc65:
            array = "const volatile void *const _arr_{0} = &({1})[0];"
        else:
            array = (
                "_Static_assert(!__builtin_types_compatible_p("
                '__typeof__({1}), __typeof__(&({1})[0])), "");'
            )
        questions = []
        for i, name in enumerate(names):
            questions.append(
                f"const {wide} _sym_{i} = ({wide})(({name}) | 0); "
                f"const unsigned char _neg_{i} = ({name}) < 0;"
            )
        for i, name in enumerate(objects):
            questions.append(f"const {wide} _siz_{i} = sizeof({name});")
            questions.append(
                array.format(i, name)
                + f" const {wide} _cnt_{i} = sizeof({name}) / sizeof(({name})[0]);"
            )
        text, live = "", []
        if questions:
            text, live = Symbols._ask(argv, directory, stub, include, asm, questions)
        # cc65 writes ".dword $XXXXXXXX" and ".byte $XX", llvm-mos writes decimal.
        if cc65:
            pattern = r"^__(sym|neg|siz|cnt)_(\d+):\s*\.(?:dword|byte)\s+\$([0-9A-Fa-f]+)"
            base, bits = 16, 32
        else:
            pattern = r"^_(sym|neg|siz|cnt)_(\d+):\s*\.(?:quad|byte)\s+(-?\d+)"
            base, bits = 10, 64
        found = {
            (m.group(1), int(m.group(2))): int(m.group(3), base)
            for m in re.finditer(pattern, text, re.M)
        }
        pairs = []
        for i in live:
            if i < len(names):
                value = found[("sym", i)] & ((1 << bits) - 1)
                if found[("neg", i)]:
                    value -= 1 << bits
                pairs.append((names[i], value))
        sizes = {name: (None, None) for name in functions}
        for i, name in enumerate(objects):
            sizes[name] = (found.get(("siz", i)), found.get(("cnt", i)))

        files = []
        for path in Symbols._make_deps(dep, directory):
            if path != stub and path not in files:
                files.append(path)

        # cc65 gives an error for a struct over 65535 bytes, llvm-mos does not.
        errors = []
        if not cc65:
            argv = flags + [
                "-Xclang",
                "-fdump-record-layouts-complete",
                "-fsyntax-only",
            ]
            layouts = subprocess.run(
                argv + [source],
                cwd=directory,
                stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL,
                text=True,
            ).stdout
            for block in layouts.split("*** Dumping AST Record Layout")[1:]:
                head = re.search(r"^\s*0 \| (struct|union) (.+)$", block, re.M)
                size = re.search(r"\[sizeof=(\d+),", block)
                if not head or not size or int(size.group(1)) <= 0xFFFF:
                    continue
                kind, name = head.groups()
                unnamed = re.fullmatch(r".*\(unnamed at (.+?)(:\d+:\d+)\)", name)
                if unnamed:
                    path = os.path.normpath(os.path.join(directory, unnamed.group(1)))
                    where, what = path + unnamed.group(2), kind
                else:
                    where = Symbols._first_line(
                        files, rf".*\b{kind}\s+{re.escape(name)}\b"
                    )
                    where, what = where or source, f"{kind} {name}"
                errors.append(
                    f"{where}: error: {what} is {size.group(1)} bytes, larger than 65535"
                )
        return pairs, sizes, emitted, files, errors

    @staticmethod
    def _dbg_symbols(path: str) -> list:
        """The (name, value) pairs of a cc65 .dbg file. cc65 puts _ before a C
        name, so a name _x is also given as x."""
        pairs = []
        with open(path, errors="replace") as f:
            for line in f:
                if not line.startswith("sym\t"):
                    continue
                fields = dict(re.findall(r'(\w+)=("[^"]*"|[^,\n]*)', line[4:]))
                name = fields.get("name", "").strip('"')
                skip = fields.get("type") == "imp" or name.startswith("@")
                if skip or "val" not in fields:
                    continue
                value = int(fields["val"], 0)
                pairs.append((name, value))
                if name.startswith("_") and len(name) > 1:
                    pairs.append((name[1:], value))
        return pairs

    @staticmethod
    def elf_symbols(path: str) -> list:
        """The (name, value, size, kind) of each symbol of the symbol table
        of a little-endian ELF32 file, such as a program llvm-mos links or a
        Picocomputer's firmware. kind is "object", "function" or None.
        Section and file symbols are left out."""
        return [symbol[:4] for symbol in Elf.read(path).symbols()]

    @staticmethod
    def _path(entry: dict, root: str) -> str:
        """The path of the source of a compile_commands.json entry from the
        project folder, with /."""
        source = os.path.realpath(os.path.join(entry["directory"], entry["file"]))
        try:
            source = os.path.relpath(source, os.path.realpath(root))
        except ValueError:  # on another drive
            pass
        return source.replace(os.sep, "/")

    @staticmethod
    def build(linked, out, commands, objects, work, aligns, root) -> list:
        """Writes the .sym file of a linked program. Returns the error lines."""
        target = os.path.splitext(os.path.basename(out))[0]
        errors = []
        patterns = []
        for regex in aligns:
            try:
                patterns.append((regex, re.compile(regex)))
            except re.error as e:
                errors.append(f'rp6502_align({target} "{regex}"): {e}')

        # Each value of the link has what the link says it is: a variable's
        # size, or "function". cc65's .dbg says nothing, and needs not, as
        # cc65 removes nothing, so a source's own value is always there.
        # Link-time optimization gives a static that has the name of another
        # a number, as in hit.6. A C name has no dot, so the number goes.
        cc65 = linked.endswith(".dbg")
        linker = {}
        if cc65:
            for name, value in Symbols._dbg_symbols(linked):
                linker.setdefault(name, set()).add((value, None))
        else:
            for name, value, size, kind in Symbols.elf_symbols(linked):
                name = re.sub(r"\.\d+$", "", name)
                what = size if kind == "object" else kind or ""
                linker.setdefault(name, set()).add((value, what))
        work = os.path.abspath(work)
        os.makedirs(work, exist_ok=True)
        sources = Symbols._sources(commands, objects)
        files, reads = [], {}
        defines, defined, emitted_in = {}, {}, {}
        with concurrent.futures.ThreadPoolExecutor(len(sources) or 1) as pool:
            jobs = [
                pool.submit(Symbols._read_source, entry, flags, cc65, work, n)
                for n, (entry, flags) in enumerate(sources)
            ]
            for (entry, _), job in zip(sources, jobs):
                found, sizes, emitted, read, records = job.result()
                source = Symbols._path(entry, root)
                for name, value in found:
                    defines.setdefault(name, {})[source] = value
                for name, size in sizes.items():
                    defined.setdefault(name, {})[source] = size
                    emitted_in.setdefault(name, {})[source] = emitted.get(name)
                files += [path for path in read if path not in files]
                reads[source] = read
                errors += [line for line in records if line not in errors]

        # A name that means the same in every source has one line with no
        # path. Otherwise each source that has it has its line.
        Line = Symbols.Line
        lines = []
        for name, values in defines.items():
            if len(set(values.values())) == 1:
                lines.append(Line(name, "define", values.popitem()[1], None, None, None))
            else:
                lines += [Line(name, "define", v, None, None, p) for p, v in values.items()]
        for name in set(linker) | set(defined):
            values, homes = linker.get(name, set()), defined.get(name, {})
            # A value is a source's variable only when the link says it has
            # the size the compiler gives it, and its function only when the
            # link says it is a function. LTO can remove a source's static and
            # keep a library's of the same name.
            if len(homes) == 1:
                source, (size, _) = next(iter(homes.items()))
                want = "function" if size is None else emitted_in[name][source] or size
                values = {(v, what) for v, what in values if what in (None, want)}
            values = {v for v, _ in values}
            if len(values) > 1 or len(homes) > 1:
                # The link does not say which address is which file's.
                lines += [Line(name, "address", None, *size, p) for p, size in homes.items()]
                if not homes:
                    lines += [Line(name, "address", v, None, None, None) for v in values]
                continue
            size = next(iter(homes.values()), (None, None))
            value = next(iter(values), None)
            # Without an address or a size, a line says nothing.
            if value is not None or size[0] is not None:
                lines.append(Line(name, "address", value, *size, None))

        lines = Symbols.write(out, lines)
        for number, s in enumerate(lines, 1):
            regex = next((r for r, p in patterns if p.fullmatch(s.name)), None)
            if regex is None or s.value is None or (0 <= s.value <= 0xFFFF and s.value % 2 == 0):
                continue
            why = "odd" if 0 <= s.value <= 0xFFFF else "outside 0x0000-0xFFFF"
            where = None
            if s.kind == "define":
                # A path's line is the #define that the source compiled with.
                where = Symbols._first_line(
                    reads[s.path] if s.path else files,
                    rf"\s*#\s*define\s+{re.escape(s.name)}\b",
                )
            where = where or f"{out}:{number}"
            errors.append(
                f"{where}: error: {s.name} is {Symbols.text(s.value)}, which is {why}; "
                f'rp6502_align({target} "{regex}")'
            )
        return errors


class ScriptError(Exception):
    """A script command that failed, or an emulator that exited with an error.
    status holds the fields of the status line of a failed command."""

    def __init__(self, message, status=None):
        super().__init__(message)
        self.status = status or {}


class Emu:
    """An emulator that a test drives with script commands. The command is
    $RP6502_EMU --script - <args> <the emulator's words of sys.argv[1:]>,
    with the ROM arguments after -- from one of the two. A with statement
    closes the emulator, or kills it when the block raises.

    Every word of sys.argv[1:] is the emulator's until the test reads its
    own words with parse_args(). From then on, the emulator's
    words are the options that it lists, with their values, the words that
    are not options, and the words after --.

    The emulator keeps SAVE: in the test's --save-file, save.sav. An
    emulator started while another holds it gets its own file beside it,
    save_1.sav, then save_2.sav, and so on, each deleted before the emulator
    starts, so SAVE: starts empty. A --save-file in <args> replaces
    either."""

    # The option that rp6502_test() gives every test, which a --save-file
    # given to Emu() replaces.
    _REPLACEABLE = {"save-file"}
    # The .sav files that running emulators hold, from their Emu().
    _held = set()
    # How many emulators took a .sav beside the test's. Each one takes the
    # next number, so no number goes to two emulators.
    _beside = 0

    @staticmethod
    def _actions(parser):
        """The actions of <parser> and of its subparsers."""
        for action in parser._actions:
            if isinstance(action, argparse._SubParsersAction):
                for sub in action.choices.values():
                    yield from Emu._actions(sub)
            else:
                yield action

    # The options of each emulator, from _options().
    _listed = {}
    # The words of sys.argv[1:] that are not options and that the test left
    # to the emulator, once the test reads its own words. None before.
    _roms = None

    def __init__(self, *args):
        self._save = Emu._save_file(args)
        if self._save in Emu._held:
            # The test's .sav is held, so this emulator takes a new one
            # beside it: save_1.sav, then save_2.sav, and so on, deleted first
            # so SAVE: starts empty.
            Emu._beside += 1
            root, ext = os.path.splitext(self._save)
            self._save = f"{root}_{Emu._beside}{ext}"
            try:
                os.remove(self._save)
            except FileNotFoundError:
                pass
            args = ("--save-file", self._save) + args
        cmd = Emu.command("--script", "-", *args)
        self.sym = Symbols(os.path.splitext(Emu._boots(cmd[1:]))[0] + ".sym")
        self._proc = subprocess.Popen(
            cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            encoding="utf-8",
            errors="replace",
        )
        if self._save:
            Emu._held.add(self._save)
        try:
            self.cmd("reply")
        except BaseException:
            self._kill()
            raise

    @staticmethod
    def _save_file(args):
        """The .sav of the test, the value of the --save-file of
        sys.argv[1:], when <args> has no --save-file of its own. None
        otherwise."""
        options = Emu._options()
        if "save-file" in Emu._names(Emu._split(list(args))[0], options)[0]:
            return None
        words = Emu._split(sys.argv[1:])[0]
        for i, word in enumerate(words):
            if Emu._option(word, options) == "save-file":
                if "=" in word:
                    return word.split("=", 1)[1]
                return words[i + 1] if i + 1 < len(words) else None
        return None

    @staticmethod
    def command(*args) -> list:
        """The command line $RP6502_EMU <args> <the emulator's words of
        sys.argv[1:]>, with the ROM arguments after -- from one of the two.
        A --save-file in <args> replaces the one of sys.argv[1:]. Any other
        option in both, a ROM in both, or ROM arguments in both, raise
        ScriptError."""
        options = Emu._options()
        given, given_rom = Emu._split(list(args))
        argv, argv_rom = Emu._split(sys.argv[1:])
        if Emu._roms is not None:
            argv = Emu._take(argv, options)[0] + Emu._roms
        given_names, given_roms = Emu._names(given, options)
        argv = Emu._drop(argv, Emu._REPLACEABLE & set(given_names), options)
        argv_names, argv_roms = Emu._names(argv, options)
        for name in given_names:
            if name in argv_names:
                raise ScriptError(f"--{name} is in Emu() and in the arguments of the test")
        if given_roms and argv_roms:
            raise ScriptError("a ROM is in Emu() and in the arguments of the test")
        if given_rom and argv_rom:
            raise ScriptError(
                "ROM arguments are in Emu() and in the arguments of the test")
        cmd = [os.environ["RP6502_EMU"]] + given + argv
        rom_args = given_rom or argv_rom
        if rom_args:
            cmd += ["--"] + rom_args
        return cmd

    @staticmethod
    def _options():
        """The long options of $RP6502_EMU, as a dict of each name to whether
        it takes a value, from its --list-options. An emulator without
        --list-options is too old for these tools and raises ScriptError."""
        emu = os.environ["RP6502_EMU"]
        if emu not in Emu._listed:
            result = subprocess.run([emu, "--list-options"],
                                    stdin=subprocess.DEVNULL,
                                    capture_output=True, encoding="utf-8",
                                    errors="replace")
            if result.returncode:
                raise ScriptError(
                    f"{emu} is too old for these tools: update the emulator")
            Emu._listed[emu] = {
                word[2:].rstrip("="): word.endswith("=")
                for word in result.stdout.split()}
        return Emu._listed[emu]

    @staticmethod
    def _option(word, options):
        """The option of <options> that getopt_long in the emulator reads
        <word> as: --name or --name=value, where name is the whole name of an
        option or the start of one name only. None for any other word."""
        if not word.startswith("--"):
            return None
        name = word[2:].split("=", 1)[0]
        if name in options:
            return name
        names = [option for option in options if option.startswith(name)]
        return names[0] if len(names) == 1 else None

    @staticmethod
    def _take(words, options) -> tuple:
        """Splits <words>, the words before --, into the options of
        <options> with their values and the other words."""
        taken, rest = [], []
        i = 0
        while i < len(words):
            name = Emu._option(words[i], options)
            if name is None:
                rest.append(words[i])
            else:
                count = 2 if options[name] and "=" not in words[i] else 1
                taken += words[i : i + count]
                i += count - 1
            i += 1
        return taken, rest

    @staticmethod
    def _drop(words, names, options) -> list:
        """<words>, the words before --, without the options of <names> and
        their values."""
        kept = []
        i = 0
        while i < len(words):
            name = Emu._option(words[i], options)
            count = 2 if name and options[name] and "=" not in words[i] else 1
            if name not in names:
                kept += words[i : i + count]
            i += count
        return kept

    @staticmethod
    def _positional(word) -> bool:
        """Whether getopt_long reads <word> as a word that is not an
        option."""
        return word == "-" or not word.startswith("-")

    @staticmethod
    def _split(words) -> tuple:
        """Splits <words> at the first -- into the options and the ROM
        arguments."""
        if "--" not in words:
            return words, []
        split = words.index("--")
        return words[:split], words[split + 1 :]

    @staticmethod
    def _names(words, options) -> tuple:
        """The option names and the ROMs in <words>. An empty word is no
        ROM, as for the emulator. <options> is from _options()."""
        names, roms = [], []
        i = 0
        while i < len(words):
            word = words[i]
            if word.startswith("--") and len(word) > 2:
                name = word[2:].split("=", 1)[0]
                name = Emu._option(word, options) or name
                valued = options.get(name, False)
                names.append(name)
                if "=" not in word and valued:
                    i += 1
            elif word:
                roms.append(word)
            i += 1
        return names, roms

    @staticmethod
    def _boots(words) -> str:
        """The ROM that the emulator boots: the first .rp6502 before --, else
        ''."""
        for word in words:
            if word == "--":
                break
            if word.endswith(".rp6502"):
                return word
        return ""

    def cmd(self, line):
        """Sends one script command and returns the text after ok. A fail
        raises ScriptError with the line, the reason and the rest of stdout."""
        self._proc.stdin.write(line + "\n")
        self._proc.stdin.flush()
        reply = self._proc.stdout.readline()
        if not reply:
            raise ScriptError(f"{line}: the emulator exited before it answered")
        reply = reply.rstrip("\n")
        if reply.startswith("fail"):
            status = self._proc.stdout.readline()
            rest = self._proc.stdout.read()
            # An emulator from an older release prints no status line.
            if not status.startswith("PC="):
                status, rest = "", status + rest
            status = status.rstrip("\n")
            raise ScriptError(f"{line}: {reply[5:]}\n{status}\n{rest}".rstrip("\n"),
                              Emu._fields(status) if status else {})
        if reply != "ok" and not reply.startswith("ok "):
            raise ScriptError(f"{line}: unexpected answer {reply!r}")
        return reply[3:]

    def __call__(self, script) -> str:
        """Sends the lines of a script and returns the answer to the last. A
        fail raises ScriptError with the file and the line, for a script that
        is written where it is called."""
        caller = sys._getframe(1)
        answer = ""
        for n, line in enumerate(script.split("\n"), caller.f_lineno):
            if line.strip() and not line.lstrip().startswith("#"):
                try:
                    answer = self.cmd(line.strip())
                except ScriptError as e:
                    e.args = (f"{caller.f_code.co_filename}:{n}: error: {e}", *e.args[1:])
                    raise
        return answer

    def __getitem__(self, place):
        """emu["count"] is the byte at an address of the script language, and
        emu["xram:0", 32000] that many, as bytes."""
        address, count = place if isinstance(place, tuple) else (place, 1)
        data = bytes.fromhex(self.cmd(f"dump {address} {count}"))
        return data if isinstance(place, tuple) else data[0]

    def __setitem__(self, address, value):
        """emu["step"] = 3 writes a byte, and a bytes object as many as it has."""
        data = bytes([value]) if isinstance(value, int) else value
        self.cmd(f"poke {address} {' '.join(map(str, data))}")

    def status(self) -> dict:
        """Sends status and returns its fields as a dict of ints, with ROM as a
        str."""
        return Emu._fields(self.cmd("status"))

    @staticmethod
    def _fields(line) -> dict:
        """The fields of a status line. ROM is last, and its value is the rest
        of the line."""
        fields, _, rom = line.partition(" ROM=")
        status = {}
        for field in fields.split():
            name, _, value = field.partition("=")
            status[name] = int(value[1:], 16) if value.startswith("$") else int(value)
        status["ROM"] = rom
        return status

    def close(self):
        """Ends the script and waits for the emulator to exit. An exit code
        other than 0 raises ScriptError."""
        self._proc.communicate()
        Emu._held.discard(self._save)
        if self._proc.returncode:
            raise ScriptError(f"the emulator exited with code {self._proc.returncode}")

    def _kill(self):
        """Kills the emulator and waits for it to exit."""
        self._proc.kill()
        self._proc.communicate()
        Emu._held.discard(self._save)

    def __enter__(self):
        return self

    def __exit__(self, kind, *_):
        if kind is None:
            self.close()
        else:
            self._kill()


def parse_args(parser) -> argparse.Namespace:
    """Parses the test's own words in sys.argv[1:] with <parser>, an
    argparse.ArgumentParser, and returns what parser.parse_args() returns.
    The emulator takes its options with their values, the words after --,
    and the words that are not options and that <parser> does not take. An
    option of <parser> that the emulator would take raises ScriptError."""
    options = Emu._options()
    for action in Emu._actions(parser):
        # The -h and --help of argparse: -h is the test's, --help the
        # emulator's.
        if isinstance(action, argparse._HelpAction):
            continue
        for string in action.option_strings:
            if Emu._option(string, options):
                raise ScriptError(f"{string} is reserved for the emulator")
    rest = Emu._take(Emu._split(sys.argv[1:])[0], options)[1]
    args, extras = parser.parse_known_args(rest)
    unknown = [word for word in extras if not Emu._positional(word)]
    if unknown:
        parser.error(f"unrecognized arguments: {' '.join(unknown)}")
    Emu._roms = [word for word in extras if Emu._positional(word)]
    return args


def exec_args():
    # Standard library argument parser
    class CustomFormatter(argparse.HelpFormatter):
        def __init__(self, prog):
            super().__init__(prog, max_help_position=27)

        def _format_args(self, action, default_metavar):
            # The usage shows the metavar of REMAINDER, not "...".
            if action.nargs == argparse.REMAINDER:
                return f"[{action.metavar} ...]"
            return super()._format_args(action, default_metavar)

    parser = argparse.ArgumentParser(
        description="Run ROMs on an RP6502-PICO, and package ROMs.",
        epilog="For the options of a subcommand, add -h after it, as in: "
        "rp6502.py run -h",
        formatter_class=CustomFormatter,
    )
    # Support for older projects that give the options before the subcommand.
    for flags, dest, default in (
        (("-a", "--address"), "address", None),
        (("-o",), "out", None),
        (("-n", "--nmi"), "nmi", None),
        (("-r", "--reset"), "reset", None),
        (("-i", "--irq"), "irq", None),
        (("-c", "--config"), "config", None),
        (("-d", "-D", "--device"), "device", None),
        (("-k", "--key"), "key", None),
        (("-w", "--workdir"), "workdir", None),
        (("-t", "--term"), "term", None),
    ):
        parser.add_argument(*flags, dest=dest, default=default, help=argparse.SUPPRESS)
    sp = parser.add_subparsers(dest="command", required=True, metavar="subcommand")

    def subcommand(name, text):
        return sp.add_parser(
            name, help=text, description=text, formatter_class=CustomFormatter
        )

    def option(sub, *flags, **kwargs):
        # An option not given after the subcommand keeps its value from before
        # the subcommand.
        sub.add_argument(*flags, default=argparse.SUPPRESS, **kwargs)

    def connection(sub):
        option(
            sub,
            "-c",
            "--config",
            dest="config",
            metavar="file",
            help="The settings file.",
        )
        option(
            sub,
            "-d",
            "--device",
            dest="device",
            metavar="dev",
            help="The serial port, or the hostname or IP address for telnet. "
            f"Default {Console.default_device()}.",
        )
        # Hidden alias for anyone used to minicom -D /dev/
        option(sub, "-D", dest="device", help=argparse.SUPPRESS)
        option(
            sub,
            "-k",
            "--key",
            dest="key",
            metavar="key",
            help="The passkey that telnet requires.",
        )
        option(
            sub,
            "-w",
            "--workdir",
            dest="workdir",
            metavar="dir",
            help="The directory to work in, from the root of the current drive.",
        )

    def terminal(sub, when):
        option(
            sub,
            "-t",
            "--term",
            dest="term",
            metavar="bool",
            help=f"Open a terminal on the console {when}. Default True.",
        )

    run = subcommand("run", "Upload a ROM to the RP6502-PICO, load it, and open a terminal.")
    connection(run)
    terminal(run, "after the load")
    run.add_argument("filename", nargs=1, metavar="rom", help="The ROM.")
    # Everything after the ROM is the ROM's argv, like `LOAD rom args...`.
    run.add_argument(
        "rom_args",
        nargs=argparse.REMAINDER,
        metavar="args",
        help="Arguments for the ROM.",
    )

    upload = subcommand("upload", "Upload files to the RP6502-PICO.")
    connection(upload)
    option(
        upload,
        "-o",
        dest="out",
        metavar="name",
        help="The destination name, when you upload one file.",
    )
    upload.add_argument("filename", nargs="+", metavar="file", help="A file to upload.")

    term = subcommand("term", "Open a terminal on the console.")
    connection(term)

    basic = subcommand(
        "basic",
        "Send a BASIC program to the BASIC installed on the RP6502-PICO, and run it.",
    )
    connection(basic)
    terminal(basic, "after the run")
    basic.add_argument("filename", nargs=1, metavar="program", help="The BASIC program.")

    create = subcommand("create", "Package a file into a ROM, and merge ROMs into it.")
    option(create, "-o", dest="out", metavar="out", help="The ROM file to write.")
    option(
        create,
        "-a",
        "--address",
        dest="address",
        metavar="addr",
        help="An address, RAM(<x>), XRAM(<x>), an asset name, or 'file' for the "
        "address at the start of the file. <x> is a number, or a name or a path "
        "in --sym.",
    )
    for flags, dest, vector in (
        (("-r", "--reset"), "reset", "reset vector at $FFFC-$FFFD"),
        (("-i", "--irq"), "irq", "IRQ vector at $FFFE-$FFFF"),
        (("-n", "--nmi"), "nmi", "NMI vector at $FFFA-$FFFB"),
    ):
        option(
            create,
            *flags,
            dest=dest,
            metavar="addr",
            help=f"The {vector}: an address, or 'file' for the address in the file.",
        )
    create.add_argument(
        "--replace",
        action="append",
        default=[],
        metavar="name",
        help="A later asset with this name replaces an earlier one. Repeatable.",
    )
    create.add_argument(
        "--sym",
        nargs="?",
        metavar="symfile",
        help="The .sym file with the symbols for -a RAM(<x>) and -a XRAM(<x>).",
    )
    create.add_argument(
        "filename",
        nargs=1,
        metavar="file",
        help="The file to package. Without -a, a ROM to merge.",
    )
    create.add_argument("roms", nargs="*", metavar="rom", help="A ROM to merge.")

    sym = subcommand("sym", "Write the .sym file of a linked program.")
    option(sym, "-o", dest="out", metavar="out", help="The .sym file to write.")
    sym.add_argument(
        "--commands",
        required=True,
        metavar="file",
        help="The compile_commands.json of the build.",
    )
    sym.add_argument(
        "--objects",
        required=True,
        metavar="dir",
        help="The object directory of the target, CMakeFiles/<target>.dir.",
    )
    sym.add_argument(
        "--work", required=True, metavar="dir", help="A directory for temporary files."
    )
    sym.add_argument(
        "--root",
        required=True,
        metavar="dir",
        help="The project folder. The paths of the sources are from it.",
    )
    sym.add_argument(
        "--align",
        action="append",
        default=[],
        metavar="regex",
        help="The value of each symbol that matches must be even and within "
        "0x0000-0xFFFF. Repeatable.",
    )
    sym.add_argument("filename", nargs=1, metavar="linked", help="The linker output.")

    args = parser.parse_args()
    if args.command in ("create", "sym") and not args.out:
        parser.error(f"{args.command} requires -o")
    if args.command == "create":
        args.filename += args.roms

    # Config file (shared with the emulator, which owns it in ImGui ini format).
    if args.config:
        pico = f"{SCRIPT_NAME}][PICO"
        # The older name of the section, still read and never renamed.
        launch = f"{SCRIPT_NAME}][Launch"
        config = configparser.ConfigParser(interpolation=None)
        # Python 3.9 and older end a section name at the first "]".
        config.SECTCRE = re.compile(r"\[(?P<header>.+)\]")
        try:
            if os.path.exists(args.config):
                # configparser.read() silently skips unreadable files
                if not os.access(args.config, os.R_OK):
                    raise PermissionError("permission denied")
                config.read(args.config)
            if not config.has_section(pico) and not config.has_section(launch):
                old = (
                    dict(config[SCRIPT_NAME]) if config.has_section(SCRIPT_NAME) else {}
                )
                pick = lambda k: old.get(k, "")
                # User always sees the full list of keys, even when blank.
                config[pico] = {
                    "device": pick("device") or args.device or Console.default_device(),
                    "key": pick("key") or args.key or "",
                    "workdir": pick("workdir") or args.workdir or "",
                    "args": pick("args"),
                    "term": pick("term") or args.term or "True",
                }
                # Inserted as text at the front of the file, where the user
                # finds it. A configparser rewrite would lowercase the keys of
                # the emulator's sections.
                section = configparser.ConfigParser(interpolation=None)
                section[pico] = config[pico]
                text = io.StringIO()
                section.write(text)
                rest = b""
                if os.path.exists(args.config):
                    with open(args.config, "rb") as cfg:
                        rest = cfg.read()
                with open(args.config, "wb") as cfg:
                    cfg.write(text.getvalue().encode() + rest)
        except (configparser.Error, OSError) as e:
            raise RuntimeError(f"Cannot load config {args.config}: {e}")
        # An option on the command line takes precedence over the file.
        sec = config[pico if config.has_section(pico) else launch]
        args.workdir = args.workdir or sec.get("workdir", "") or None
        args.device = args.device or sec.get("device", "") or None
        args.key = args.key or sec.get("key", "") or None
        args.term = args.term or sec.get("term", "") or None
        args.config_args = sec.get("args", "")

    if args.device is None:
        args.device = Console.default_device()
    if args.term is None:
        args.term = "True"

    if args.workdir:
        args.workdir = args.workdir.strip().strip("/") or None

    # Because parser is bad at bool
    if args.term.lower() in ["t", "true"] or (args.term.isdigit() and args.term != "0"):
        args.term = True
    else:
        args.term = False

    # Additional validation and conversion
    def str_to_address(parser, s, errmsg):
        """Parse an address string; returns int, True for 'file', or calls parser.error."""
        if s:
            if s.lower() == "file":
                return True
            try:
                return ROM.parse_int(s)
            except ValueError:
                parser.error(f"argument {errmsg}: invalid address: '{s}'")

    def str_to_address_or_name(s):
        """Returns int for a parseable hex number, True for 'file', string for asset name."""
        if s:
            if s.lower() == "file":
                return True
            try:
                return ROM.parse_int(s)
            except ValueError:
                return s
        return None

    def timed_upload(console, file, name):
        """Upload with timing and throughput logging."""
        file.seek(0)
        total_bytes = file.seek(0, 2)
        file.seek(0)
        start = time.monotonic()
        console.upload(file, name)
        elapsed = time.monotonic() - start
        if elapsed > 0:
            rate = total_bytes / elapsed
            print(
                f"[{SCRIPT_FILE}] {total_bytes} bytes in {elapsed:.2f}s ({rate:.0f} bytes/s)"
            )

    def config_rom_args():
        """The ROM's argv[1..] from the config 'args' key, shell-style quoted."""
        try:
            return shlex.split(getattr(args, "config_args", ""))
        except ValueError as e:
            raise RuntimeError(f"Cannot parse 'args' in {args.config}: {e}")

    # Open console and extend error with a hint about the config file
    if args.command in ["term", "run", "upload", "basic"]:
        if args.config:
            print(f"[{SCRIPT_FILE}] Using device config in {args.config}")
        if args.key:
            host, _, port_str = args.device.rpartition(":")
            if host and port_str.isdigit():
                port_num = int(port_str)
            else:
                host = args.device
                port_num = 23
            print(f"[{SCRIPT_FILE}] Connecting to {host}:{port_num}")
            transport = TelnetDevice(host, port_num, args.key)
        else:
            print(f"[{SCRIPT_FILE}] Opening device {args.device}")
            transport = SerialDevice(args.device)
        console = Console(transport)
        console.send_break()
        if args.workdir:
            console.command(f"CD {console.quote('/' + args.workdir)}")

    if args.command == "term":
        code_page = console.code_page()
        console.terminal(code_page)

    if args.command == "run":
        if args.term:
            code_page = console.code_page()
        print(f"[{SCRIPT_FILE}] Reading ROM {args.filename[0]}")
        rom = ROM()
        rom.add_rom_file(args.filename[0])
        print(f"[{SCRIPT_FILE}] Uploading ROM")
        with open(args.filename[0], "rb") as f:
            timed_upload(console, f, os.path.basename(args.filename[0]))
        print(f"[{SCRIPT_FILE}] Loading ROM")
        rom_args = args.rom_args
        if rom_args and rom_args[0] == "--":  # REMAINDER keeps a leading "--"
            rom_args = rom_args[1:]
        if not rom_args:
            rom_args = config_rom_args()
        console.load(os.path.basename(args.filename[0]), rom_args)
        if args.term:
            console.terminal(code_page)

    if args.command == "upload":
        for file in args.filename:
            print(f"[{SCRIPT_FILE}] Uploading {file}")
            with open(file, "rb") as f:
                if len(args.filename) == 1 and args.out != None:
                    dest = args.out
                else:
                    dest = os.path.basename(file)
                timed_upload(console, f, dest)

    if args.command == "basic":
        code_page = console.code_page()
        print(f"[{SCRIPT_FILE}] Starting BASIC")
        console.serial.write(b"BASIC\r")
        console.wait_for_prompt("READY\r\n")
        print(f"[{SCRIPT_FILE}] Uploading program")
        with open(args.filename[0], "r", encoding="utf-8") as f:
            for line_num, line in enumerate(f):
                # Wait the perfect amount of time it takes to parse the line
                # by waiting for a character to echo, then deleting it.
                console.serial.write(b"0")
                echo = console.serial.read(1)
                console.serial.write(b"\b")
                if echo != b"0":
                    msg = console.serial.read_until(b"\r\n").decode("ascii").strip()
                    raise RuntimeError(f"Line {line_num}: {msg}")
                console.serial.write(line.encode(code_page) + b"\r")
                console.serial.read_until(b"\r\n")
        print(f"[{os.path.basename(__file__)}] Running program")
        console.serial.write(b"RUN\r")
        if args.term:
            console.terminal(code_page)

    if args.command == "create":
        memory = re.fullmatch(r"(X?RAM)\((.+)\)", args.address or "")
        if memory:
            form, name = memory.groups()
            try:
                value = ROM.parse_int(name)
                shown = args.address
            except ValueError:
                if not args.sym:
                    raise RuntimeError(
                        f"{args.address}: {name} is not a number, and the ROM has no .sym file"
                    )
                try:
                    value = Symbols(args.sym)[name]
                except (KeyError, ValueError) as e:
                    raise RuntimeError(f"{args.address}: {args.sym}: {e.args[0]}")
                shown = f"{args.address}: {name} is {Symbols.text(value)}, which"
            end = 0xFFFF if form == "RAM" else 0x1FFFF
            if not 0 <= value <= end:
                raise RuntimeError(f"{shown} is outside 0x0000-0x{end:X}")
            args.address = value | 0x10000 if form == "XRAM" else value
        else:
            args.address = str_to_address_or_name(args.address)
        args.nmi = str_to_address(parser, args.nmi, "-n/--nmi")
        args.reset = str_to_address(parser, args.reset, "-r/--reset")
        args.irq = str_to_address(parser, args.irq, "-i/--irq")
        print(f"[{os.path.basename(__file__)}] Creating {args.out}")
        rom = ROM(args.replace)
        if args.address is None:
            for vec_value, vec_flag in (
                (args.nmi, "-n/--nmi"),
                (args.reset, "-r/--reset"),
                (args.irq, "-i/--irq"),
            ):
                if vec_value is True:
                    parser.error(
                        f"argument {vec_flag}: 'file' requires a binary asset (-a)"
                    )
            if args.nmi is not None:
                rom.add_nmi_vector(args.nmi)
            if args.reset is not None:
                rom.add_reset_vector(args.reset)
            if args.irq is not None:
                rom.add_irq_vector(args.irq)
            extras_start = 0
        else:
            print(
                f"[{os.path.basename(__file__)}] Adding binary asset {args.filename[0]}"
            )
            if isinstance(args.address, str):
                with open(args.filename[0], "rb") as f:
                    rom.add_asset(args.address, f.read())
            else:
                rom.add_binary_file(
                    args.filename[0],
                    data=args.address,
                    nmi=args.nmi,
                    reset=args.reset,
                    irq=args.irq,
                )
            extras_start = 1
        for file in args.filename[extras_start:]:
            print(f"[{os.path.basename(__file__)}] Adding ROM asset {file}")
            rom.add_rom_file(file)
        rom.write(args.out)

    if args.command == "sym":
        errors = Symbols.build(
            args.filename[0],
            args.out,
            args.commands,
            args.objects,
            args.work,
            args.align,
            args.root,
        )
        # Raw lines, without the [rp6502.py] prefix, so IDEs read file:line.
        for line in errors:
            print(line, file=sys.stderr)
        if errors:
            sys.exit(1)


# This file may be included or run like a program.
if __name__ == "__main__":
    # VSCode SIGKILLs the terminal while in raw mode, return to cooked mode.
    if "tty" in globals() and sys.stdin.isatty():
        os.system("stty sane")
    try:
        exec_args()
    except Exception as e:
        # Exceptions to show in VS Code output instead of Python debugger.
        if not isinstance(
            e,
            (
                ROMException,
                FileNotFoundError,
                TimeoutError,
                socket.timeout,
                RuntimeError,
                ConnectionError,
                socket.gaierror,
            ),
        ):
            raise
        # Unresolved variable substitutions like ${command:cmake.launchTargetPath}.
        if re.search(r"\$\{[^}]*\}", str(e)):
            print(f"[{SCRIPT_FILE}] Check build for failures", file=sys.stderr)
        print(f"[{SCRIPT_FILE}] {e}", file=sys.stderr)
        os._exit(1)  # Special exit without raising debugger.
