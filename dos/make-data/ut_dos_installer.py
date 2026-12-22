#!/usr/bin/env python3
"""Install UNDERTALE DOS 6.47 using the player's original game data, or check an installed copy."""
import argparse
from dataclasses import dataclass
import hashlib
import os
from pathlib import Path
from queue import Empty, Queue
import shutil
import signal
import struct
import subprocess
import sys
from threading import Event, Lock, Thread

from make_dos_data import EXPECTED, RecoveryError, compare_hashes, find_game
from make_dos_data import output_files, publish, steam_paths

HERE = Path(__file__).resolve().parent
PROGRAMS = ("UNDERTAL.EXE", "UTNOFPU.EXE", "UT4FPU.EXE", "UT4NOFPU.EXE", "SAVECONV.EXE")
DOS_FILES = (*PROGRAMS, "PLAY.BAT", "PLAY4.BAT", "SETUP.BAT", "README.TXT", "HOW-TO-PLAY.TXT")
TITLE = "UNDERTALE DOS Installer"
WORK_NAME = ".ut-dos-install-work"


def steam_game():
    paths = steam_paths()
    for path in paths:
        try:
            find_game(path)
        except (OSError, ValueError):
            continue
        return path
    return paths[0]


def default_dest():
    profile = os.environ.get("USERPROFILE") if os.name == "nt" else None
    return Path(profile or Path.home()) / "UNDERTALE-DOS"


@dataclass
class InstallPlan:
    source: Path
    credits: Path | None
    dest: Path
    names: tuple
    existing: dict


def prepare(game, destination):
    game = game.expanduser().resolve()
    source, credits = find_game(game)
    dest = destination.expanduser().resolve()
    source_folder = source.parent.resolve()
    # Users can select either the installation or its assets subfolder.
    game_root = source_folder.parent if source_folder.name.lower() == "assets" else source_folder
    if dest.is_relative_to(game_root) or dest == game:
        raise ValueError("Choose a destination outside your original UNDERTALE installation.")
    names = (*DOS_FILES, *EXPECTED, *(("CREDITS.TXT",) if credits else ()))
    existing = output_files(dest, names) if dest.exists() else {}
    return InstallPlan(source, credits, dest, names, existing)


def replacement_prompt(plan):
    files = "\n".join(path.name for path, _ in plan.existing.values())
    return f"Replace these files after all five DAT hashes match?\n\n{files}\n\nSave files will be kept."


def locate_ffmpeg():
    name = "ffmpeg.exe" if os.name == "nt" else "ffmpeg"
    executable_dir = Path(sys.executable).resolve().parent if getattr(sys, "frozen", False) else HERE
    bundle_dir = Path(getattr(sys, "_MEIPASS", HERE))
    for folder in (executable_dir, bundle_dir / "ffmpeg"):
        candidate = folder / name
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return candidate
    # Explicit PATH avoids implicit searches in the working directory on Windows.
    path = shutil.which(name, path=os.environ.get("PATH", os.defpath))
    if path:
        return Path(path).resolve()
    raise ValueError("FFmpeg was not found. Use an installer with bundled FFmpeg or put FFmpeg 7.x on PATH.")


class FFmpeg:
    """Run only the selected FFmpeg, including calls from the two audio workers."""

    def __init__(self, executable):
        self.executable = executable
        self.env = os.environ.copy()
        if getattr(sys, "frozen", False) and sys.platform.startswith("linux"):
            original = self.env.get("LD_LIBRARY_PATH_ORIG")
            if original is None:
                self.env.pop("LD_LIBRARY_PATH", None)
            else:
                self.env["LD_LIBRARY_PATH"] = original
        self.flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0

    def run(self, args, **kwargs):
        # The converter uses subprocess.run through export_snd. Capture FFmpeg
        # diagnostics for the GUI even when the original caller requests no output.
        if not kwargs.get("capture_output"):
            kwargs.setdefault("stderr", subprocess.PIPE)
        return subprocess.run([self.executable, *args[1:]], env=self.env,
                              creationflags=self.flags, **kwargs)


