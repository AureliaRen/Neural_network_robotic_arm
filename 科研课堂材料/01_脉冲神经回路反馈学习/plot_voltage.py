"""读取神经元状态记录，绘制电压随时间变化的曲线。"""

import argparse
import math
from pathlib import Path


# 默认使用本次模拟生成的数据；也可以运行时通过参数换成其他文件。
DEFAULT_MONITOR = Path(
    r"D:\snnplatform\net_package-main\tutorial_output\single_izhikevich_lts\monitor.txt"
)
DEFAULT_OUTPUT = Path(__file__).resolve().with_name("voltage_time_lts.png")


def read_voltage(file_path, neuron_id, dt_ms):
    """读取时间步和电压，并把时间步换算成毫秒。"""
    times_ms = []
    voltages_mv = []

    # utf-8-sig 同时兼容普通文本和带编码标记的文本。
    with file_path.open("r", encoding="utf-8-sig") as source:
        for line_number, line in enumerate(source, start=1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            fields = line.split()  # 自动按空格或制表符分列。
            if len(fields) < 3:
                raise ValueError(f"第 {line_number} 行不足三列，无法读取电压。")
            try:
                # 文件第 1 列是时间步，第 2 列是神经元编号，第 3 列是电压。
                step = int(fields[0])
                recorded_neuron_id = int(fields[1])
                voltage = float(fields[2])
            except ValueError as error:
                raise ValueError(f"第 {line_number} 行的前三列不是有效数值。") from error

            # 多个神经元共用一份记录时，只绘制用户选中的那个。
            if recorded_neuron_id != neuron_id:
                continue
            if step < 0 or not math.isfinite(voltage):
                raise ValueError(f"第 {line_number} 行包含负时间步或无效电压。")
            time_ms = step * dt_ms
            if not math.isfinite(time_ms):
                raise ValueError(f"第 {line_number} 行的时间超出有效范围。")
            if times_ms and time_ms <= times_ms[-1]:
                raise ValueError(f"第 {line_number} 行的时间重复或未按先后顺序排列。")
            times_ms.append(time_ms)
            voltages_mv.append(voltage)

    if len(times_ms) < 2:
        raise ValueError(f"神经元 {neuron_id} 的有效记录不足两行，无法绘制曲线。")
    return times_ms, voltages_mv


def main():
    parser = argparse.ArgumentParser(description="从状态记录生成神经元电压—时间曲线。")
    parser.add_argument("--monitor", type=Path, default=DEFAULT_MONITOR, help="状态记录文件路径")
    parser.add_argument("--dt", type=float, default=0.1, help="每个时间步的毫秒数，默认 0.1")
    parser.add_argument("--neuron", type=int, default=0, help="要绘制的神经元编号，默认 0")
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT, help="输出图片路径")
    parser.add_argument("--show", action="store_true", help="保存图片后打开可缩放的绘图窗口")
    args = parser.parse_args()
    if not math.isfinite(args.dt) or args.dt <= 0:
        parser.error("时间步长必须是大于零的有限数值。")
    if args.neuron < 0:
        parser.error("神经元编号不能小于零。")

    try:
        times_ms, voltages_mv = read_voltage(args.monitor, args.neuron, args.dt)
    except (OSError, ValueError) as error:
        parser.exit(1, f"读取失败：{error}\n")

    try:
        import matplotlib
    except ImportError:
        parser.exit(1, "缺少绘图库，请先运行：python -m pip install matplotlib\n")

    # 默认只生成图片，便于从终端或没有图形界面的环境运行。
    if not args.show:
        matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib import font_manager

    # 优先使用系统已有的中文字体，避免图中的汉字显示成方框。
    available_fonts = {font.name for font in font_manager.fontManager.ttflist}
    for font_name in ("Microsoft YaHei", "SimHei", "Noto Sans CJK SC", "PingFang SC"):
        if font_name in available_fonts:
            plt.rcParams["font.sans-serif"] = [font_name]
            break
    plt.rcParams["axes.unicode_minus"] = False

    fig, ax = plt.subplots(figsize=(11, 5.4), dpi=160)
    fig.subplots_adjust(left=0.095, right=0.97, bottom=0.21, top=0.79)
    fig.set_facecolor("white")
    fig.text(0.095, 0.92, "单神经元电压随时间变化", fontsize=20, weight="bold", color="#172B4D")
    fig.text(
        0.095, 0.85,
        f"神经元 {args.neuron}   ·   每步 {args.dt:g} 毫秒   ·   {len(times_ms)} 个采样点",
        fontsize=11, color="#526378",
    )

    # 直接连接记录点，不平滑曲线，也不人为添加文件中没有的尖峰。
    ax.plot(times_ms, voltages_mv, color="#2563EB", linewidth=1.45)
    ax.set_xlabel("时间（毫秒）", fontsize=12, labelpad=10)
    ax.set_ylabel("膜电位（毫伏）", fontsize=12, labelpad=10)
    ax.set_xlim(times_ms[0], times_ms[-1])
    ax.margins(y=0.1)
    ax.set_axisbelow(True)
    ax.grid(axis="y", color="#E2E8F0", linewidth=0.8)
    ax.tick_params(axis="both", labelsize=10, colors="#475569", length=3)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    for side in ("bottom", "left"):
        ax.spines[side].set_color("#CBD5E1")
    fig.text(
        0.095, 0.065,
        "依据原始记录绘制；本模型放电后会重置电压，图中不补画未记录的尖峰。",
        fontsize=10, color="#64748B",
    )

    # 默认将图片保存到本脚本旁边，不改动输入文件。
    args.output.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(args.output, dpi=220, facecolor="white")
    print(f"图片已保存：{args.output.resolve()}")
    print(f"采样点：{len(times_ms)}；时间范围：{times_ms[0]:g}～{times_ms[-1]:g} 毫秒")
    print(f"记录电压范围：{min(voltages_mv):.3f}～{max(voltages_mv):.3f} 毫伏")
    if args.show:
        plt.show()
    plt.close(fig)


if __name__ == "__main__":
    main()
