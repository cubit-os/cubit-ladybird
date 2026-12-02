# SPDX-License-Identifier: GPL-3.0-or-later
"""A stand-in for tqdm (no progress bar) for libjs-test262's main.py in a
container without pip: the few calls it makes, writing nothing."""
import sys


class tqdm:
    def __init__(self, *args, **kwargs):
        pass

    def update(self, value=1):
        pass

    def set_postfix(self, **kwargs):
        pass

    def close(self):
        pass

    @staticmethod
    def write(message, file=None):
        print(message, file=file or sys.stdout)