def convert_worker(source, work):
    # The controller releases the worker once cancellation is armed.
    if sys.stdin.readline() != "start\n":
        return 130
    try:
        import build_dos
        import export_snd

        ffmpeg = FFmpeg(locate_ffmpeg())
        version = ffmpeg.run(["ffmpeg", "-version"], capture_output=True, check=True)
        print(f"FFmpeg: {ffmpeg.executable}")
        print(version.stdout.decode(errors="replace").splitlines()[0])
        print(f"Reading {source}")
        export_snd.subprocess = ffmpeg
        build_dos.build_data(source, source.parent, work, work / "audio-cache")
        return 0 if compare_hashes(work) else 1
    except subprocess.CalledProcessError as exc:
        if exc.stderr:
            print(exc.stderr.decode(errors="replace").strip())
        print(f"FFmpeg failed (exit {exc.returncode}).")
    except (AssertionError, IndexError, KeyError, struct.error) as exc:
        print(f"Could not read this UNDERTALE archive ({type(exc).__name__}: {exc}).")
    except Exception as exc:
        print(f"Conversion error: {exc}")
    return 2


def worker_command(source, work):
    args = ["--_convert", str(source), str(work)]
    if getattr(sys, "frozen", False):
        # PyInstaller reuses the parent's one-file extraction in this child.
        return [sys.executable, *args]
    return [sys.executable, "-B", str(Path(__file__).resolve()), *args]


class Installation:
    def __init__(self, plan, log, committing=lambda: None):
        self.plan = plan
        self.log = log
        self.committing = committing
        self.cancelled = Event()
        self.lock = Lock()
        self.publishing = False
        self.stop_worker = None

    def cancel(self):
        with self.lock:
            if self.publishing:
                return
            self.cancelled.set()
            if self.stop_worker is not None:
                self.stop_worker()

    def convert(self, work):
        options = {"creationflags": subprocess.CREATE_NO_WINDOW} if os.name == "nt" else {"start_new_session": True}
        process = subprocess.Popen(
            worker_command(self.plan.source, work), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, encoding="utf-8", errors="replace",
            env={**os.environ, "PYTHONIOENCODING": "utf-8"}, **options,
        )
        job = None
        try:
            with self.lock:
                if self.cancelled.is_set():
                    return 130
                if os.name == "nt":
                    from installer_win import ConversionJob

                    job = ConversionJob(process.pid)
                    self.stop_worker = job.terminate
                else:
                    def stop_group():
                        try:
                            os.killpg(process.pid, signal.SIGKILL)
                        except ProcessLookupError:
                            pass

                    self.stop_worker = stop_group
                try:
                    process.stdin.write("start\n")
                    process.stdin.close()
                except BrokenPipeError:
                    pass  # Read the worker's startup diagnostics below.
            for line in process.stdout:
                self.log(line.rstrip("\r\n"))
            return process.wait()
        finally:
            with self.lock:
                stop_worker, self.stop_worker = self.stop_worker, None
                if job is not None:
                    job.close()
                elif process.poll() is None:
                    if stop_worker is not None:
                        stop_worker()
                    else:
                        process.kill()
            process.wait()
            try:
                process.stdin.close()
            except BrokenPipeError:
                pass
            process.stdout.close()

    def run(self):
        try:
            return self.install()
        except KeyboardInterrupt:
            self.log("Installation interrupted.")
            return 130
        except (OSError, ValueError, RecoveryError) as exc:
            self.log(f"Error: {exc}")
            return 2

    def install(self):
        plan = self.plan
        if self.cancelled.is_set():
            self.log("Installation cancelled.")
            return 130
        plan.dest.mkdir(parents=True, exist_ok=True)
        work = plan.dest / WORK_NAME
        try:
            work.mkdir()
        except FileExistsError as exc:
            raise ValueError(f"{work} already exists. Another installation may be running there, "
                             "or the folder may contain recovery backups.") from exc
        cleanup = True
        try:
            if output_files(plan.dest, plan.names) != plan.existing:
                raise ValueError("Destination files changed after confirmation. Start the installation again.")
            self.log("Converting game data. This can take several minutes.")
            result = self.convert(work)
            if self.cancelled.is_set():
                self.log("Installation cancelled.")
                return 130
            if result == 1:
                self.log("Installation stopped because the data differ from the verified DOS data hashes (the same since 6.22).")
                return 1
            if result != 0:
                self.log(f"Conversion failed (exit {result}).")
                return 2
            if plan.credits:
                shutil.copyfile(plan.credits, work / "CREDITS.TXT")
            else:
                self.log("Warning: credits.txt is missing. Copy it from your own game for the ending.")
            payload = Path(getattr(sys, "_MEIPASS", HERE)) / "dos-files"
            for name in DOS_FILES:
                source = payload / name if getattr(sys, "frozen", False) else HERE.parent / name
                shutil.copyfile(source, work / name)

            with self.lock:
                if self.cancelled.is_set():
                    self.log("Installation cancelled.")
                    return 130
                self.publishing = True
            self.committing()
            self.log("Installing verified files...")
            publish(work, plan.dest, plan.names, plan.existing)
        except RecoveryError:
            cleanup = False
            raise
        finally:
            if cleanup:
                shutil.rmtree(work)
        self.log(f"Installed in {plan.dest}")
        self.log(f'DOSBox: mount c "{plan.dest}", switch to C:, then run PLAY.BAT.')
        self.log("Real DOS PC: copy the installed folder to the PC, open it in DOS and run PLAY.BAT.")
        self.log("On a 4 MB PC, try PLAY4.BAT on a writable drive. This mode uses disk paging.")
        return 0


