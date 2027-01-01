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
import contextlib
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
    MEMORY = 0x80006502  # of .rp6.memory, a kind for the use of programs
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
        """Adds .rp6.memory, which says of each section what the ELF
        standard has no place for. A row is six 32-bit words: the index of the
        section; its memory, 0 for RAM and 1 for XRAM; the names of the overlay
        and of the region that it is in, 0 without; and where the unit in .debug_info and the CIE in .debug_frame
        are that are about this overlay alone, 0xFFFFFFFF without. Call it
        before add_symbols(), which adds the Strings."""
        data = b"".join(
            struct.pack("<6I", section, memory, *(strings.add(n) if n else 0 for n in names), *offsets)
            for section, memory, names, offsets in rows
        )
        self.add(".rp6.memory", data, kind=Elf.MEMORY, link=len(self.sections) + 2, align=4, entry=24)

    def add_overlays(self, rows, strings):
        """Adds .rp6.overlays, which says of each overlay and each region
        of the program what .rp6.memory, a row for each section, has no
        place for. A record is thirteen 32-bit words, and one that is in
        another comes after it:

         0  what it is: 0 an overlay, 1 a region
         1  its name with those of the overlays around it, as dialect5.sound.
            The rows of .rp6.memory that name it have the same number here.
         2  the record of the overlay that it is in, the innermost one,
            0xFFFFFFFF without
         3  the record of the region that it is in: of an overlay, the one
            that it takes its turn in, and of a region, the one around it;
            0xFFFFFFFF without
         4  its first address
         5  the address after its last
         6  bits: 1 its addresses are in XRAM; 2 the ROM loads it with the
            program, so it is there at the start; 4 words 7 and 8 say when it is
            there; 8 that is while the byte equals word 8, and without this
            bit while the byte is not zero; 16 its bytes wait in the asset of
            word 9; 32 they wait in the section of word 9; 64 that section
            is in XRAM; 128 it came with the place of word 12, and its bytes
            are where the bytes of that are; 256 that place is a region, and
            without this bit a segment; 512 the byte of word 7 is in XRAM
         7  the address of the byte that tells whether it is there
         8  the value of that byte
         9  where its bytes wait until the program loads them: the name of an
            asset, or the index of a section
        10  where they begin in that
        11  how many they are
        12  the name of the segment or the region that it came with, written
            as word 1 is: a segment's is the name of its section

        Bit 2 is set if the overlay and every overlay around it came with
        something, which then is always there.

        A dict for each gives name, region (whether it is one), overlay and
        holder (indexes or None), start, end, xram, and for some at_start,
        loaded (the address, $10000 up in XRAM, and the value or None), waits (the name or
        the index, whether in XRAM or None for an asset, the offset and the
        count) and with (the name, and whether it is a region). Call it
        right before add_memory()."""
        data = b""
        for row in rows:
            bits = row["xram"] | 2 * row.get("at_start", False)
            at, value = row.get("loaded") or (0, None)
            bits |= 4 * ("loaded" in row) | 8 * (value is not None) | 512 * (at > 0xFFFF)
            place, xram, offset, count = row.get("waits") or (0, None, 0, 0)
            if row.get("waits"):
                bits |= 16 if xram is None else 32 | 64 * xram
                place = strings.add(place) if xram is None else place
            came, region = row.get("with") or (None, False)
            bits |= 128 * (came is not None) | 256 * region
            links = [0xFFFFFFFF if row[word] is None else row[word] for word in ("overlay", "holder")]
            data += struct.pack("<13I", row["region"], strings.add(row["name"]), *links, row["start"], row["end"], bits,
                                at & 0xFFFF, value or 0, place, offset, count, strings.add(came) if came else 0)  # fmt: skip
        self.add(".rp6.overlays", data, kind=Elf.MEMORY, link=len(self.sections) + 3, info=len(rows), align=4, entry=52)

    def overlays(self):
        """The records of .rp6.overlays as add_overlays() takes them."""
        table = self.section(".rp6.overlays")
        rows = []
        for kind, name, overlay, holder, start, end, bits, at, value, place, offset, count, came in struct.iter_unpack(
                "<13I", table.data if table else b""):
            strings = self.sections[table.link].data
            row = dict(name=Elf._string(strings, name), region=bool(kind), overlay=None if overlay == 0xFFFFFFFF else overlay,
                       holder=None if holder == 0xFFFFFFFF else holder, start=start, end=end, xram=bool(bits & 1))  # fmt: skip
            if not kind:
                row["at_start"] = bool(bits & 2)
            if bits & 4:
                row["loaded"] = at + 0x10000 * bool(bits & 512), value if bits & 8 else None
            if bits & 16:
                row["waits"] = Elf._string(strings, place), None, offset, count
            elif bits & 32:
                row["waits"] = place, bool(bits & 64), offset, count
            if bits & 128:
                row["with"] = Elf._string(strings, came), bool(bits & 256)
            rows.append(row)
        return rows

    def memory(self):
        """The rows of .rp6.memory, with the names of the overlay and of the
        region as text or None."""
        table = self.section(".rp6.memory")
        rows = []
        for home, memory, overlay, region, *places in struct.iter_unpack("<6I", table.data if table else b""):
            strings = self.sections[table.link].data
            names = (Elf._string(strings, n) if n else None for n in (overlay, region))
            rows.append((home, memory, *names, *places))
        return rows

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
    TAGS = dict(array_type=0x01, formal_parameter=0x05, label=0x0A, member=0x0D, compile_unit=0x11, structure_type=0x13,
                union_type=0x17, subrange_type=0x21, base_type=0x24, constant=0x27, subprogram=0x2E,
                variable=0x34, enumeration_type=0x04, pointer_type=0x0F, typedef=0x16, const_type=0x26,
                volatile_type=0x35, restrict_type=0x37, enumerator=0x28)  # fmt: skip
    ATTRIBUTES = dict(location=0x02, name=0x03, byte_size=0x0B, stmt_list=0x10, low_pc=0x11, high_pc=0x12,
                      language=0x13, comp_dir=0x1B, const_value=0x1C, producer=0x25, count=0x37, upper_bound=0x2F, declaration=0x3C,
                      specification=0x47,
                      data_member_location=0x38, bit_size=0x0D, data_bit_offset=0x6B, decl_file=0x3A, decl_line=0x3B, encoding=0x3E,
                      external=0x3F, frame_base=0x40, address_class=0x33, type=0x49, ranges=0x55)  # fmt: skip
    ADDR, DATA2, DATA4, DATA8, STRING, UDATA, SDATA = 0x01, 0x05, 0x06, 0x07, 0x08, 0x0F, 0x0D
    REF4, SEC_OFFSET, EXPRLOC, FLAG_PRESENT = 0x13, 0x17, 0x18, 0x19
    UNSIGNED = 0x07  # an encoding of a base type
    # Operations of an expression, and the operands of all that have some: the
    # bytes of a number, "u" and "s" for a LEB128, and "b" for a block.
    OP_ADDR, OP_PLUS_UCONST, OP_PIECE, OP_ADDRX = 0x03, 0x23, 0x93, 0xA1
    OPERANDS = {0x03: "4", 0x08: "1", 0x09: "1", 0x0A: "2", 0x0B: "2", 0x0C: "4", 0x0D: "4", 0x0E: "8", 0x0F: "8",
                0x10: "u", 0x11: "s", 0x15: "1", 0x23: "u", 0x28: "2", 0x2F: "2", **dict.fromkeys(range(0x70, 0x90), "s"),
                0x90: "u", 0x91: "s", 0x92: "us", 0x93: "u", 0x94: "1", 0x95: "1", 0x98: "2", 0x99: "4", 0x9A: "4",
                0x9D: "uu", 0x9E: "b", 0xA0: "4s", 0xA1: "u", 0xA2: "u", 0xA3: "b", 0xA4: "u1", 0xA5: "uu", 0xA6: "1u",
                0xA7: "1u", 0xA8: "u", 0xA9: "u"}  # fmt: skip
    C89 = 0x01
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
            self.types = {}
            self.lines = []
            self.files = []  # those that define something, with code or without
            self.at = None  # where it is in .debug_info, once it is written

        def file_names(self):
            """The files of the line number program, each at its number:
            first that of the unit, then those of the lines as they come,
            then the others."""
            used = (file for rows, _ in self.lines for _, file, _ in rows)
            return [*dict.fromkeys(filter(None, [self.attributes.get("name"), *used, *self.files]))]

        def number(self, size, each=None):
            """The type of an unsigned number, or of an array of them for a
            size that no number has. each is the size of an element."""
            if each not in (1, 2, 4) or size % each:
                each = size if size in (1, 2, 4) and not each else 1
            if each not in self.types:
                self.types[each] = self.add("base_type", name=f"uint{each * 8}", encoding=Dwarf.UNSIGNED, byte_size=each)
            return self.types[each] if size == each else self.array(self.types[each], size // each)

        def array(self, of, count):
            if (of, count) not in self.types:
                self.types[of, count] = array = self.add("array_type", type=of)
                array.add("subrange_type", count=count)
            return self.types[of, count]

    @staticmethod
    def file_name(path, directory):
        """How a unit of a directory names a file: from that directory, with
        /, when the file is in it, and else the whole path."""
        path = os.path.abspath(os.path.join(directory, path))
        try:
            inside = os.path.relpath(path, directory)
        except ValueError:  # on another drive
            return path
        return path if inside.split(os.sep)[0] == os.pardir else inside.replace(os.sep, "/")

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
    def read_leb(data, at, signed=False):
        """A LEB128 number, and where the next thing is."""
        value = shift = 0
        while True:
            byte = data[at]
            at += 1
            value |= (byte & 0x7F) << shift
            shift += 7
            if byte < 0x80:
                return value - (1 << shift) if signed and byte & 0x40 else value, at

    @staticmethod
    def operations(expression):
        """Each operation of an expression: its number, its first operand or
        None, and its bytes."""
        at = 0
        while at < len(expression):
            start, op, operands = at, expression[at], []
            at += 1
            for kind in Dwarf.OPERANDS.get(op, ""):
                if kind in "usb":
                    value, at = Dwarf.read_leb(expression, at, kind == "s")
                    at += value if kind == "b" else 0
                else:
                    value = int.from_bytes(expression[at : at + int(kind)], "little")
                    at += int(kind)
                operands.append(value)
            yield op, operands[0] if operands else None, expression[start:at]

    @staticmethod
    def pieces(location, gone=None):
        """Where a variable is: (offset, size, address) for each piece of it,
        with None for the address of one that is not in memory or whose value
        is computed. None for a variable that is not in the program. gone is
        the address that the linker gives to what it left out."""
        pieces, offset, steps, left = [], 0, [], False
        # Without DW_OP_piece it is one place for all of the variable.
        for op, operand, _ in (*Dwarf.operations(location), (None, 1 << 32, None)):
            if op not in (Dwarf.OP_PIECE, None):
                steps.append((op, operand))
                continue
            address = None
            if steps and steps[0] != (Dwarf.OP_ADDR, gone):
                left = True
                if [step for step, _ in steps] in ([Dwarf.OP_ADDR], [Dwarf.OP_ADDR, Dwarf.OP_PLUS_UCONST]):
                    address = sum(number for _, number in steps)
            if steps or op:
                pieces.append((offset, operand, address))
            offset, steps = offset + operand, []
        return pieces if left else None

    @staticmethod
    def place(pieces, start, size):
        """The address of a part of a variable, or None if its bytes are not
        all in memory, one after the other."""
        base, end = None, start + (size or 1)
        for offset, length, address in pieces or []:
            if offset < end and start < offset + length:
                if address is None or base not in (None, address - offset):
                    return None
                base, reached = address - offset, offset + length
        return None if base is None or reached < end else base + start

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
        files = unit.file_names()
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
        # A path, and the directory that it is from: always the first, that
        # of the unit. A path that is not in it is whole, and a reader joins
        # no directory to it. File 0 is that of the unit.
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

    @staticmethod
    def read(elf):
        """The units of an Elf, each with where it is in .debug_info. The
        attributes of a Die that this file has no name for are left out."""
        info = elf.section(".debug_info")
        if not info:
            return []
        parts = {name: getattr(elf.section(name), "data", b"") for name in
                 (".debug_abbrev", ".debug_str", ".debug_line_str", ".debug_str_offsets", ".debug_addr")}  # fmt: skip
        tags = {number: name for name, number in Dwarf.TAGS.items()}
        names = {number: name for name, number in Dwarf.ATTRIBUTES.items()}
        data, at = info.data, 0

        def fixed(size):
            nonlocal at
            at += size
            return int.from_bytes(data[at - size : at], "little")

        def leb(signed=False):
            nonlocal at
            value, at = Dwarf.read_leb(data, at, signed)
            return value

        def abbrevs(start):
            table, text = {}, parts[".debug_abbrev"]
            while True:
                code, start = Dwarf.read_leb(text, start)
                if not code:
                    return table
                tag, start = Dwarf.read_leb(text, start)
                children, start = text[start], start + 1
                pairs = []
                while True:
                    name, start = Dwarf.read_leb(text, start)
                    form, start = Dwarf.read_leb(text, start)
                    value = None
                    if form == 0x21:  # DW_FORM_implicit_const
                        value, start = Dwarf.read_leb(text, start, True)
                    if not name:
                        break
                    pairs.append((name, form, value))
                table[code] = tag, children, pairs

        def value(form, given, base):
            nonlocal at
            if form in (0x0B, 0x0C, 0x11):  # data1, flag, ref1
                return fixed(1)
            if form in (0x05, 0x12):  # data2, ref2
                return fixed(2)
            if form in (0x01, 0x06, 0x10, 0x13, 0x17):  # addr, data4, ref_addr, ref4, sec_offset
                return fixed(4)
            if form in (0x07, 0x14, 0x20):  # data8, ref8, ref_sig8
                return fixed(8)
            if form == 0x1E:  # data16
                return fixed(16)
            if form == 0x0D:  # sdata
                return leb(True)
            if form in (0x0F, 0x15, 0x22, 0x23):  # udata, ref_udata, loclistx, rnglistx
                return leb()
            if form == 0x19:  # flag_present
                return True
            if form == 0x21:
                return given
            if form == 0x08:  # string
                text = Elf._string(data, at)
                at = data.index(b"\0", at) + 1
                return text
            if form in (0x0E, 0x1F):  # strp, line_strp
                return Elf._string(parts[".debug_str" if form == 0x0E else ".debug_line_str"], fixed(4))
            if form in (0x1A, 0x25, 0x26, 0x27, 0x28):  # strx
                index = leb() if form == 0x1A else fixed(form - 0x24)
                offset = struct.unpack_from("<I", parts[".debug_str_offsets"], base["strings"] + 4 * index)[0]
                return Elf._string(parts[".debug_str"], offset)
            if form in (0x1B, 0x29, 0x2A, 0x2B, 0x2C):  # addrx
                return address(leb() if form == 0x1B else fixed(form - 0x28), base)
            if form in (0x18, 0x09, 0x0A, 0x03, 0x04):  # exprloc, block
                size = leb() if form in (0x18, 0x09) else fixed({0x0A: 1, 0x03: 2, 0x04: 4}[form])
                at += size
                return data[at - size : at]
            raise ValueError(f"DWARF form {form:#x}")

        def address(index, base):
            return struct.unpack_from("<I", parts[".debug_addr"], base["addresses"] + 4 * index)[0]

        units, dies = [], {}  # each Die by where it is
        while at < len(data):
            start = at
            end = at + 4 + fixed(4)
            version, kind, _, table = fixed(2), fixed(1), fixed(1), fixed(4)
            if version != 5 or kind != 1:
                at = end
                continue
            table = abbrevs(table)
            base = {"strings": 8, "addresses": 8}
            stack, root = [], None
            while at < end:
                offset = at
                code = leb()
                if not code:
                    stack.pop()
                    if not stack:
                        break
                    continue
                tag, children, pairs = table[code]
                # The bases of a unit can come after what needs them.
                if root is None:
                    keep = at
                    for name, form, given in pairs:
                        if name in (0x72, 0x73):
                            base["strings" if name == 0x72 else "addresses"] = value(form, given, base)
                        else:
                            value(form, given, base)
                    at = keep
                die = Dwarf.Die(tags.get(tag, tag))
                for name, form, given in pairs:
                    found = value(form, given, base)
                    if name in names:
                        if names[name] == "type" and form != 0x10:
                            found += start  # from the start of the unit
                        elif names[name] == "location" and isinstance(found, bytes):
                            # The address of a DW_OP_addrx is in a table.
                            found = b"".join(
                                b"\3" + struct.pack("<I", address(operand, base)) if op == Dwarf.OP_ADDRX else code
                                for op, operand, code in Dwarf.operations(found)
                            )
                        die.attributes[names[name]] = found
                dies[offset] = die
                if stack:
                    stack[-1].children.append(die)
                if root is None:
                    root, die.at = die, start
                if children:
                    stack.append(die)
                elif not stack:
                    break
            units.append(root)
            at = end
        for die in dies.values():
            if "type" in die.attributes:
                die.attributes["type"] = dies.get(die.attributes["type"])
        return units

    @staticmethod
    def plain(die):
        """A type without its typedefs and qualifiers."""
        while die and die.tag in ("typedef", "const_type", "volatile_type", "restrict_type"):
            die = die.attributes.get("type")
        return die

    @staticmethod
    def member(die, name):
        """The member of a struct with a name, and its offset in bits, or None.
        The members of one without a name count as those of the struct."""
        for part in die.children if die else ():
            if part.tag != "member":
                continue
            have = part.attributes
            offset = have.get("data_bit_offset", 8 * have.get("data_member_location", 0))
            if have.get("name") == name:
                return part, offset
            inner = None if "name" in have else Dwarf.member(Dwarf.plain(have.get("type")), name)
            if inner:
                return inner[0], offset + inner[1]
        return None

    @staticmethod
    def measure(die):
        """The size and the count of a type: the count only of an array."""
        die = Dwarf.plain(die)
        if not die:
            return None, None
        if die.tag != "array_type":
            size = die.attributes.get("byte_size")
            return (2 if size is None and die.tag == "pointer_type" else size), None
        size, _ = Dwarf.measure(die.attributes.get("type"))
        counts = []
        for part in die.children:
            count = part.attributes.get("count")
            if count is None and "upper_bound" in part.attributes:
                count = part.attributes["upper_bound"] + 1
            counts.append(count)
        if not counts or None in counts or size is None:
            return None, None
        for count in counts:
            size *= count
        return size, counts[0]

    def add_constants(self, defines, root):
        """Adds the #defines of C: for each name its value by source. What
        means the same in all of them is in a unit without a name, and the
        rest in one for each source. root is what the paths are from."""
        units = {}
        for name, values in sorted(defines.items()):
            if len(set(values.values())) == 1:
                values = {None: next(iter(values.values()))}
            for source, value in values.items():
                if source not in units:
                    file = source and Dwarf.file_name(source, root).replace(os.sep, "/")
                    units[source] = self.unit(file, root, "rp6502.py", Dwarf.C89)
                if -(1 << 63) <= value < 1 << 63:
                    units[source].add("constant", name=name, const_value=value)

    def add_to(self, elf):
        """Adds all units to an Elf."""
        abbrevs = elf.section(".debug_abbrev")
        abbrevs = abbrevs.size if abbrevs else 0
        for unit in self.units:
            if unit.lines or unit.files:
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


class Cc65:
    """Turns the .dbg file of a cc65 program into an Elf. cc65 tells no types
    and describes no stack, so a variable is an unsigned number of its size.
    The C stack of cc65 is as the soft stack of llvm-mos: its pointer c_sp has
    the name of that one, RS0, in the pair __rc0 and __rc1."""

    def __init__(self, path, sizes, root):
        """sizes has, by name, a dict of the (size, count) of the variables of
        C by source."""
        self.records = collections.defaultdict(dict)
        with open(path, errors="replace") as f:
            for line in f:
                kind, _, rest = line.partition("\t")
                fields = {k: v.strip('"') for k, v in re.findall(r'(\w+)=("[^"]*"|[^,\n]*)', rest)}
                if "id" in fields:
                    self.records[kind][int(fields["id"])] = fields
        # By the name that a unit has for its source.
        self.sizes = {
            name: {Dwarf.file_name(source, root).replace(os.sep, "/"): size for source, size in by.items()}
            for name, by in sizes.items()
        }
        self.elf = Elf()
        self.dwarf = Dwarf()
        self.root = root
        self.homes = {}  # the index of the section of each seg
        self.add_sections(os.path.dirname(path))
        self.sources = self.find_sources()
        self.units = {}  # by source
        self.strings, self.symbols = Strings(), []
        self.declared = []  # a Die and the sym that it describes
        self.add_names()
        for source, runs in self.lines().items():
            self.unit(source).lines = runs
        self.add_declarations()

    def write_to(self):
        """Adds what the units have, and returns the Elf."""
        self.dwarf.add_to(self.elf)
        self.elf.add_symbols(self.symbols, self.strings)
        return self.elf

    @staticmethod
    def ids(fields, key):
        return [int(i) for i in fields.get(key, "").split("+") if i]

    def add_sections(self, folder):
        for id, seg in self.records["seg"].items():
            start, size = int(seg["start"], 0), int(seg["size"], 0)
            if not size:
                continue
            code = any(k in seg["name"] for k in ("CODE", "STARTUP", "ONCE", "INIT"))
            flags = Elf.ALLOC | (Elf.EXEC if code else Elf.WRITE if seg.get("type") == "rw" else 0)
            fields = {"flags": flags | Elf.ZEROPAGE * (start + size <= 0x100), "addr": start}
            data = None
            if "oname" in seg:
                try:
                    with open(os.path.join(folder, os.path.basename(seg["oname"])), "rb") as f:
                        f.seek(int(seg["ooffs"]))
                        data = f.read(size)
                except OSError:
                    pass
            if data is None or len(data) < size:
                fields.update(size=size, kind=Elf.NOBITS)
                data = None
            self.homes[id] = self.elf.add(seg["name"], data, **fields)

    def span(self, id):
        """The start and the end of a span."""
        span = self.records["span"][id]
        start = int(self.records["seg"][int(span["seg"])]["start"], 0) + int(span["start"])
        return start, start + int(span["size"])

    def find_sources(self):
        """The source of each mod, or None for one of a library. A mod of C
        also has the assembly that cc65 made, which nobody wants to see."""
        files, sources = self.records["file"], {}
        for id, mod in self.records["mod"].items():
            sources[id] = None if "lib" in mod else self.path(files[int(mod["file"])])
        for line in self.records["line"].values():
            file = files[int(line["file"])]
            if line.get("type") == "1" and not file["name"].endswith(".h"):
                for id in self.ids(file, "mod"):
                    if sources[id]:
                        sources[id] = self.path(file)
        return sources

    def path(self, file):
        """The path of a file from the project folder, with /."""
        path = os.path.realpath(os.path.join(self.root, file["name"]))
        return Dwarf.file_name(path, self.root).replace(os.sep, "/")

    def unit(self, source):
        if source not in self.units:
            language = Dwarf.C89 if (source or "").endswith(".c") else Dwarf.ASSEMBLER
            self.units[source] = self.dwarf.unit(source, self.root, "cc65", language)
        return self.units[source]

    def source(self, record):
        """The source that a sym or a csym is in."""
        return self.sources.get(int(self.records["scope"][int(record["scope"])]["mod"]))

    def defined(self, sym):
        """The path and the line that define a sym of assembly, or None. Of
        C, cc65 tells only the line of the assembly that it made, and no
        source of a library is here to show."""
        source = self.source(sym)
        if source and not source.endswith(".c"):
            for id in self.ids(sym, "def"):
                line = self.records["line"].get(id, {})
                if line.get("type", "0") == "0" and int(line.get("line", 0)):
                    return self.path(self.records["file"][int(line["file"])]), int(line["line"])
        return None

    def add_declarations(self):
        """Tells of each Die the file and the line that define it. The file
        is a number in the files of the lines of its unit, and one that has
        no code gets its number after those."""
        names = {}  # the files of each unit, once one is added to them
        for die, sym in self.declared:
            place = self.defined(sym)
            if place:
                unit = self.unit(self.source(sym))
                if place[0] not in unit.files:
                    unit.files.append(place[0])
                    names[id(unit)] = unit.file_names()
                die.attributes.update(decl_file=names[id(unit)].index(place[0]), decl_line=place[1])

    def lines(self):
        """The runs of code by source, as Dwarf.Unit has them. The lines of C
        count, and those of assembly in a module that has no C."""
        files, rows = self.records["file"], []
        for line in self.records["line"].values():
            file, kind = files[int(line["file"])], line.get("type", "0")
            for source in {self.sources[id] for id in self.ids(file, "mod")} - {None}:
                if kind == "1" or kind == "0" and not source.endswith(".c"):
                    rows += [(*self.span(id), self.path(file), int(line["line"]), source) for id in self.ids(line, "span")]
        # A header is in more than one mod, and its lines are the same in each.
        rows = [row for row in dict.fromkeys(sorted(rows)) if row[0] < row[1]]
        runs = collections.defaultdict(list)
        for i, (start, end, path, line, source) in enumerate(rows):
            if i + 1 < len(rows):
                end = min(end, rows[i + 1][0])
            if start >= end:
                continue
            found = runs[source]
            if not found or found[-1][1] != start:
                found.append([[], end])
            if not found[-1][0] or found[-1][0][-1][1:] != (path, line):
                found[-1][0].append((start, path, line))
            found[-1][1] = end
        return runs

    def add_names(self):
        syms = self.records["sym"]
        labels = {}  # the addresses of the labels of each seg
        for sym in syms.values():
            if sym.get("type") == "lab" and "seg" in sym:
                labels.setdefault(int(sym["seg"]), set()).add(int(sym["val"], 0))
        labels = {seg: sorted(found) for seg, found in labels.items()}
        routines = {int(scope["sym"]): scope for scope in self.records["scope"].values()
                    if scope.get("type") == "scope" and "sym" in scope}  # fmt: skip
        parts = collections.defaultdict(list)  # the autos and the statics of each scope
        for csym in self.records["csym"].values():
            if csym.get("sc") == "auto" or csym.get("sc") == "static" and int(csym.get("sym", 0)) not in routines:
                parts[int(csym["scope"])].append(csym)
        of_c = {sym["name"][1:] for sym in syms.values() if sym["name"][:1] == "_" and sym.get("type") == "lab"}
        for id, sym in syms.items():
            name = sym["name"]
            if name in of_c and name[:1] != "_":
                continue  # the runtime's own, as exit beside the _exit that C calls
            if sym.get("type") == "imp" or "val" not in sym or name.startswith("@"):
                continue
            value = int(sym["val"], 0)
            seg = int(sym["seg"]) if "seg" in sym else None
            home = self.homes.get(seg, Elf.ABSOLUTE)
            size, kind = int(sym.get("size", 0)), None
            c_name = name[1:] if len(name) > 1 and name[0] == "_" else None
            if id in routines:
                kind = "function"
                self.add_routine(c_name or name, value, size, routines[id], parts, labels)
            elif sym.get("type") == "lab" and self.elf.sections[home % 0xFFF1].flags & Elf.EXEC:
                kind = "function" if c_name else None
                if self.defined(sym):
                    die = self.unit(self.source(sym)).add("label", name=c_name or name, low_pc=(Dwarf.ADDR, value))
                    self.declared.append((die, sym))
            elif sym.get("type") == "lab" and c_name and re.match("[A-Za-z]", c_name):
                kind = "object"
                size = self.add_variable(c_name, value, size, seg, labels, sym)
            elif name == "c_sp":
                self.symbols += [Elf.Symbol(f"__rc{i}", value + i, 0, None, Elf.ABSOLUTE) for i in (0, 1)]
            elif sym.get("type") == "lab" and seg is not None and self.defined(sym):
                # A place of assembly that C has no name for.
                size = self.add_variable(name, value, size, seg, labels, sym)
            for text in (name, c_name):
                if text:
                    self.strings.add(text)
                    self.symbols.append(Elf.Symbol(text, value, size, kind, home))

    def add_variable(self, name, value, size, seg, labels, sym):
        """The size is what C says, or else the room up to the next label."""
        unit = self.unit(self.source(sym))
        known, count = self.sizes.get(name, {}).get(self.source(sym), (None, None))
        size = known or size or self.room(value, seg, labels)
        if size:
            if known and not count and size not in (1, 2, 4):
                form = unit.add("structure_type", byte_size=size)  # nothing tells what is in it
            else:
                form = unit.array(unit.number(size // count), count) if count else unit.number(size)
            die = unit.add("variable", name=name, type=form, external=True,
                           location=b"\x03" + value.to_bytes(4, "little"))  # fmt: skip
            self.declared.append((die, sym))
        return size

    def room(self, value, seg, labels):
        """How far it is from a label to the next one, or the end of its seg."""
        section = self.records["seg"][seg]
        after = [a for a in labels[seg] if a > value]
        return (after[0] if after else int(section["start"], 0) + int(section["size"], 0)) - value

    def add_routine(self, name, start, size, scope, parts, labels):
        unit = self.unit(self.source(self.records["sym"][int(scope["sym"])]))
        autos = [(csym["name"], int(csym["offs"]) if "offs" in csym else None)
                 for csym in parts[int(scope["id"])] if csym["sc"] == "auto"]  # fmt: skip
        room = max([0, *(-offset for _, offset in autos if offset is not None)])
        # Where c_sp was at the start: it is lower by the room of the autos.
        base = b"\x92\x80\x80\x0c" + Dwarf.sleb(room)
        die = unit.add("subprogram", name=name, external=True, low_pc=(Dwarf.ADDR, start),
                            high_pc=(Dwarf.DATA4, size), frame_base=base)  # fmt: skip
        self.declared.append((die, self.records["sym"][int(scope["sym"])]))
        places = sorted({offset for _, offset in autos if offset is not None} | {0})
        for auto, offset in autos:
            # A parameter in a register has no place, and the leftmost one on
            # the stack has nothing after it that tells its size.
            above = [p for p in places if offset is not None and p > offset]
            width = above[0] - offset if above else 2
            die.add("variable" if offset is not None and offset < 0 else "formal_parameter", name=auto,
                    type=unit.number(width),
                    location=None if offset is None else b"\x91" + Dwarf.sleb(offset))  # fmt: skip
        for csym in parts[int(scope["id"])]:
            sym = self.records["sym"].get(int(csym.get("sym", -1)), {}) if csym["sc"] == "static" else {}
            if "seg" in sym:
                value = int(sym["val"], 0)
                die.add("variable", name=csym["name"], location=b"\x03" + value.to_bytes(4, "little"),
                        type=unit.number(int(sym.get("size", 0)) or self.room(value, int(sym["seg"]), labels)))  # fmt: skip


class Symbols(dict):
    """The names of a program, from its ELF file. A name can have more than
    one Line: a #define and an address, or one for each source file. The dict
    holds each name whose Lines agree on one value. A missing file gives an
    empty table.

    A lookup takes a name, or a source file's path from the project folder,
    a /, and a name, as in "src/game.c/events". A path picks the Lines of
    that file. A name with no Line of its own in the file is the name of
    the whole program. A . leads to a part of a struct, as in "player.x",
    and .size is the size."""

    # kind is "define" or "address". value is None for a variable that is not
    # in the program or not in one place, path for what is the same in every
    # source. memory is "ram", "xram", or None when nothing tells, and overlay
    # the name of one or None. pieces are those of a variable in the program,
    # as Dwarf.pieces() has them.
    Line = collections.namedtuple("Line", "name kind value size count path memory overlay type pieces")
    Line.__new__.__defaults__ = (None,) * 7

    # What each lookup reads, and why a Line does not have it.
    _FORMS = {
        "": ("value", None),
        "address": ("value", "is a #define"),
        "define": ("value", "is not a #define"),
        "sizeof": ("size", "has no size"),
        "countof": ("count", "is not an array"),
    }

    def __init__(self, path):
        """path is of an ELF file, or an Elf."""
        super().__init__()
        self.lines = {}
        self.overlays = {}  # the name of the region of each
        self.types = {}  # the structs, by name
        try:
            self._read(path if isinstance(path, Elf) else Elf.read(path))
        except FileNotFoundError:
            return
        for name in self.lines:
            try:
                self[name] = self._find("", name)
            except KeyError:
                pass

    def _read(self, elf):
        homes = {}  # the memory and the overlay of each section
        owners = {}  # the overlay of a unit
        for home, xram, overlay, region, unit, _ in elf.memory():
            homes[home] = "xram" if xram else "ram", overlay
            if overlay:
                self.overlays[overlay] = region
                owners[unit] = overlay
        units = Dwarf.read(elf)
        labels = set()  # the names that cc65 has only a place for
        of = [u.attributes.get("comp_dir") for u in units if u.attributes.get("producer") == "rp6502.py"]
        for unit in units:
            folder, path = unit.attributes.get("comp_dir", ""), unit.attributes.get("name")
            if unit.attributes.get("producer") == "rp6asm.py":
                path = None  # it is all one program
            if path:
                with contextlib.suppress(ValueError):  # on another drive
                    path = os.path.relpath(os.path.join(folder, path), of[0] if of else folder)
                path = path.replace(os.sep, "/")
            # A linker gives the address 0 to what it left out. The assembler
            # and cc65 leave nothing out, and can have something there.
            gone = None if unit.attributes.get("producer") in ("rp6asm.py", "cc65") else 0
            for die in unit.children:
                self._add_die(die, path, owners.get(unit.at), gone)
                if die.tag == "label" and unit.attributes.get("producer") == "cc65":
                    labels.add(die.attributes.get("name"))
        known = set(self.lines)
        for name, value, size, _, home in elf.symbols():
            # Link-time optimization gives a static that has the name of
            # another a number, as in hit.6. No name of C has a dot.
            name = re.sub(r"\.\d+$", "", name)
            if name not in known:
                self._add(Symbols.Line(name, "address", value, size or None, None, None, *homes.get(home, (None if home == Elf.ABSOLUTE else "ram", None))))
            elif size and name in labels:
                # Bytes among the code: the linker tells their size.
                self.lines[name] = [line._replace(size=size) if line.value == value and line.size is None else line
                                    for line in self.lines[name]]  # fmt: skip

    def _add(self, line):
        lines = self.lines.setdefault(line.name, [])
        if line not in lines:
            lines.append(line)

    def _add_die(self, die, path, overlay, gone):
        have = die.attributes
        name = have.get("name")
        if not name or "declaration" in have:
            return
        if die.tag == "constant":
            self._add(Symbols.Line(name, "define", have["const_value"], None, None, path))
        elif die.tag == "variable":
            pieces, form = Dwarf.pieces(have.get("location", b""), gone), have.get("type")
            size, count = Dwarf.measure(form)
            value = Dwarf.place(pieces, 0, size)
            memory = "xram" if have.get("address_class") == 1 else "ram"
            self._add(Symbols.Line(name, "address", value, size, count, path, memory, overlay, form, pieces))
        elif die.tag in ("subprogram", "label") and "low_pc" in have:
            memory = "xram" if have.get("address_class") == 1 else "ram"
            value = None if have["low_pc"] == gone else have["low_pc"]
            self._add(Symbols.Line(name, "address", value, None, None, path, memory, overlay))
        elif die.tag in ("structure_type", "typedef") and Dwarf.measure(die)[0]:
            self.types.setdefault(name, die)

    def _part(self, name):
        """The Lines of a name with a . that leads to a part of a struct."""
        at = name.find(".")
        while at > 0:
            owner, parts = name[:at], name[at + 1 :].split(".")
            # Of a name without the part, as a routine, the struct can have it.
            struct = [Symbols.Line(owner, "define", 0, type=self.types[owner])] if owner in self.types else []
            for lines in self.lines.get(owner, []), struct:
                found = [line for line in (self._member(line, name, parts) for line in lines) if line]
                if found:
                    return found
            if struct or owner in self.lines:
                return []
            at = name.find(".", at + 1)
        return []

    @staticmethod
    def _member(line, name, parts):
        form, offset, width = line.type, 0, None
        for i, part in enumerate(parts):
            struct = Dwarf.plain(form)
            if struct and struct.tag == "array_type":  # the first one has the names
                struct = Dwarf.plain(struct.attributes.get("type"))
            found = Dwarf.member(struct, part)
            if part == "size" and not found and i + 1 == len(parts):
                size = Dwarf.measure(form)[0]
                return size and Symbols.Line(name, "define", size, None, None, line.path)
            if not found:
                return None
            member, start = found
            form, width = member.attributes.get("type"), member.attributes.get("bit_size")
            offset += start
        size, count = Dwarf.measure(form)
        first = offset // 8
        if line.kind == "define":
            value = line.value + first
        else:  # a bit field needs only the bytes that it is in
            value = Dwarf.place(line.pieces, first, (offset + width + 7) // 8 - first if width else size)
        return line._replace(name=name, value=value, size=size, count=count, type=form)

    def _find(self, form, text):
        """The value that a lookup gives. A lookup that fails raises KeyError
        with the message that the emulator gives for it."""
        return self._look(form, text)[0]

    def _look(self, form, text):
        """The value, and the Line that it is from."""
        where, slash, name = text.rpartition("/")
        lines = self.lines.get(name) or self._part(name)
        if slash:
            own = [s for s in lines if s.path == where]
            lines = own or [s for s in lines if s.path is None] or lines[: len(lines) == 1]
        if not lines:
            raise KeyError(f"symbol '{text}' is not defined")
        field, why = Symbols._FORMS[form]
        if form:
            kind = "define" if form == "define" else "address"
            kept = [s for s in lines if s.kind == kind]
        else:
            kept = lines
        values = {getattr(s, field) for s in kept}
        # A size or a count that one Line has and another has not is
        # ambiguous, so it is refused only when no Line has it.
        if not kept or values == {None} and form in ("sizeof", "countof"):
            raise KeyError(f"'{text}' {why}")
        if len(values) == 1 and None not in values:
            return values.pop(), kept[0]
        if values == {None}:
            where = "memory as it is declared" if any(s.pieces for s in kept) else "the linked program"
            raise KeyError(f"'{text}' is not in {where}")
        paths = list(dict.fromkeys(f"{s.path}/{name}" for s in kept if s.path))
        raise KeyError(f"symbol '{text}' is ambiguous" + (": " + " ".join(paths) if paths else ""))

    def __missing__(self, name):
        return self._find("", name)

    def address(self, name):
        """The address of a variable, a function or a label."""
        return self._find("address", name)

    def define(self, name):
        """The value of a #define."""
        return self._find("define", name)

    def sizeof(self, name):
        """The size of a variable in bytes."""
        return self._find("sizeof", name)

    def countof(self, name):
        """The number of elements of an array."""
        return self._find("countof", name)

    @staticmethod
    def text(value: int) -> str:
        """A value for a message: hex from 0x0000 to 0xFFFF, else decimal."""
        return f"0x{value:04X}" if 0 <= value <= 0xFFFF else str(value)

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
        (size, count) of each variable that it defines, for cc65, the files that
        its compile reads, and an error for each struct over 65535 bytes. Only
        an array has a count."""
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
            mode = ["-fno-lto", "-ferror-limit=0", "-fno-color-diagnostics", "-MD", "-MF", dep]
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
        # The source alone, compiled, shows the variables that it defines. Only
        # cc65 is asked, as llvm-mos has their types in the ELF. cc65 puts _
        # before a C name, and a function in .proc.
        text, _ = Symbols._ask(argv, directory, stub, include, asm, [])
        objects = list(dict.fromkeys(re.findall(r"^_([A-Za-z_]\w*):", text, re.M))) if cc65 else []

        # Each macro becomes two constants: its value, and 1 if it is negative.
        # "| 0" is an error for floats and pointers. Each variable becomes its
        # size and, for an array, its count. An array, unlike a pointer, is
        # not of the type of a pointer to its first element, and that pointer
        # is a constant.
        array = "const volatile void *const _arr_{0} = &({1})[0];"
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
        sizes = {name: (found.get(("siz", i)), found.get(("cnt", i))) for i, name in enumerate(objects)}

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
        return pairs, sizes, files, errors

    @staticmethod
    def elf_symbols(path: str) -> list:
        """The (name, value, size, kind) of each symbol of the symbol table
        of a little-endian ELF32 file, such as a program llvm-mos links or a
        Picocomputer's firmware. kind is "object", "function" or None.
        Section and file symbols are left out."""
        return [symbol[:4] for symbol in Elf.read(path).symbols()]

    @staticmethod
    def _path(entry: dict, root: str, resolve) -> str:
        """The path of the source of a compile_commands.json entry from the
        project folder, with /."""
        source = resolve(os.path.join(entry["directory"], entry["file"]))
        try:
            source = os.path.relpath(source, root)
        except ValueError:  # on another drive
            pass
        return source.replace(os.sep, "/")

    @staticmethod
    def _write_elf(linked, out, defines, sizes, root):
        """Writes the ELF file for the debugger: what llvm-mos linked, or what
        cc65's .dbg says, with the values of the #defines."""
        if linked.endswith(".dbg"):
            program = Cc65(linked, sizes, root)
            program.dwarf.add_constants(defines, root)
            elf = program.write_to()
        else:
            elf = Elf.read(linked)
            info = elf.section(".debug_info")
            if not info or b"\0rp6502.py\0" not in info.data and not info.data.startswith(b"rp6502.py"):
                dwarf = Dwarf()
                dwarf.add_constants(defines, root)
                dwarf.add_to(elf)
        with open(out, "wb") as f:
            f.write(elf.to_bytes())

    @staticmethod
    def build(linked, out, commands, objects, work, aligns, root) -> list:
        """Writes the ELF file of a linked program. Returns the error lines."""
        target = os.path.splitext(os.path.basename(out))[0]
        errors = []
        patterns = []
        for regex in aligns:
            try:
                patterns.append((regex, re.compile(regex)))
            except re.error as e:
                errors.append(f'rp6502_align({target} "{regex}"): {e}')

        cc65 = linked.endswith(".dbg")
        # clang names a source as it was given, with the links in its path.
        resolve = os.path.realpath if cc65 else os.path.abspath
        root = resolve(root)
        work = os.path.abspath(work)
        os.makedirs(work, exist_ok=True)
        sources = Symbols._sources(commands, objects)
        files, reads = [], {}
        defines, sizes = {}, {}
        with concurrent.futures.ThreadPoolExecutor(len(sources) or 1) as pool:
            jobs = [
                pool.submit(Symbols._read_source, entry, flags, cc65, work, n)
                for n, (entry, flags) in enumerate(sources)
            ]
            for (entry, _), job in zip(sources, jobs):
                found, measured, read, records = job.result()
                source = Symbols._path(entry, root, resolve)
                for name, value in found:
                    defines.setdefault(name, {})[source] = value
                for name, size in measured.items():
                    sizes.setdefault(name, {})[source] = size
                files += [path for path in read if path not in files]
                reads[source] = read
                errors += [line for line in records if line not in errors]
        Symbols._write_elf(linked, out, defines, sizes, root)

        lines = Symbols(out).lines if patterns else {}
        for s in sorted((s for each in lines.values() for s in each), key=lambda s: (s.name, s.path or "")):
            regex = next((r for r, p in patterns if p.fullmatch(s.name)), None)
            if regex is None or s.value is None or (0 <= s.value <= 0xFFFF and s.value % 2 == 0):
                continue
            why = "odd" if 0 <= s.value <= 0xFFFF else "outside 0x0000-0xFFFF"
            where = None
            if s.kind == "define":
                # A path's Line is the #define that the source compiled with.
                where = Symbols._first_line(
                    reads[s.path] if s.path else files,
                    rf"\s*#\s*define\s+{re.escape(s.name)}\b",
                )
            errors.append(
                f"{where or out}: error: {s.name} is {Symbols.text(s.value)}, which is {why}; "
                f'rp6502_align({target} "{regex}")'
            )
        return errors


class ScriptError(Exception):
    """A line of a script that failed, or an emulator that did not start or
    exited with an error. reason is what the emulator says is wrong with the
    line, or empty."""

    def __init__(self, message, reason=""):
        super().__init__(message)
        self.reason = reason


# What a program did: the bytes of its stdout and stderr, and its exit code.
Ran = collections.namedtuple("Ran", "stdout stderr code")


class Emu:
    """An emulator that a test drives with the lines of a script, as
    emu("run 5"). sym is the Symbols of the program. The command is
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
        self._save, args = Emu._own_save(args)
        cmd = Emu.command("--script", "-", *args)
        self.sym = Symbols(os.path.splitext(Emu._boots(cmd[1:]))[0] + ".elf")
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
            self._ask("None")  # it has started when it answers
        except BaseException:
            self._kill()
            raise

    @staticmethod
    def _own_save(args) -> tuple:
        """The .sav for a new emulator, or None when <args> names it, and
        <args> with what the emulator needs to use it."""
        save = Emu._save_file(args)
        if save in Emu._held:
            # The test's .sav is held, so this emulator takes a new one
            # beside it: save_1.sav, then save_2.sav, and so on, deleted first
            # so SAVE: starts empty.
            Emu._beside += 1
            root, ext = os.path.splitext(save)
            save = f"{root}_{Emu._beside}{ext}"
            try:
                os.remove(save)
            except FileNotFoundError:
                pass
            args = ("--save-file", save) + args
        return save, args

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
                raise ScriptError(f"Emu() got multiple values for argument '--{name}'")
        if given_roms and argv_roms:
            raise ScriptError("Emu() got multiple values for argument 'ROM'")
        if given_rom and argv_rom:
            raise ScriptError("Emu() got multiple values for argument 'ROM arguments'")
        cmd = [Emu._program()] + given + argv
        rom_args = given_rom or argv_rom
        if rom_args:
            cmd += ["--"] + rom_args
        return cmd

    @staticmethod
    def _program() -> str:
        """The path of the emulator, $RP6502_EMU."""
        emu = os.environ.get("RP6502_EMU")
        if not emu:
            raise ScriptError("environment variable 'RP6502_EMU' is not set")
        return emu

    @staticmethod
    def _options():
        """The long options of $RP6502_EMU, as a dict of each name to whether
        it takes a value, from its --list-options. An emulator without
        --list-options is too old for these tools and raises ScriptError."""
        emu = Emu._program()
        if emu not in Emu._listed:
            try:
                result = subprocess.run([emu, "--list-options"],
                                        stdin=subprocess.DEVNULL,
                                        capture_output=True, encoding="utf-8",
                                        errors="replace")
            except OSError as e:
                raise ScriptError(f"{os.strerror(e.errno)}: '{emu}'") from None
            if result.returncode:
                raise ScriptError(f"emulator '{emu}' is too old for these tools")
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

    def __call__(self, script):
        """Sends the lines of a script and returns the answer to the last, as
        a Python value. A line that fails raises ScriptError with the file and
        the line, for a script that is written where it is called, the state
        of the machine, and the end of what the program printed. The emulator
        goes on after it."""
        caller = sys._getframe(1)
        answer = None
        for n, line in enumerate(script.split("\n"), caller.f_lineno):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            try:
                answer = self._ask(line)
            except ScriptError as e:
                message = [f"{caller.f_code.co_filename}:{n}: error: {e}"]
                if e.reason:
                    printed = self._ask("stdout[-4000:]").replace("\r\n", "\n")
                    # As escapes, or a program that clears the screen clears the error.
                    printed = re.sub(r"[\0-\x08\x0b-\x1f\x7f]", lambda c: f"\\x{ord(c[0]):02X}", printed)
                    message += [self._status(), *printed.rstrip("\n").split("\n")[-20:]]
                raise ScriptError("\n".join(message).rstrip("\n"), e.reason) from None
        return answer

    def _ask(self, line):
        """The answer to one line. The message of the ScriptError is only the
        reason."""
        try:
            self._proc.stdin.write(line + "\n")
            self._proc.stdin.flush()
            reply = self._proc.stdout.readline()
        except OSError:
            reply = ""
        if not reply:
            raise ScriptError("the emulator has exited")
        word, _, value = reply.partition(" ")
        value = json.loads(value)
        if word == "fail":
            raise ScriptError(value, value)
        return value

    def _status(self) -> str:
        """The status as the line that a script which fails prints."""
        status = self._ask("status")
        words = [f"PC=${status['pc']:04X}"]
        words += [f"{name.upper()}=${status[name]:02X}" for name in "a x y sp p op busy".split()]
        words.append(f"RESB={status['running']:d}")
        if status["exit"] is not None:
            words.append(f"EXIT={status['exit']}")
        words.append(f"SEED={status['seed']}")
        if status["memfill"] is not None:
            words.append(f"MEMFILL=${status['memfill']:02X}")
        else:
            words.append(f"MEMSEED={status['memseed']}")
        return " ".join([*words, f"ROM={status['rom'] or ''}"])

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


def run_rom(*args, input=b"", timeout=60) -> Ran:
    """Runs a program with no script, as fast as it goes, and waits for it to
    exit. <args> are as for Emu(), and <input> is the bytes of its stdin. More
    than <timeout> seconds raise ScriptError."""
    args = Emu._own_save(args)[1]
    words = Emu._split(list(args))[0] + Emu._split(sys.argv[1:])[0]
    given = Emu._names(words, Emu._options())[0]
    if "phi2" not in given:
        args = ("--phi2", "0", *args)
    if "headless" not in given:
        args = ("--headless", *args)
    try:
        ran = subprocess.run(Emu.command(*args), input=input, capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        raise ScriptError(f"the program timed out after {timeout} seconds") from None
    return Ran(ran.stdout, ran.stderr, ran.returncode)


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
                raise ScriptError(f"conflicting option string: {string}")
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
        "in --elf.",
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
        "--elf",
        nargs="?",
        metavar="symfile",
        help="The ELF file with the symbols for -a RAM(<x>) and -a XRAM(<x>).",
    )
    create.add_argument(
        "filename",
        nargs=1,
        metavar="file",
        help="The file to package. Without -a, a ROM to merge.",
    )
    create.add_argument("roms", nargs="*", metavar="rom", help="A ROM to merge.")

    elf = subcommand("elf", "Write the ELF file of a linked program, with its #defines.")
    option(elf, "-o", dest="out", metavar="out", help="The ELF file to write.")
    elf.add_argument(
        "--commands",
        required=True,
        metavar="file",
        help="The compile_commands.json of the build.",
    )
    elf.add_argument(
        "--objects",
        required=True,
        metavar="dir",
        help="The object directory of the target, CMakeFiles/<target>.dir.",
    )
    elf.add_argument(
        "--work", required=True, metavar="dir", help="A directory for temporary files."
    )
    elf.add_argument(
        "--root",
        required=True,
        metavar="dir",
        help="The project directory. The paths of the sources are from it.",
    )
    elf.add_argument(
        "--align",
        action="append",
        default=[],
        metavar="regex",
        help="The value of each symbol that matches must be even and within "
        "0x0000-0xFFFF. Repeatable.",
    )
    elf.add_argument("filename", nargs=1, metavar="linked", help="What the linker wrote: the ELF file of llvm-mos, or the .dbg file of cc65.")

    args = parser.parse_args()
    if args.command in ("create", "elf") and not args.out:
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
                if not args.elf:
                    raise RuntimeError(
                        f"{args.address}: {name} is not a number, and the ROM has no ELF file"
                    )
                try:
                    value = Symbols(args.elf)[name]
                except (KeyError, ValueError) as e:
                    raise RuntimeError(f"{args.address}: {args.elf}: {e.args[0]}")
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

    if args.command == "elf":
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
