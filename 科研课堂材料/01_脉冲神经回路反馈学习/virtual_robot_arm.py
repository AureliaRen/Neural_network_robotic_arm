# -*- coding: utf-8 -*-
"""接收 SNN 转向指令，用二维虚拟单关节机械臂检验学习结果。"""

import argparse
import csv
import math
import socket
import sys
import threading
import time
from dataclasses import dataclass, field
from datetime import datetime
from pathlib import Path


if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")


TURN_LEFT = -1
TURN_NONE = 0
TURN_RIGHT = 1


def port_number(value):
    """检查 TCP 端口是否合法。"""
    port = int(value)
    if not 1 <= port <= 65535:
        raise argparse.ArgumentTypeError("端口号必须在 1 到 65535 之间")
    return port


def parse_action(message):
    """兼容整数协议和直接输入的 turn 文字。"""
    text = message.strip().lower()
    mapping = {
        "-1": TURN_LEFT,
        "0": TURN_NONE,
        "1": TURN_RIGHT,
        "turn left": TURN_LEFT,
        "turn none": TURN_NONE,
        "turn right": TURN_RIGHT,
    }
    return mapping.get(text)


@dataclass
class ArmStats:
    moves: int = 0
    left_turns: int = 0
    right_turns: int = 0
    no_turns: int = 0
    toward_moves: int = 0
    arrivals: int = 0
    boundaries: int = 0
    error_sum: float = 0.0

    def mean_error(self):
        return self.error_sum / self.moves if self.moves else 0.0


@dataclass
class ArmState:
    position: float
    cue: float
    step: float
    tolerance: float
    limit: float
    stats: ArmStats = field(default_factory=ArmStats)
    last_text: str = "等待转向指令"

    def cue_name(self):
        """根据当前位置和线索位置得到 LEFT/CENTER/RIGHT。"""
        if abs(self.cue - self.position) <= self.tolerance:
            return "center"
        return "left" if self.cue < self.position else "right"

    def move(self, action):
        """执行一次离散旋转，并返回本步状态。"""
        before = self.position
        was_inside = self.cue_name() == "center"

        if action == TURN_LEFT:
            requested = before - self.step
        elif action == TURN_RIGHT:
            requested = before + self.step
        else:
            requested = before

        after = max(-self.limit, min(self.limit, requested))
        distance_before = abs(self.cue - before)
        distance_after = abs(self.cue - after)
        entered = not was_inside and distance_after <= self.tolerance
        toward = distance_after < distance_before

        self.position = after
        self.stats.moves += 1
        self.stats.error_sum += distance_after
        if action == TURN_LEFT:
            self.stats.left_turns += 1
        elif action == TURN_RIGHT:
            self.stats.right_turns += 1
        else:
            self.stats.no_turns += 1
        self.stats.toward_moves += int(toward)
        self.stats.arrivals += int(entered)
        self.stats.boundaries += int(after != requested)

        action_name = {
            TURN_LEFT: "left",
            TURN_NONE: "none",
            TURN_RIGHT: "right",
        }[action]
        self.last_text = (
            f"turn {action_name}: {before:.2f} -> {after:.2f}, "
            f"cue={self.cue_name()}, toward={'yes' if toward else 'no'}, "
            f"arrival={'yes' if entered else 'no'}"
        )
        return {
            "action": action_name,
            "before": before,
            "after": after,
            "cue": self.cue_name(),
            "toward": toward,
            "entered": entered,
            "boundary": after != requested,
            "distance_before": distance_before,
            "distance_after": distance_after,
        }