def check_folder(folder, log, cancelled=None):
    """Compare an installed DOS folder (or a copy of it: a CF card, a floppy set copied back) with the verified
    data (SHA-256 of the five DAT files) and the DOS programs with this installer's. Returns the number of DAT
    files that are missing or differ, or -1 if the check was stopped."""
    folder = Path(folder).expanduser()
    if not folder.is_dir():
        raise ValueError(f"{folder} is not a folder.")
    files = {path.name.upper(): path for path in folder.iterdir() if path.is_file()}
    log(f"Checking the game files in {folder}")
    bad = 0
    for name, expected in EXPECTED.items():
        if cancelled is not None and cancelled.is_set():
            log("The check was stopped.")
            return -1
        path = files.get(name)
        if path is None:
            log(f"{name:11} MISSING")
            bad += 1
            continue
        try:
            with path.open("rb") as stream:
                actual = hashlib.file_digest(stream, "sha256").hexdigest()
        except OSError as exc:
            log(f"{name:11} CANNOT BE READ ({exc})")
            bad += 1
            continue
        log(f"{name:11} {actual}  {'IDENTICAL' if actual == expected else 'DIFFERS'}")
        bad += actual != expected
    payload = Path(getattr(sys, "_MEIPASS", HERE)) / "dos-files"
    others = 0
    for name in PROGRAMS:
        reference = payload / name if getattr(sys, "frozen", False) else HERE.parent / name
        path = files.get(name)
        if path is None:
            log(f"{name:12} missing")
            others += 1
        elif not reference.is_file() or path.read_bytes() != reference.read_bytes():
            log(f"{name:12} differs from this installer's (another version, or damaged)")
            others += 1
        else:
            log(f"{name:12} the same as this installer's")
    if bad:
        log(f"{bad} of the five DAT files {'is' if bad == 1 else 'are'} missing or differ: copy "
            f"{'it' if bad == 1 else 'them'} again from the folder the installer made, or install again.")
    else:
        log("All five DAT files are identical to the verified ones.")
    if others:
        log("Some DOS programs are missing or differ from this installer's: install again to update them.")
    return bad


def check_cli(folder):
    try:
        bad = check_folder(folder, lambda line: print(line, flush=True))
    except KeyboardInterrupt:
        print("The check was stopped.")
        return 130
    except (OSError, ValueError) as exc:
        print(f"Error: {exc}")
        return 2
    return 1 if bad else 0


