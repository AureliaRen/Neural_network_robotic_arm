# -*- coding: utf-8 -*-
"""用虚拟机械臂生成 DIR 输入，并接收 SNN 转向指令形成闭环。"""

import argparse
import csv
import socket
import sys
from datetime import datetime
from pathlib import Path

from virtual_robot_arm import ArmState, parse_action, port_number


if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")


DIR_VALUE = {"left": -1, "center": 0, "right": 1}


def receive_action(server):
    """阻塞等待一个转向指令；无效消息返回 None。"""
    conn, _ = server.accept()
    with conn:
        data = b""
        while b"\n" not in data:
            chunk = conn.recv(1024)
            if not chunk:
                break
            data += chunk
        for line in data.splitlines():
            action = parse_action(line.decode("utf-8", "replace"))
            if action is not None:
                return action
    return None


def emit_direction(arm):
    """向 C++ 输出当前线索相对机械臂的位置。"""
    cue = arm.cue_name()
    print(f"DIR,{DIR_VALUE[cue]}", flush=True)


def run(args):
    arm = ArmState(
        position=args.start,
        cue=args.cue,
        step=args.step,
        tolerance=args.tolerance,
        limit=args.limit,
    )
    csv_file = open(args.csv, "w", newline="", encoding="utf-8")
    writer = csv.writer(csv_file)
    writer.writerow(
        [
            "time",
            "action",
            "position_before",
            "position_after",
            "cue_before",
            "cue_after",
            "toward",
            "entered",
            "boundary",
        ]
    )

    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as server:
        server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        server.bind((args.host, args.port))
        server.listen()
        print(f"[ARM-SOURCE] 监听 {args.host}:{args.port}", file=sys.stderr, flush=True)

        emit_direction(arm)
        completed = 0
        next_side = 1
        try:
            while args.cycles == 0 or completed < args.cycles:
                action = receive_action(server)
                if action is None:
                    continue
                print(f"[ARM-SOURCE] 收到转向={action}", file=sys.stderr, flush=True)

                cue_before = arm.cue
                result = arm.move(action)
                writer.writerow(
                    [
                        datetime.now().isoformat(timespec="milliseconds"),
                        result["action"],
                        result["before"],
                        result["after"],
                        cue_before,
                        arm.cue,
                        int(result["toward"]),
                        int(result["entered"]),
                        int(result["boundary"]),
                    ]
                )
                csv_file.flush()
                emit_direction(arm)
                completed += 1

                # 线索保持不动；重合后把机械臂交替放到线索两侧
                if result["entered"]:
                    target_position = (
                        arm.cue + next_side * args.post_arrival_offset
                    )
                    if abs(target_position) > args.limit:
                        next_side *= -1
                        target_position = (
                            arm.cue + next_side * args.post_arrival_offset
                        )
                    arm.position = target_position
                    next_side *= -1
                    emit_direction(arm)
        except (BrokenPipeError, KeyboardInterrupt):
            pass
        finally:
            csv_file.close()
            print(
                f"[ARM-SOURCE] 完成 {completed} 个转向周期，"
                f"到位 {arm.stats.arrivals} 次",
                file=sys.stderr,
                flush=True,
            )
    return 0


def main():
    parser = argparse.ArgumentParser(
        description="虚拟机械臂 DIR 输入源与 SNN 转向闭环"
    )
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=port_number, default=9000)
    parser.add_argument("--start", type=float, default=-4.0)
    parser.add_argument("--cue", type=float, default=0.0)
    parser.add_argument("--step", type=float, default=1.0)
    parser.add_argument("--tolerance", type=float, default=0.25)
    parser.add_argument("--limit", type=float, default=12.0)
    parser.add_argument(
        "--post-arrival-offset",
        type=float,
        default=1.0,
        help="线索保持不动，到达后机械臂放到线索两侧的距离",
    )
    parser.add_argument(
        "--cycles",
        type=int,
        default=500,
        help="转向周期数；0 表示一直运行",
    )
    parser.add_argument(
        "--csv",
        type=Path,
        default=Path("v1_arm_loop_log.csv"),
    )
    args = parser.parse_args()
    if (
        args.step <= 0
        or args.tolerance < 0
        or args.limit <= 0
        or args.post_arrival_offset <= args.tolerance
        or args.post_arrival_offset > args.limit
    ):
        parser.error(
            "step、limit 必须大于 0，tolerance 不能为负，"
            "post-arrival-offset 必须大于 tolerance 且不超过 limit"
        )
    return run(args)


if __name__ == "__main__":
    raise SystemExit(main())
