"""Run both viewer clients on the same freshly encoded fixtures."""
from pathlib import Path
from subprocess import run
import sys
from tempfile import TemporaryDirectory

from viewer_fixtures import Native, create, encode


if __name__ == "__main__":
    shc, gsa, gsc, backend, *lifetime = sys.argv[1:]
    with TemporaryDirectory() as folder:
        root = Path(folder)
        create(root)
        encode(root, Native(Path(shc).parent, backend))
        run([gsc, root / "gsc", backend, root], check=True)
        run([gsa, root, backend], check=True)
        if lifetime:
            run([lifetime[0], root, backend, "2"], check=True)