def cli(args):
    try:
        plan = prepare(args.game, args.dest)
        if plan.existing and not args.replace:
            print(replacement_prompt(plan))
            try:
                answer = input("Proceed? [y/N] ")
            except EOFError:
                answer = ""
            if answer.strip().lower() not in {"y", "yes"}:
                print("Installation cancelled.")
                return 130
        return Installation(plan, lambda line: print(line, flush=True)).run()
    except KeyboardInterrupt:
        print("Installation interrupted.")
        return 130
    except (OSError, ValueError) as exc:
        print(f"Error: {exc}")
        return 2


def gui(game, dest):
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk

    root = tk.Tk()
    root.title(TITLE)
    root.minsize(590, 380)
    root.geometry("735x480")
    root.columnconfigure(0, weight=1)
    root.rowconfigure(0, weight=1)
    content = ttk.Frame(root, padding=16)
    content.grid(sticky="nsew")
    content.columnconfigure(1, weight=1)
    content.rowconfigure(4, weight=1)
    fields = []
    folders = [tk.StringVar(value=str(game)), tk.StringVar(value=str(dest))]
    events = Queue()
    running = None
    closing = False

    def browse(var):
        current = Path(var.get()).expanduser()
        result = filedialog.askdirectory(parent=root, initialdir=current if current.is_dir() else Path.home())
        if result:
            var.set(result)

    for row, (label, var) in enumerate(zip(("UNDERTALE folder", "DOS destination"), folders)):
        ttk.Label(content, text=label).grid(row=row, column=0, sticky="w", padx=(0, 10), pady=5)
        entry = ttk.Entry(content, textvariable=var)
        entry.grid(row=row, column=1, sticky="ew", pady=5)
        button = ttk.Button(content, text="Browse...", command=lambda v=var: browse(v))
        button.grid(row=row, column=2, padx=(8, 0), pady=5)
        fields.extend((entry, button))

    status = tk.StringVar(value="Choose your game folder and where to install the DOS game.")
    ttk.Label(content, textvariable=status).grid(row=2, column=0, columnspan=3, sticky="w", pady=(8, 4))
    progress = ttk.Progressbar(content, mode="indeterminate")
    progress.grid(row=3, column=0, columnspan=3, sticky="ew", pady=(0, 10))
    log = tk.Text(content, width=70, height=11, wrap="word", state="disabled", padx=6, pady=5)
    log.grid(row=4, column=0, columnspan=2, sticky="nsew")
    scrollbar = ttk.Scrollbar(content, orient="vertical", command=log.yview)
    scrollbar.grid(row=4, column=2, sticky="nsw")
    log.configure(yscrollcommand=scrollbar.set)

    def cancel():
        if running is not None:
            running.cancel()
            cancel_button.state(["disabled"])
            status.set("Cancelling...")

    def close():
        nonlocal closing
        if running is None:
            root.destroy()
        else:
            closing = True
            cancel()

    def start():
        nonlocal running
        paths = [var.get().strip() for var in folders]
        try:
            if not all(paths):
                raise ValueError("Choose both the UNDERTALE folder and the DOS destination.")
            plan = prepare(*map(Path, paths))
        except (OSError, ValueError) as exc:
            messagebox.showerror(TITLE, str(exc), parent=root)
            return
        if plan.existing and not messagebox.askyesno(TITLE, replacement_prompt(plan), parent=root):
            return
        log.configure(state="normal")
        log.delete("1.0", "end")
        log.configure(state="disabled")
        for widget in (*fields, install_button, check_button):
            widget.state(["disabled"])
        cancel_button.state(["!disabled"])
        progress.start(16)
        status.set("Converting game data...")
        running = Installation(plan, lambda line: events.put(("log", line)),
                               lambda: events.put(("commit", None)))

        def work():
            try:
                result = running.run()
            except Exception as exc:
                events.put(("log", f"Installation error: {exc}"))
                result = 2
            events.put(("done", result))

        Thread(target=work, name="installation").start()

    class CheckRun:
        def __init__(self):
            self.cancelled = Event()

        def cancel(self):
            self.cancelled.set()

    def check():
        nonlocal running
        current = Path(folders[1].get().strip() or Path.home()).expanduser()
        folder = filedialog.askdirectory(parent=root, title="Choose the DOS game folder to check",
                                         initialdir=current if current.is_dir() else Path.home())
        if not folder:
            return
        log.configure(state="normal")
        log.delete("1.0", "end")
        log.configure(state="disabled")
        for widget in (*fields, install_button, check_button):
            widget.state(["disabled"])
        cancel_button.state(["!disabled"])
        progress.start(16)
        status.set("Checking the game files...")
        running = CheckRun()

        def work(run=running):
            try:
                result = check_folder(Path(folder), lambda line: events.put(("log", line)), run.cancelled)
            except (OSError, ValueError) as exc:
                events.put(("log", f"Error: {exc}"))
                result = -2
            events.put(("checked", result))

        Thread(target=work, name="check").start()

    def poll():
        nonlocal running
        try:
            while True:
                kind, value = events.get_nowait()
                if kind == "log":
                    log.configure(state="normal")
                    log.insert("end", value + "\n")
                    log.see("end")
                    log.configure(state="disabled")
                elif kind == "checked":
                    running = None
                    if closing:
                        root.destroy()
                        return
                    progress.stop()
                    cancel_button.state(["disabled"])
                    for widget in (*fields, install_button, check_button):
                        widget.state(["!disabled"])
                    status.set("All five DAT files are identical to the verified ones." if value == 0 else
                               "The check was stopped." if value == -1 else
                               "The check failed. See the log." if value < 0 else
                               f"{value} of the five DAT files are missing or differ. See the log.")
                elif kind == "commit":
                    cancel_button.state(["disabled"])
                    status.set("Installing verified files...")
                else:
                    running = None
                    if closing:
                        root.destroy()
                        return
                    progress.stop()
                    cancel_button.state(["disabled"])
                    for widget in (*fields, install_button, check_button):
                        widget.state(["!disabled"])
                    status.set({
                        0: "Installation complete. All five DAT files are identical.",
                        1: "The DAT hashes differ. See the log for details.",
                        130: "Installation cancelled.",
                    }.get(value, "Installation failed. See the log for details."))
        except Empty:
            pass
        root.after(80, poll)

    buttons = ttk.Frame(content)
    buttons.grid(row=5, column=0, columnspan=3, sticky="e", pady=(12, 0))
    check_button = ttk.Button(buttons, text="Check a DOS folder...", command=check)
    check_button.pack(side="left", padx=(0, 8))
    install_button = ttk.Button(buttons, text="Install", command=start)
    install_button.pack(side="left", padx=(0, 8))
    cancel_button = ttk.Button(buttons, text="Cancel", command=cancel, state="disabled")
    cancel_button.pack(side="left")
    root.protocol("WM_DELETE_WINDOW", close)
    root.after(80, poll)
    root.mainloop()
    return 0


def main():
    if os.name == "nt" and ({"--cli", "--help", "-h", "--_convert", "--check"} & set(sys.argv[1:])):
        from installer_win import connect_stdio

        connect_stdio(attach="--_convert" not in sys.argv[1:])
    if len(sys.argv) == 4 and sys.argv[1] == "--_convert":
        sys.stdout.reconfigure(encoding="utf-8", errors="replace", line_buffering=True)
        return convert_worker(Path(sys.argv[2]), Path(sys.argv[3]))
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", action="store_true", help="install without opening a window")
    parser.add_argument("--game", type=Path, help="UNDERTALE installation or assets folder")
    parser.add_argument("--dest", type=Path, default=default_dest(), help="DOS destination folder")
    parser.add_argument("--replace", action="store_true", help="CLI only: approve replacing listed game files")
    parser.add_argument("--check", type=Path, metavar="FOLDER",
                        help="check an installed DOS folder (or a copy of it) instead of installing")
    args = parser.parse_args()
    if args.check is not None:
        return check_cli(args.check)
    if args.cli:
        if args.game is None:
            parser.error("--cli requires --game")
        return cli(args)
    return gui(args.game or steam_game(), args.dest)


if __name__ == "__main__":
    sys.exit(main())
