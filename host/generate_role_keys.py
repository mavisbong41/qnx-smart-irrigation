"""Create distinct raw role keys locally; never print or overwrite a key.

Copy to the target using SSH, then chmod 700 on the directory and chmod 600
on each key. Windows chmod does not establish QNX ownership/permissions.
"""
import argparse
import os
from pathlib import Path
import secrets


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="private directory outside tracked files")
    args = parser.parse_args()
    directory = args.directory.expanduser().resolve()
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    names = ("edge.key", "telemetry.key", "test.key")
    if any((directory / name).exists() for name in names):
        parser.error("refusing to overwrite existing role keys")
    for name in names:
        fd = os.open(directory / name, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "wb") as stream:
            stream.write(secrets.token_bytes(32))
    print("Created three role keys. Contents were not printed. Set target permissions before use.")


if __name__ == "__main__":
    main()
