#!/usr/bin/env python3
"""Build the relocatable PaddleOCR runtime shipped inside SnapLing packages."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from urllib.request import urlopen
from zipfile import ZipFile


RAPIDOCR_VERSION = "3.10.0"
ONNXRUNTIME_VERSION = "1.26.0"
TOOLS = Path(__file__).resolve().parent
FILES = ("rapidocr-worker.py", "paddleocr_profile.py")
# Windows 使用官方嵌入版，安装后无需依赖构建机解释器的绝对路径。
WINDOWS_PYTHON = "3.13.12"
WINDOWS_PYTHON_SHA256 = (
    "76f238f606250c87c6beac75dccd35ee99070a13490555936abb6cb64ecce3d0"
)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def current_marker(output, python):
    if not python.is_file():
        return None
    report = subprocess.run(
        [str(python), "-c", "import sys; print(f'{sys.version_info.major}.{sys.version_info.minor}')"],
        check=True,
        capture_output=True,
        text=True,
    ).stdout.strip()
    return {
        "rapidocr": RAPIDOCR_VERSION,
        "onnxruntime": ONNXRUNTIME_VERSION,
        "python": report,
        "builder": digest(Path(__file__).resolve()),
        "files": {name: digest(TOOLS / name) for name in FILES},
    }


def launcher(name, flag):
    return (
        "#!/bin/sh\n"
        'root=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd) || exit 1\n'
        f'exec "$root/bin/python3" -I "$root/rapidocr-worker.py"'
        f'{flag} "$@"\n'
    )


def prune_inference_packages(site_packages):
    """移除发行包不加载的模型副本、开发工具和缓存目录。

    site_packages 是已经安装完整推理依赖的 Path。删除失败时传递 OSError。
    """
    for relative in (
        "rapidocr/models",
        "onnxruntime/tools",
        "onnxruntime/transformers",
        "onnxruntime/quantization",
        "shapely/tests",
    ):
        path = site_packages / relative
        if path.exists():
            shutil.rmtree(path)
    for tests in list(site_packages.rglob("tests")):
        if tests.is_dir() and "numpy" in tests.parts:
            shutil.rmtree(tests)
    for cache in site_packages.rglob("__pycache__"):
        shutil.rmtree(cache, ignore_errors=True)


def prune_runtime(staging):
    """裁剪 Linux 虚拟环境 staging（Path），保留推理所需文件。

    缺少 site-packages 时抛出 RuntimeError，文件操作失败时传递 OSError。
    """
    site_packages = next(staging.glob("lib/python*/site-packages"), None)
    if site_packages is None:
        raise RuntimeError("PaddleOCR runtime has no site-packages directory")
    for name in ("pip", "setuptools", "wheel", "pkg_resources"):
        path = site_packages / name
        if path.exists():
            shutil.rmtree(path)
    for name in ("pip", "setuptools", "wheel"):
        for path in site_packages.glob(f"{name}-*.dist-info"):
            shutil.rmtree(path)
    prune_inference_packages(site_packages)
    runtime_models = staging / "models"
    if runtime_models.exists():
        shutil.rmtree(runtime_models)
    bin_dir = staging / "bin"
    for path in bin_dir.iterdir():
        if path.name.startswith("python"):
            continue
        if path.is_dir():
            shutil.rmtree(path, ignore_errors=True)
        else:
            path.unlink(missing_ok=True)


def prepare_windows(output, crt, python_archive):
    """将私有 Python 和 Windows x64 推理依赖部署到 output（Path）。

    crt 是包含微软可再发行 x64 DLL 的目录。python_archive 是可选的本地官方 ZIP。
    校验失败、依赖缺失或子进程失败时抛出异常，不发布半成品目录。
    """
    uv = shutil.which("uv")
    if not uv:
        raise RuntimeError("构建 Windows OCR 运行时需要 uv")
    if not crt or not all((crt / dll).is_file() for dll in (
        "msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll"
    )):
        raise RuntimeError("请用 --windows-crt 指定微软 Visual C++ x64 CRT 目录")

    output = output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as temporary:
        root = Path(temporary)
        staging = root / "runtime"
        archive = python_archive or root / "python.zip"
        if not python_archive:
            url = f"https://www.python.org/ftp/python/{WINDOWS_PYTHON}/"
            url += f"python-{WINDOWS_PYTHON}-embed-amd64.zip"
            with urlopen(url, timeout=60) as source, archive.open("wb") as destination:
                shutil.copyfileobj(source, destination)
        if digest(archive) != WINDOWS_PYTHON_SHA256:
            raise RuntimeError("Windows Python 嵌入包 SHA256 校验失败")
        with ZipFile(archive) as package:
            package.extractall(staging)

        # 使用目标 Windows 的 wheel 和依赖条件，Linux 构建机也能准备同一运行时。
        site_packages = staging / "Lib" / "site-packages"
        subprocess.run([
            uv, "--no-config", "--no-python-downloads", "pip", "install",
            "--python-platform", "x86_64-pc-windows-msvc",
            "--python-version", WINDOWS_PYTHON, "--target", str(site_packages),
            "--link-mode", "copy",
            "--only-binary", ":all:", "--default-index", "https://pypi.org/simple",
            f"rapidocr=={RAPIDOCR_VERSION}", f"onnxruntime=={ONNXRUNTIME_VERSION}",
        ], check=True)
        prune_inference_packages(site_packages)
        # uv 生成的安装锁和命令行脚本只在构建机上有用。
        (site_packages / ".lock").unlink(missing_ok=True)
        for directory in ("bin", "Scripts"):
            path = site_packages / directory
            if path.is_dir():
                shutil.rmtree(path)

        # _pth 隔离用户 Python，并让 NumPy 等包的 DLL 初始化钩子继续生效。
        python_tag = "python" + WINDOWS_PYTHON.rsplit(".", 1)[0].replace(".", "")
        (staging / f"{python_tag}._pth").write_text(
            f"{python_tag}.zip\n.\nLib/site-packages\nimport site\n", encoding="ascii"
        )
        for dll in sorted(crt.glob("*.dll")):
            shutil.copy2(dll, staging)
        for name in FILES:
            shutil.copy2(TOOLS / name, staging / name)
        if output.exists():
            shutil.rmtree(output)
        staging.replace(output)
    print(f"Prepared bundled Windows x64 PaddleOCR runtime: {output}")


def prepare(output, python, force):
    output = output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    marker_path = output / ".runtime.json"
    expected = current_marker(output, python)
    if not force and marker_path.is_file() and expected:
        try:
            if json.loads(marker_path.read_text(encoding="utf-8")) == expected:
                print(f"PaddleOCR runtime is ready: {output}")
                return
        except (OSError, ValueError):
            pass

    staging = Path(tempfile.mkdtemp(prefix=".paddleocr-runtime-", dir=output.parent))
    try:
        try:
            subprocess.run([str(python), "-m", "venv", str(staging)], check=True)
        except subprocess.CalledProcessError:
            uv = shutil.which("uv")
            if not uv:
                raise RuntimeError(
                    "Python venv/ensurepip is unavailable. Install python3-venv or uv on the build machine."
                )
            subprocess.run(
                [uv, "venv", "--seed", "--clear", "--python", str(python), str(staging)],
                check=True,
            )
        runtime_python = staging / "bin" / "python3"
        environment = dict(os.environ, PIP_CONFIG_FILE=os.devnull)
        subprocess.run(
            [
                str(runtime_python),
                "-I",
                "-m",
                "pip",
                "--isolated",
                "--no-input",
                "--disable-pip-version-check",
                "install",
                "--no-cache-dir",
                "--only-binary=:all:",
                "--index-url",
                "https://pypi.org/simple",
                f"rapidocr=={RAPIDOCR_VERSION}",
                f"onnxruntime=={ONNXRUNTIME_VERSION}",
            ],
            check=True,
            env=environment,
        )
        for name in FILES:
            shutil.copy2(TOOLS / name, staging / name)
        prune_runtime(staging)
        for name, flag in (("run-ocr", ""), ("run-paddle-ocr", " --paddleocr")):
            path = staging / name
            path.write_text(launcher(name, flag), encoding="utf-8")
            path.chmod(0o755)
        marker = current_marker(staging, runtime_python)
        if marker is None:
            raise RuntimeError("PaddleOCR runtime did not expose its Python interpreter")
        (staging / ".runtime.json").write_text(
            json.dumps(marker, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
        )
        if output.exists():
            shutil.rmtree(output)
        staging.replace(output)
        print(f"Prepared bundled PaddleOCR runtime: {output}")
    finally:
        if staging.exists():
            shutil.rmtree(staging)


def main():
    """解析目标平台和构建参数，失败时向打包脚本报告非零退出码。"""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--output",
        type=Path,
        default=Path(__file__).resolve().parent.parent / "build" / "paddleocr-runtime",
    )
    parser.add_argument("--python", type=Path, default=Path("/usr/bin/python3"))
    parser.add_argument("--force", action="store_true")
    parser.add_argument("--target", choices=("linux", "windows-x64"),
                        default="windows-x64" if sys.platform == "win32" else "linux")
    parser.add_argument("--windows-crt", type=Path)
    parser.add_argument("--windows-python-archive", type=Path)
    args = parser.parse_args()
    if args.target == "linux" and sys.platform != "linux":
        parser.error("DEB PaddleOCR runtime can only be prepared on Linux")
    if args.target == "linux" and not args.python.is_file():
        parser.error(f"Python interpreter not found: {args.python}")
    try:
        if args.target == "windows-x64":
            prepare_windows(args.output, args.windows_crt, args.windows_python_archive)
        else:
            prepare(args.output, args.python, args.force)
    except (OSError, subprocess.CalledProcessError, RuntimeError) as error:
        parser.exit(1, f"Unable to prepare the bundled PaddleOCR runtime:\n{error}\n")


if __name__ == "__main__":
    main()