class ArmServer:
    """真实 servicer.py 的最小虚拟替代品，不返回确认包。"""

    def __init__(self, state, host, port, csv_path):
        self.state = state
        self.host = host
        self.port = port
        self.lock = threading.Lock()
        self.stop_event = threading.Event()
        self.csv_file = None
        self.csv_writer = None
        if csv_path:
            self.csv_file = open(csv_path, "w", newline="", encoding="utf-8")
            self.csv_writer = csv.writer(self.csv_file)
            self.csv_writer.writerow(
                [
                    "time",
                    "action",
                    "position_before",
                    "position_after",
                    "cue",
                    "toward",
                    "entered",
                    "boundary",
                    "distance_before",
                    "distance_after",
                ]
            )

    def close(self):
        self.stop_event.set()
        if self.csv_file:
            self.csv_file.close()
            self.csv_file = None

    def handle_message(self, message):
        action = parse_action(message)
        if action is None:
            print(f"[ARM] 忽略无效指令：{message!r}", flush=True)
            return

        with self.lock:
            result = self.state.move(action)
            text = self.state.last_text
            if self.csv_writer:
                self.csv_writer.writerow(
                    [
                        datetime.now().isoformat(timespec="milliseconds"),
                        result["action"],
                        result["before"],
                        result["after"],
                        result["cue"],
                        int(result["toward"]),
                        int(result["entered"]),
                        int(result["boundary"]),
                        result["distance_before"],
                        result["distance_after"],
                    ]
                )
                self.csv_file.flush()
        print(f"[ARM] {text}", flush=True)

    def serve_forever(self):
        """持续接收发送端短连接；每条消息以换行结束。"""
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as server:
            server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            server.bind((self.host, self.port))
            server.listen()
            server.settimeout(0.5)
            print(f"[ARM] 虚拟机械臂监听 {self.host}:{self.port}", flush=True)

            while not self.stop_event.is_set():
                try:
                    conn, addr = server.accept()
                except socket.timeout:
                    continue
                with conn:
                    conn.settimeout(2.0)
                    data = b""
                    try:
                        while True:
                            chunk = conn.recv(1024)
                            if not chunk:
                                break
                            data += chunk
                            if b"\n" in data:
                                break
                    except OSError as exc:
                        print(f"[ARM] 接收失败：{exc}", flush=True)
                        continue

                    for raw_line in data.splitlines():
                        message = raw_line.decode("utf-8", "replace").strip()
                        if message:
                            self.handle_message(message)

    def snapshot(self):
        with self.lock:
            return (
                self.state.position,
                self.state.cue,
                self.state.limit,
                self.state.last_text,
                self.state.stats,
            )


def print_summary(state):
    stats = state.stats
    toward_rate = stats.toward_moves / stats.moves if stats.moves else 0.0
    print(
        "\n[ARM 汇总] "
        f"动作={stats.moves}, 左转={stats.left_turns}, "
        f"右转={stats.right_turns}, 不转={stats.no_turns}, "
        f"靠近比例={toward_rate:.1%}, 到位次数={stats.arrivals}, "
        f"平均误差={stats.mean_error():.3f}",
        flush=True,
    )


def run_headless(server):
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\n[ARM] 收到 Ctrl+C", flush=True)
    finally:
        server.close()


