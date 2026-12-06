"""Windows console and process-tree support for the windowed installer."""
import ctypes as ct
from ctypes import wintypes as wt
import msvcrt
import os
import sys

kernel = ct.WinDLL("kernel32", use_last_error=True)


def winapi(name, result, *args):
    function = getattr(kernel, name)
    function.restype = result
    function.argtypes = args
    return function


get_std_handle = winapi("GetStdHandle", wt.HANDLE, wt.DWORD)
attach_console = winapi("AttachConsole", wt.BOOL, wt.DWORD)
close_handle = winapi("CloseHandle", wt.BOOL, wt.HANDLE)
create_job = winapi("CreateJobObjectW", wt.HANDLE, wt.LPVOID, wt.LPCWSTR)
open_process = winapi("OpenProcess", wt.HANDLE, wt.DWORD, wt.BOOL, wt.DWORD)
assign_process = winapi("AssignProcessToJobObject", wt.BOOL, wt.HANDLE, wt.HANDLE)
terminate_job = winapi("TerminateJobObject", wt.BOOL, wt.HANDLE, wt.UINT)


def connect_stdio(attach):
    # A windowed PyInstaller process starts with Python's streams set to None.
    # Preserve redirected/inherited handles before AttachConsole can replace them.
    streams = (("stdin", -10, "r"), ("stdout", -11, "w"), ("stderr", -12, "w"))

    def restore():
        for name, number, mode in streams:
            if getattr(sys, name) is not None:
                continue
            handle = get_std_handle(number)
            if handle not in (None, ct.c_void_p(-1).value):
                flags = os.O_RDONLY if mode == "r" else os.O_WRONLY
                fd = msvcrt.open_osfhandle(handle, flags | os.O_BINARY)
                setattr(sys, name, os.fdopen(fd, mode, encoding="utf-8",
                                             errors="replace", buffering=1, closefd=False))

    restore()
    if attach and any(getattr(sys, name) is None for name, _, _ in streams):
        attach_console(-1)  # ATTACH_PARENT_PROCESS
        restore()
    for name, _, mode in streams:
        if getattr(sys, name) is None:
            setattr(sys, name, open(os.devnull, mode, encoding="utf-8"))


class ConversionJob:
    """Own the gated conversion process and every FFmpeg child it starts."""

    def __init__(self, pid):
        self.handle = create_job(None, None)
        if not self.handle:
            raise ct.WinError(ct.get_last_error())
        process = None
        try:
            # AssignProcessToJobObject needs PROCESS_SET_QUOTA | PROCESS_TERMINATE.
            process = open_process(0x0100 | 0x0001, False, pid)
            if not process or not assign_process(self.handle, process):
                raise ct.WinError(ct.get_last_error())
        except OSError:
            close_handle(self.handle)
            raise
        finally:
            if process:
                close_handle(process)

    def terminate(self):
        terminate_job(self.handle, 130)

    def close(self):
        # Also reap descendants if the conversion worker failed or was interrupted.
        self.terminate()
        close_handle(self.handle)
