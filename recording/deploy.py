"""Build the pinned Router CSI example outside the repository and flash it."""

import json
import os
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory


UPSTREAM_URL = "https://github.com/espressif/esp-csi.git"
UPSTREAM_REVISION = "8633d67152db2808f141cc1595970aa9cf406045"
EXAMPLE = "examples/get-started/csi_recv_router"
PATCH = Path(__file__).with_name("firmware") / "csi_recv_router-idf-6.1.patch"


def prepare_project(project):
    if project.is_dir():
        return

    project.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=project.parent) as directory:
        staging = Path(directory)
        checkout = staging / "esp-csi"
        commands = [
            ["init", "--quiet"],
            ["config", "core.autocrlf", "false"],
            ["remote", "add", "origin", UPSTREAM_URL],
            ["config", "remote.origin.promisor", "true"],
            ["config", "remote.origin.partialclonefilter", "blob:none"],
            ["sparse-checkout", "set", EXAMPLE],
            ["fetch", "--depth", "1", "--filter=blob:none", "origin", UPSTREAM_REVISION],
            ["checkout", "--quiet", "--detach", "FETCH_HEAD"],
            ["apply", str(PATCH)],
        ]
        checkout.mkdir()
        for command in commands:
            subprocess.run(["git", *command], cwd=checkout, check=True)
        ready = staging / project.name
        shutil.copytree(checkout / EXAMPLE, ready)
        ready.rename(project)


def wifi_settings(sdkconfig, ssid, password):
    lines = sdkconfig.read_text(encoding="utf-8-sig").splitlines()
    for key, value in (("CONFIG_EXAMPLE_WIFI_SSID", ssid), ("CONFIG_EXAMPLE_WIFI_PASSWORD", password)):
        indices = [index for index, line in enumerate(lines) if line.startswith(key + "=")]
        if len(indices) != 1:
            raise RuntimeError(f"找不到唯一的 {key} 設定。")
        lines[indices[0]] = f"{key}={json.dumps(value, ensure_ascii=False)}"

    temporary = sdkconfig.with_suffix(".tmp")
    temporary.write_text("\n".join(lines) + "\n", encoding="utf-8")
    temporary.replace(sdkconfig)


def deploy(port, ssid, password):
    idf_path = os.environ.get("IDF_PATH")
    idf_python_env = os.environ.get("IDF_PYTHON_ENV_PATH")
    if not idf_path or not idf_python_env:
        raise RuntimeError("請先開啟已啟用 ESP-IDF 的 PowerShell，再執行 setup。")
    idf = Path(idf_path) / "tools" / "idf.py"
    idf_python = Path(idf_python_env) / ("Scripts/python.exe" if os.name == "nt" else "bin/python")

    if not idf.is_file() or not idf_python.is_file():
        raise RuntimeError("找不到 ESP-IDF 工具或 Python 虛擬環境，請重新啟用 ESP-IDF。")

    local_root = Path(os.environ.get("LOCALAPPDATA", Path.home()))
    project = local_root / "Espressif/projects/wifi-csi-cli/csi_recv_router"
    env = {**os.environ, "PYTHONUTF8": "1"}
    try:
        print("準備官方 Router CSI 範例…", flush=True)
        prepare_project(project)
    except subprocess.CalledProcessError as exc:
        raise RuntimeError("無法下載或套用官方範例補丁，請檢查 Git 與網路。") from exc

    sdkconfig = project / "sdkconfig"
    if not sdkconfig.is_file():
        run_idf(idf_python, idf, project, env, "set-target.log", "set-target", "esp32s3")
    wifi_settings(sdkconfig, ssid, password)
    print("編譯 ESP32-S3 韌體…", flush=True)
    run_idf(idf_python, idf, project, env, "build.log", "build")
    print(f"燒錄至 {port}…", flush=True)
    run_idf(idf_python, idf, project, env, "flash.log", "-p", port, "flash")
    print(f"燒錄完成。可以執行 record。\n本機建置與日誌目錄：{project}")


def run_idf(python, idf, project, env, log_name, *args):
    log_path = project / log_name
    with log_path.open("wb") as log:
        process = subprocess.run([str(python), str(idf), *args], cwd=project, env=env,
                                 stdout=log, stderr=subprocess.STDOUT)
    if process.returncode:
        raise RuntimeError(f"ESP-IDF {args[-1]} 失敗（結束碼 {process.returncode}）。請在本機檢查 {log_path}")
