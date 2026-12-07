"""Locate native controls in logical screen coordinates with Haiku scripting."""
import re


def frame(remote, target):
    reply = remote(f'hey AirTop get Frame of {target}')
    match = re.search(r'BRect\(([^)]+)\)', reply)
    return tuple(float(value) for value in match.group(1).split(','))


def view_frame(remote, *path):
    target = 'Window 0'
    left, top, _, _ = frame(remote, target)
    for name in path:
        target = f'View "{name}" of {target}'
        x, y, right, bottom = frame(remote, target)
        left, top = left + x, top + y
    return left, top, left + right - x, top + bottom - y


def center(rect):
    left, top, right, bottom = rect
    return round((left + right) / 2), round((top + bottom) / 2)
