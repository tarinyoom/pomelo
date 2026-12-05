"""Package the same NMAKE native build used by the standalone application."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import sysconfig

import nanobind
from setuptools import Extension, setup
from setuptools.command.build_ext import build_ext


class NMakeBuildExt(build_ext):
    def build_extension(self, ext):
        if sys.platform != "win32" or sys.implementation.name != "cpython":
            raise RuntimeError("Pomelo requires CPython on Windows 11")
        if sysconfig.get_config_var("Py_GIL_DISABLED") or sysconfig.get_config_var("Py_DEBUG"):
            raise RuntimeError("Use a regular GIL-enabled release CPython build")
        if not shutil.which("nmake"):
            raise RuntimeError("Run pip from a Visual Studio Developer Command Prompt")

        package = Path(__file__).resolve().parent
        native = package if (package / "Makefile").is_file() else package.parent
        output = Path(self.get_ext_fullpath(ext.name)).resolve()
        output.parent.mkdir(parents=True, exist_ok=True)
        ver = f"{sys.version_info.major}{sys.version_info.minor}"
        python_lib = Path(sys.base_prefix) / "libs" / f"python{ver}.lib"
        if not python_lib.is_file():
            raise RuntimeError(f"Cannot find the CPython import library: {python_lib}")

        env = os.environ | {
            "PYTHON_INCLUDE": sysconfig.get_path("include"),
            "PYTHON_LIB": str(python_lib),
            "PYTHON_BINDINGS": str(package / "bindings" / "bindings.cpp"),
            "NANOBIND_ROOT": str(Path(nanobind.include_dir()).parent),
            "PYTHON_OUTPUT": str(output),
        }
        subprocess.run(["nmake", "/nologo", "CFG=release", "python-extension"],
                       cwd=native, env=env, check=True)


setup(ext_modules=[Extension("pomelo._native", sources=[])],
      cmdclass={"build_ext": NMakeBuildExt})
