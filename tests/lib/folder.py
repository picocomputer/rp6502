# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""What contextlib.chdir does, which Python has only since 3.11."""

import contextlib
import os


@contextlib.contextmanager
def inside(folder):
    """The block runs in the folder."""
    before = os.getcwd()
    os.chdir(folder)
    try:
        yield
    finally:
        os.chdir(before)
