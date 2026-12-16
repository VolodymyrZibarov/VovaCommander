"""Package a tested MSVC Release build. Run from the tagged source root."""

import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile


QT = "6.10.3"
SOURCES = {
    "qtbase": "383dc907816338f0cba72088a524c07458dfc69ce684ca9132fcc4fe91c24b0b",
    "qtsvg": "b3223fe005f6a4c7f21f34e4ee6ce0094737cff9503ba15bbb171ac18794f76d",
    "qtimageformats": "84605dd91037482b5b7c7ecc5c27aee8acc1cd7f1fe77bc564777ddf365d7d28",
}
OUTPUT = Path("build/release")
INSTALL = Path("install")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def add_sources(package, module, expected):
    archive = OUTPUT / f"{module}-everywhere-src-{QT}.tar.xz"
    if not archive.exists() or digest(archive) != expected:
        url = f"https://download.qt.io/archive/qt/6.10/{QT}/submodules/{archive.name}"
        subprocess.run(["curl.exe", "-fsSL", "--retry", "3", "-o", archive, url], check=True)
    if digest(archive) != expected:
        sys.exit(f"Qt source checksum mismatch: {archive}")
    with tarfile.open(archive, "r|xz") as source:
        for member in source:
            if not member.isfile():
                continue
            name = member.name.split("/", 1)[1]
            if name.startswith("LICENSES/") or (
                name.startswith("src/") and re.match(
                    r"(?i)(license|copying|copyright|notice|qt_attribution\.json)",
                    Path(name).name,
                )
            ):
                package.writestr(f"notices/{module}/{name}", source.extractfile(member).read())
    return archive


def smoke_test(archive):
    with tempfile.TemporaryDirectory() as folder:
        with ZipFile(archive) as package:
            package.extractall(folder)
        env = {k: v for k, v in os.environ.items() if not k.startswith("QT_")}
        env["PATH"] = os.path.expandvars(r"%SystemRoot%\System32;%SystemRoot%")
        subprocess.run(["powershell.exe", "-NoProfile", "-Command", r"""
            $ErrorActionPreference = 'Stop'
            $app = Start-Process .\VovaCommander.exe -PassThru
            try {
                if (!$app.WaitForInputIdle(15000)) { throw 'Startup timeout' }
                $app.Refresh()
                if (!$app.MainWindowHandle.ToInt64()) { throw 'No main window' }
                if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode) {
                    throw 'Failed to close cleanly'
                }
            } finally { if (!$app.HasExited) { $app.Kill() } }
        """], cwd=folder, env=env, check=True)
        # Run the native reader tests against the packaged Qt runtime. Add
        # the test executable and Qt Test only to this disposable copy.
        kit = re.search(r"^Qt6Test_DIR:PATH=(.+)$", Path("build/CMakeCache.txt").read_text(), re.M)
        if not kit or not Path("build/CommanderTests.exe").is_file():
            sys.exit("Build with VOVACOMMANDER_TESTS=ON before packaging")
        shutil.copy2(Path(kit[1]).parents[2] / "bin/Qt6Test.dll", folder)
        runner = shutil.copy2("build/CommanderTests.exe", folder)
        subprocess.run([runner, "nativeZip", "selectiveZip", "paneTotals", "-o", "results.txt,txt"],
                       cwd=folder, env=env, check=True, timeout=60)


def main(tag):
    cache = Path("build/CMakeCache.txt").read_text()
    version = re.search(r"^CMAKE_PROJECT_VERSION:STATIC=(\S+)$", cache, re.M)
    if not version or tag != "v" + version[1] or "CMAKE_BUILD_TYPE:STRING=Release" not in cache:
        sys.exit("Expected a Release build matching the requested version tag")
    for name in ("VovaCommander.exe", "notices/miniz.txt", "LICENSE", "qt.conf", "Qt6Core.dll",
                 "Qt6Gui.dll", "Qt6Widgets.dll", "plugins/platforms/qwindows.dll",
                 "msvcp140.dll", "vcruntime140.dll"):
        if not (INSTALL / name).is_file():
            sys.exit(f"Missing portable file: {name}")

    OUTPUT.mkdir(exist_ok=True)
    archive = OUTPUT / f"VovaCommander-{version[1]}-windows-x64.zip"
    with ZipFile(archive, "w", ZIP_DEFLATED) as package:
        # This Widgets app uses raster painting. Leave optional shader compilers,
        # software OpenGL and any locally copied Windows ICU library on the host.
        skip = {"opengl32sw.dll", "dxcompiler.dll", "dxil.dll", "d3dcompiler_47.dll", "icuuc.dll"}
        for path in sorted(INSTALL.rglob("*")):
            if path.is_file() and path.name.lower() not in skip:
                package.write(path, path.relative_to(INSTALL))
        package.write(Path(__file__).with_name("THIRD-PARTY.txt"), "THIRD-PARTY.txt")
        sources = [add_sources(package, mod, sha) for mod, sha in SOURCES.items()]
        for license in ("GPL", "LGPL"):
            package.getinfo(f"notices/qtbase/LICENSES/{license}-3.0-only.txt")
    smoke_test(archive)
    checksums = "".join(f"{digest(path)}  {path.name}\n" for path in [archive, *sources])
    (OUTPUT / "SHA256SUMS.txt").write_bytes(checksums.encode("ascii"))
    print(checksums)


if __name__ == "__main__":
    main(sys.argv[1])
