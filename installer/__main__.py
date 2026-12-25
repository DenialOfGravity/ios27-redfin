"""Entrypoint for `python3 -m installer`."""

from .cli import main

if __name__ == "__main__":
    raise SystemExit(main())
