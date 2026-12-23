"""Set up the ESP32-S3 Router CSI example, record its serial output or detect walking live."""

import argparse
import csv
from datetime import datetime
from hashlib import file_digest
import json
import math
import os
from pathlib import Path
import re
import sys
from tempfile import TemporaryFile
from time import monotonic
import tomllib

from analysis.replay_csi import parse_record
from analysis.walk_detection import LiveDetector, add_rule_arguments, describe, describe_rule
from recording.deploy import deploy, deploy_monitor
from recording.walk import WALK_CAPTURE_SECONDS, WalkGuide


CONFIG_PATH = Path(__file__).resolve().parents[1] / "config.toml"
BAUD_RATE = 921600
READY_TIMEOUT = 15
COUNTDOWN_SECONDS = 10


def read_config(path):
    if not path.is_file():
        raise ValueError(f"找不到 {path}。請將 config.example.toml 複製為 config.toml 後填寫。")
    with path.open("rb") as config_file:
        config = tomllib.load(config_file)
    serial_config = config.get("serial", {})
    port = serial_config.get("port") if isinstance(serial_config, dict) else None
    if not isinstance(port, str) or not port.strip():
        raise ValueError("請在 [serial] 設定 port，例如 COM12。")
    return port.strip(), config.get("wifi", {})


def validate_wifi(wifi):
    ssid = wifi.get("ssid") if isinstance(wifi, dict) else None
    password = wifi.get("password") if isinstance(wifi, dict) else None
    if not isinstance(ssid, str) or not 1 <= len(ssid.encode("utf-8")) <= 32 or not ssid.isprintable():
        raise ValueError("請在 [wifi] 填入 1 至 32 bytes 的 Wi-Fi SSID。")
    if (not isinstance(password, str) or not 8 <= len(password) <= 63
            or not password.isascii() or not password.isprintable()):
        raise ValueError("請輸入 8 至 63 個可顯示 ASCII 字元的 WPA2-Personal 密碼。")
    return ssid, password


def valid_csi_line(line):
    if not line.startswith(b"CSI_DATA,") or not line.endswith(b"\n"):
        return False
    try:
        parse_record(line.rstrip(b"\r\n"))
    except (ValueError, csv.Error):
        return False
    return True


def read_chunk(port):
    return port.read(min(max(port.in_waiting, 1), 65536))


def wait_for_csi(port):
    deadline = monotonic() + READY_TIMEOUT
    pending = b""
    while monotonic() < deadline:
        *lines, pending = (pending + read_chunk(port)).split(b"\n")
        if any(valid_csi_line(line + b"\n") for line in lines):
            return
        if len(pending) > 4096:
            pending = b""
    raise RuntimeError(f"{READY_TIMEOUT} 秒內未收到有效 CSI。請確認板上韌體、Wi-Fi 與 COM 埠。")


def countdown(port):
    deadline = monotonic() + COUNTDOWN_SECONDS
    for remaining in range(COUNTDOWN_SECONDS, 0, -1):
        print(f"{remaining:2d} 秒後開始錄製", flush=True)
        while monotonic() < deadline - remaining + 1:
            # Drain warm-up data so that it never enters the saved recording.
            read_chunk(port)


def capture(port, directory, seconds, label, guide=None):
    port.reset_input_buffer()
    started_at = datetime.now().astimezone()
    capture_id = started_at.strftime("%Y%m%d-%H%M%S-%f")
    suffix = re.sub(r"[^\w-]+", "-", label).strip("-_")[:40]
    if suffix:
        capture_id += f"-{suffix}"
    raw_path = directory / f"csi-serial-{capture_id}.log"
    meta_path = directory / f"capture-{capture_id}.json"
    print(f"正在錄製至 {raw_path}", flush=True)

    status = "complete"
    error = None
    with raw_path.open("xb") as raw:
        started_at = datetime.now().astimezone()
        start = monotonic()
        try:
            if guide is not None:
                guide.start()
            elapsed = monotonic() - start
            while elapsed < seconds:
                if guide is not None:
                    guide.update(elapsed)
                raw.write(read_chunk(port))
                elapsed = monotonic() - start
        except KeyboardInterrupt:
            status = "interrupted"
        except OSError as exc:
            status = "failed"
            error = str(exc)
        finally:
            duration = monotonic() - start

    with raw_path.open("rb") as raw:
        checksum = file_digest(raw, "sha256").hexdigest()
        raw.seek(0)
        if status == "complete" and not any(valid_csi_line(line) for line in raw):
            status = "no_csi"
    metadata = {
        "port": port.port,
        "baud_setting": port.baudrate,
        "start_local": started_at.isoformat(timespec="milliseconds"),
        "capture_seconds": duration,
        "requested_seconds": seconds,
        "bytes": raw_path.stat().st_size,
        "sha256": checksum,
        "status": status,
        "label": label or None,
    }
    if guide is not None:
        metadata["walk_annotations"] = guide.finish()
    with meta_path.open("x", encoding="utf-8") as output:
        json.dump(metadata, output, ensure_ascii=False, indent=2)
        output.write("\n")
    print(f"錄製時間 {duration:.2f} 秒，原始檔 {metadata['bytes']:,} bytes。\n擷取資訊：{meta_path}")
    if status == "interrupted":
        print("錄製已中斷，已保留部分資料。", file=sys.stderr)
        return 130
    if status != "complete":
        raise RuntimeError(error or "錄製檔中沒有完整的有效 CSI，已保留原始內容。")
    return 0


