"""Keep local installation under python/ and include native sources in sdists."""
from pathlib import Path
import os
import shutil
import tempfile

from setuptools.build_meta import (
    build_editable, build_wheel, get_requires_for_build_editable,
    get_requires_for_build_sdist, get_requires_for_build_wheel,
    prepare_metadata_for_build_editable, prepare_metadata_for_build_wheel,
)
from setuptools.build_meta import build_sdist as _build_sdist


def build_sdist(sdist_directory, config_settings=None):
    package = Path(__file__).resolve().parent
    if (package / "Makefile").is_file():
        return _build_sdist(sdist_directory, config_settings)

    destination = str(Path(sdist_directory).resolve())
    with tempfile.TemporaryDirectory() as temporary:
        staged = Path(temporary)
        for name in ("pyproject.toml", "build_backend.py", "setup.py", "MANIFEST.in", "README.md"):
            shutil.copy2(package / name, staged / name)
        for name in ("bindings", "pomelo"):
            shutil.copytree(package / name, staged / name,
                            ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))
        for name in ("src", "shaders", "vendor"):
            shutil.copytree(package.parent / name, staged / name)
        shutil.copy2(package.parent / "Makefile", staged / "Makefile")

        previous = Path.cwd()
        try:
            os.chdir(staged)
            return _build_sdist(destination, config_settings)
        finally:
            os.chdir(previous)
