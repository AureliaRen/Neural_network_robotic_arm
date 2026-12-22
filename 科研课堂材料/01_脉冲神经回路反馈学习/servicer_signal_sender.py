# -*- coding: utf-8 -*-
"""启动 input_output.exe，并通过 TCP 把方向信号发送给 servicer.py。"""

import argparse
import os
import socket
import subprocess
import sys
import time
from pathlib import Path


# 统一终端编码，避免 Windows 控制台把中文提示显示成乱码。
if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")


PROJECT_ROOT = Path(__file__).resolve().parent
DEFAULT_EXE = PROJECT_ROOT / "build_tutorial" / "Release" / "input_output.exe"

# servicer.py 只接受这三个带换行的数字，不能用 left/right/tie 文字。
DIRECTION_MESSAGE = {
    "left": "-1",
    "tie": "0",
    "right": "1",
}


def direction_message(line):
    """把 C++ 输出的方向文字转换成 servicer.py 需要的数字。"""
    text = line.strip()
    return DIRECTION_MESSAGE.get(text)


def port_number(value):
    """检查端口号是否在 TCP 允许的范围内。"""
    port = int(value)
    if not 1 <= port <= 65535:
        raise argparse.ArgumentTypeError("端口号必须在 1 到 65535 之间")
    return port


def send_tcp(message, host, port, timeout):
    """发送一条方向消息；短暂连接失败时最多重试两次。"""
    data = f"{message}\n".encode("utf-8")
    for attempt in range(3):
        try:
            with socket.create_connection((host, port), timeout=timeout) as sock:
                sock.sendall(data)
            print(f"[TCP] 已发送方向={message}，接收端={host}:{port}")
            return True
        except OSError as exc:
            print(f"[TCP] 第 {attempt + 1}/3 次发送失败：{exc}", file=sys.stderr)
            if attempt < 2:
                time.sleep(1 + attempt)
    return False


def run_sender(executable, host, port, timeout):
    """启动 C++ 程序，读取其标准输出并转发方向信号。"""
    if not executable.is_file():
        raise FileNotFoundError(f"找不到可执行文件：{executable}")

    print(f"[启动] {executable}")
    process = subprocess.Popen(
        [str(executable)],
        cwd=str(PROJECT_ROOT),
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,  # 合并错误输出，避免子进程管道被写满后卡住
        text=True,
        encoding="utf-8",
        errors="replace",
        bufsize=1,
    )

    try:
        for line in process.stdout:
            print(line, end="")  # 保留原始日志，方便查看神经网络运行状态
            message = direction_message(line)
            if message is not None:
                send_tcp(message, host, port, timeout)
    except KeyboardInterrupt:
        print("\n[停止] 收到 Ctrl+C")
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()

    return process.returncode


def self_test():
    """验证文字到数字的映射，以及接收端文档中规定的值。"""
    assert direction_message("left") == "-1"
    assert direction_message("tie") == "0"
    assert direction_message("right") == "1"
    assert direction_message("gap") is None
    assert direction_message("training only") is None
    assert direction_message("[decision] left wins: 6, right wins: 3, ties: 1") is None
    assert port_number("9000") == 9000
    try:
        port_number("70000")
    except argparse.ArgumentTypeError:
        pass
    else:
        raise AssertionError("非法端口号应被拒绝")
    print("self-test: PASS")


def main():
    parser = argparse.ArgumentParser(
        description="读取 input_output.exe 的方向并发送给 servicer.py"
    )
    parser.add_argument(
        "--host",
        default=os.getenv("SIGNAL_TCP_HOST", "127.0.0.1"),
        help="servicer.py 所在电脑的 IP；本机运行时保持默认值",
    )
    parser.add_argument(
        "--port",
        type=port_number,
        default=port_number(os.getenv("SIGNAL_TCP_PORT", "9000")),
        help="servicer.py 的 TCP 端口（默认 9000）",
    )
    parser.add_argument(
        "--exe",
        type=Path,
        default=DEFAULT_EXE,
        help=f"input_output 可执行文件路径（默认：{DEFAULT_EXE}）",
    )
    parser.add_argument(
        "--timeout", type=float, default=5.0, help="单次 TCP 连接超时秒数"
    )
    parser.add_argument(
        "--self-test", action="store_true", help="只运行离线自检，不启动程序"
    )
    args = parser.parse_args()

    if args.self_test:
        self_test()
        return 0

    print(f"[TCP] 目标地址：{args.host}:{args.port}")
    return run_sender(args.exe, args.host, args.port, args.timeout)


if __name__ == "__main__":
    raise SystemExit(main())
