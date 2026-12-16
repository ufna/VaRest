"""Resolve a UE installation, Engine directory, .app bundle or explicit executable."""
from pathlib import Path
import sys


def editor_binary(location, headless=False):
    path = Path(location).expanduser().resolve()
    if path.is_file():
        return path
    if (path / "Engine").is_dir():
        path /= "Engine"
    if sys.platform == "win32":
        binary = path / "Binaries/Win64/UnrealEditor.exe"
    elif sys.platform == "darwin":
        bundle = path if path.suffix == ".app" else path / "Binaries/Mac/UnrealEditor.app"
        binary = bundle / "Contents/MacOS/UnrealEditor"
    elif sys.platform == "linux":
        binary = path / "Binaries/Linux/UnrealEditor"
    else:
        raise ValueError(f"Unknown editor platform {sys.platform}")
    if headless:
        command = binary.with_name("UnrealEditor-Cmd" + binary.suffix)
        if command.is_file():
            return command
    if not binary.is_file():
        raise FileNotFoundError(f"Unreal Editor not found at {binary}")
    return binary
