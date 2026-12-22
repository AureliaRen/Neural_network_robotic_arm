# -*- coding: utf-8 -*-
"""启动 SNN，并把神经网络 turn 指令发回虚拟机械臂输入源。"""

import argparse
import socket
import subprocess
import sys
import time
from pathlib import Path

from servicer_signal_sender import (
    DEFAULT_EXE,
    PROJECT_ROOT,
    port_number,
)


if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")


ACTION_MESSAGE = {
    "turn left": "-1",
    "turn none": "0",
    "turn right": "1",
}


def action_message(line):
    """只转发最终决策，忽略线索方向和训练日志。"""
    return ACTION_MESSAGE.get(line.strip())


def send_action(message, host, port, timeout):
    """成功时不打印，避免污染命令输出；失败才报告到 stderr。"""
    data = f"{message}\n".encode("utf-8")
    for attempt in range(3):
        try:
            with socket.create_connection((host, port), timeout=timeout) as sock:
                sock.sendall(data)
            return True
        except OSError as exc:
            if attempt == 2:
                print(f"[TCP] 发送失败：{exc}", file=sys.stderr)
            else:
                time.sleep(0.5)
    return False


def stop_process(process):
    if process is None or process.poll() is not None:
        return
    process.terminate()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()


def run_combined(args):
    if not args.exe.is_file():
        raise FileNotFoundError(f"找不到可执行文件：{args.exe}")
    nn_process = None
    try:
        print(f"[SNN] 启动 {args.exe}")
        nn_process = subprocess.Popen(
            [str(args.exe)],
            cwd=str(PROJECT_ROOT),
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
            bufsize=1,
        )

        for line in nn_process.stdout:
            print(line, end="")
            message = action_message(line)
            if message is not None:
                send_action(
                    message,
                    args.arm_host,
                    args.port,
                    args.tcp_timeout,
                )
    except KeyboardInterrupt:
        print("\n[停止] 收到 Ctrl+C")
    finally:
        stop_process(nn_process)
    return nn_process.returncode if nn_process is not None else 1


def self_test():
    assert action_message("turn left") == "-1"
    assert action_message("turn none") == "0"
    assert action_message("turn right") == "1"
    assert action_message("left") is None
    assert action_message("right") is None
    assert action_message("tie") is None
    assert action_message("training only") is None
    print("self-test: PASS")
    return 0


def main():
    parser = argparse.ArgumentParser(
        description="启动 SNN 和虚拟机械臂，只转发 turn 决策"
    )
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--arm-host", default="127.0.0.1")
    parser.add_argument(
        "--port",
        type=port_number,
        default=9000,
        help="虚拟机械臂 TCP 端口",
    )
    parser.add_argument("--tcp-timeout", type=float, default=2.0)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()

    if args.self_test:
        return self_test()
    return run_combined(args)


if __name__ == "__main__":
    raise SystemExit(main())
