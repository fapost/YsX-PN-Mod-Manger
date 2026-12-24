"""Entrypoint for the Ys X PN MOD SDK CLI (build, check, explain, test, pack)."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'sdk/python'))
from ysx_content_sdk.cli import main

if __name__ == '__main__':
    sys.exit(main())
