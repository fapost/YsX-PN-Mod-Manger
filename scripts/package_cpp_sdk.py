"""Export the public C++ headers without installed mods, game data or test maps."""
from pathlib import Path
import argparse
import tempfile
from zipfile import ZipFile, ZIP_DEFLATED

def export(repo, output):
    if output.suffix.lower() != ".zip":
        raise ValueError("Output must be a .zip file")
    paths = sorted((repo/"sdk").glob("*.h"))
    paths += [repo/"sdk/ysx_saved_item.md", repo/"tests/saved_item_state_test.cpp"]
    if not { "ysx_ui_service.h", "ysx_save_service.h", "ysx_saved_item.h", "ysx_mod_plugin.h" }.issubset(p.name for p in paths):
        raise ValueError("Missing required SDK headers")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        archive = Path(tmp)/"sdk.zip"
        with ZipFile(archive, "w", ZIP_DEFLATED) as z:
            for p in paths:
                if p.is_symlink() or not p.is_file() or not p.resolve().is_relative_to(repo.resolve()):
                    raise ValueError(f"Invalid SDK file {p}")
                z.write(p, p.relative_to(repo).as_posix())
        with ZipFile(archive) as z:
            if z.testzip() or len(z.namelist()) != len(paths):
                raise ValueError("Invalid SDK archive")
        archive.replace(output)
    return len(paths)

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    print("Exported", export(Path(__file__).resolve().parents[1], args.output), "files")