def play_completion_sound():
    try:
        import winsound

        winsound.Beep(1200, 400)
    except (ImportError, RuntimeError):
        print("\a", end="", flush=True)


def record(port_name, label):
    destination = input("儲存資料夾：").strip().strip('"')
    if not destination:
        raise ValueError("請輸入儲存資料夾。")
    directory = Path(os.path.expandvars(destination)).expanduser().resolve()
    try:
        seconds = float(input("錄製秒數：").strip())
    except ValueError as exc:
        raise ValueError("錄製秒數必須為大於 0 的數值。") from exc
    if not math.isfinite(seconds) or seconds <= 0:
        raise ValueError("錄製秒數必須為大於 0 的有限數值。")
    return record_session(port_name, directory, seconds, label)


def record_walk(port_name, directory, label):
    try:
        import msvcrt
    except ImportError as exc:
        raise RuntimeError("走動標記需要 Windows 的互動式終端機。") from exc
    if not sys.stdin.isatty() or not sys.stdout.isatty():
        raise RuntimeError("請在可接收空白鍵並顯示計時的 PowerShell 視窗執行。")
    print(f"走動補錄 {WALK_CAPTURE_SECONDS} 秒。保持此視窗焦點，開始和停止走動時各輕按一次空白鍵。")
    return record_session(port_name, directory, WALK_CAPTURE_SECONDS, label, WalkGuide(msvcrt))


def open_port(port_name):
    try:
        import serial
    except ImportError as exc:
        raise RuntimeError("請安裝 pyserial，或使用 ESP-IDF 的 Python 虛擬環境。") from exc
    print(f"等待 {port_name} 的 CSI_DATA…", flush=True)
    port = serial.Serial(baudrate=BAUD_RATE, timeout=0.05)
    port.port = port_name
    port.dtr = False
    port.rts = False
    return port


def detect(port_name, threshold, csi_threshold, mode):
    with open_port(port_name) as port:
        port.reset_input_buffer()
        wait_for_csi(port)
        print(f"開始判定：{describe_rule(threshold, csi_threshold, mode)}\n"
              "每 2 秒輸出一次，按 Ctrl+C 結束。", flush=True)
        detector = LiveDetector(threshold, csi_threshold=csi_threshold, mode=mode)
        while True:
            for window in detector.feed(read_chunk(port)):
                print(f"{datetime.now():%H:%M:%S}｜{describe(window)}", flush=True)


def record_session(port_name, directory, seconds, label, guide=None):
    directory.mkdir(parents=True, exist_ok=True)
    with TemporaryFile(dir=directory) as writable:
        writable.write(b"\n")

    port = open_port(port_name)
    with port:
        port.reset_input_buffer()
        wait_for_csi(port)
        countdown(port)
        result = capture(port, directory, seconds, label, guide)
    if result == 0:
        print("錄製完成。")
        play_completion_sound()
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", type=Path, default=CONFIG_PATH, help="設定檔路徑")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("setup", help="編譯並燒錄 ESP32-S3 的 Router CSI 韌體")
    commands.add_parser("setup-monitor",
                        help="編譯並燒錄獨立運作的走動監控韌體（板上判定、觸發輸出與網頁）")
    record_parser = commands.add_parser("record", help="驗證 CSI 後倒數錄製")
    record_parser.add_argument("--label", default="", help="選填場次標籤，例如 still-01")
    walk_parser = commands.add_parser("record-walk", help="按移交流程錄製並以空白鍵標記走動")
    walk_parser.add_argument("--output", type=Path, default=Path("captures/handoff/source"),
                             help="儲存資料夾，預設為 captures/handoff/source")
    walk_parser.add_argument("--label", default="handoff-src-pass", help="選填場次標籤")
    detect_parser = commands.add_parser("detect", help="即時讀取 CSI，每 2 秒判定一次是否有人走動")
    add_rule_arguments(detect_parser)
    args = parser.parse_args()

    try:
        port, wifi = read_config(args.config)
        if args.command == "setup":
            deploy(port, *validate_wifi(wifi))
            return 0
        if args.command == "setup-monitor":
            deploy_monitor(port, *validate_wifi(wifi))
            return 0
        if args.command == "detect":
            return detect(port, args.threshold, args.csi_threshold, args.mode)
        if args.command == "record-walk":
            return record_walk(port, args.output.expanduser().resolve(), args.label)
        return record(port, args.label)
    except (OSError, ValueError, RuntimeError, EOFError) as exc:
        print(f"錯誤：{exc}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("\n已取消。", file=sys.stderr)
        return 130


if __name__ == "__main__":
    raise SystemExit(main())