def run_gui(server):
    try:
        import tkinter as tk
    except ImportError:
        print("[ARM] 缺少 tkinter，请使用 --headless", file=sys.stderr)
        return 2

    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    root = tk.Tk()
    root.title("SNN 虚拟机械臂学习检验")
    canvas = tk.Canvas(root, width=720, height=460, bg="white")
    canvas.pack(fill="both", expand=True)

    def close():
        server.close()
        root.destroy()

    root.protocol("WM_DELETE_WINDOW", close)

    def draw():
        position, cue, limit, text, stats = server.snapshot()
        canvas.delete("all")
        pivot_x, pivot_y, radius = 360, 380, 280

        def endpoint(value):
            angle = math.radians(value / limit * 60.0)
            return (
                pivot_x + radius * math.sin(angle),
                pivot_y - radius * math.cos(angle),
            )

        cue_x, cue_y = endpoint(cue)
        arm_x, arm_y = endpoint(position)
        canvas.create_oval(
            pivot_x - 12,
            pivot_y - 12,
            pivot_x + 12,
            pivot_y + 12,
            fill="#444444",
        )
        canvas.create_line(
            pivot_x, pivot_y, cue_x, cue_y, fill="#d62728", width=4, dash=(8, 5)
        )
        canvas.create_oval(
            cue_x - 8, cue_y - 8, cue_x + 8, cue_y + 8, fill="#d62728"
        )
        canvas.create_line(
            pivot_x, pivot_y, arm_x, arm_y, fill="#1565c0", width=12
        )
        canvas.create_oval(
            arm_x - 12, arm_y - 12, arm_x + 12, arm_y + 12, fill="#1565c0"
        )
        canvas.create_text(
            18,
            18,
            anchor="nw",
            text=(
                f"位置：{position:.2f}    线索：{cue:.2f}\n"
                f"动作：{text}\n"
                f"靠近：{stats.toward_moves}/{stats.moves}    "
                f"到位：{stats.arrivals}    平均误差：{stats.mean_error():.3f}"
            ),
            font=("Microsoft YaHei UI", 12),
        )
        canvas.create_text(
            cue_x,
            cue_y - 20,
            text="线索",
            fill="#d62728",
            font=("Microsoft YaHei UI", 11, "bold"),
        )
        root.after(50, draw)

    draw()
    root.mainloop()
    server.close()
    return 0


def self_test():
    assert parse_action("-1") == TURN_LEFT
    assert parse_action("0") == TURN_NONE
    assert parse_action("1") == TURN_RIGHT
    assert parse_action("turn left") == TURN_LEFT
    assert parse_action("turn none") == TURN_NONE
    assert parse_action("turn right") == TURN_RIGHT
    assert parse_action("left") is None

    arm = ArmState(position=-4.0, cue=0.0, step=1.0, tolerance=0.25, limit=12.0)
    assert arm.cue_name() == "right"
    result = arm.move(TURN_RIGHT)
    assert result["toward"] and not result["entered"]
    for _ in range(3):
        result = arm.move(TURN_RIGHT)
    assert result["entered"] and arm.position == 0.0
    print("self-test: PASS")
    return 0


def main():
    parser = argparse.ArgumentParser(
        description="接收 SNN turn 指令并驱动二维虚拟机械臂"
    )
    parser.add_argument("--host", default="127.0.0.1", help="监听地址")
    parser.add_argument("--port", type=port_number, default=9000, help="监听端口")
    parser.add_argument("--start", type=float, default=-4.0, help="初始角位置")
    parser.add_argument("--cue", type=float, default=0.0, help="线索角位置")
    parser.add_argument("--step", type=float, default=1.0, help="每次转向步长")
    parser.add_argument(
        "--tolerance", type=float, default=0.25, help="判断到达线索的容差"
    )
    parser.add_argument("--limit", type=float, default=12.0, help="角位置边界")
    parser.add_argument(
        "--csv",
        type=Path,
        default=Path("virtual_arm_log.csv"),
        help="动作记录 CSV",
    )
    parser.add_argument("--headless", action="store_true", help="不显示图形窗口")
    parser.add_argument("--self-test", action="store_true", help="只运行离线自检")
    args = parser.parse_args()

    if args.self_test:
        return self_test()
    if args.step <= 0 or args.tolerance < 0 or args.limit <= 0:
        parser.error("step 必须大于 0，tolerance 不能为负，limit 必须大于 0")

    state = ArmState(
        position=args.start,
        cue=args.cue,
        step=args.step,
        tolerance=args.tolerance,
        limit=args.limit,
    )
    server = ArmServer(state, args.host, args.port, args.csv)
    try:
        return run_headless(server) if args.headless else run_gui(server)
    finally:
        print_summary(state)


if __name__ == "__main__":
    raise SystemExit(main())
