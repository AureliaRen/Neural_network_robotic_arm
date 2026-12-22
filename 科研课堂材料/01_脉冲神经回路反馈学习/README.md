# 脉冲神经网络仿真平台

这个平台用 C++（编程语言）模拟神经元怎样接收信号、发出脉冲，以及信号怎样在神经元之间传播。脉冲是一次短暂的信号。把多个这样的计算单元连接起来，就组成了脉冲神经网络（SNN）。

第一次运行建议从[单神经元示例](source_file_realtime_v1_async/mainprogram/tutorial_single_lif.cpp)开始。它给一个模拟神经元输入恒定电流，记录电压变化和发出脉冲的时刻。这个示例只用 CPU（中央处理器），无需显卡或机械臂。

## 本人编写的示例与实验主程序

### 基础仿真教程

项目包含六个教程。下面三个示例介绍如何给神经元输入信号、记录电压和连接神经元。下一节的三个示例用于比较放电模式。

| 源码 | 示例内容 | 验证情况 |
| --- | --- | --- |
| [tutorial_single_lif.cpp](source_file_realtime_v1_async/mainprogram/tutorial_single_lif.cpp) | LIF（漏积分发放）模型。给一个神经元持续输入电流，观察电压升高、发出脉冲和电压复位的过程 | 已编译、运行并绘图 |
| [tutorial_single_izhikevic.cpp](source_file_realtime_v1_async/mainprogram/tutorial_single_izhikevic.cpp) | 伊日凯维奇模型基础示例。设置神经元参数和输入电流，分别保存电压记录与脉冲时刻 | 本次未运行 |
| [tutorial_synapse_network.cpp](source_file_realtime_v1_async/mainprogram/tutorial_synapse_network.cpp) | 突触网络示例。突触是神经元之间传递信号的连接。示例设置了传递延迟，用于观察前一个神经元发放脉冲后，后一个神经元如何响应 | 第 46、47 行使用了未声明的 `current_to_post`，需修正后再编译 |

### 三种神经元放电示例

神经元发出一次脉冲称为一次放电。下面三个示例使用同一个伊日凯维奇（Izhikevich）模型，通过改变模型参数和输入电流，展示三种放电模式。阅读时可以先看每个文件中设置神经元参数的部分，再对照电压曲线，观察脉冲是逐个出现还是成串出现。

| 源码 | 放电模式 | 观察重点 |
| --- | --- | --- |
| [tutorial_single_izhikevich_rs.cpp](source_file_realtime_v1_async/mainprogram/tutorial_single_izhikevich_rs.cpp) | RS（规则放电） | 持续输入电流时，相邻脉冲的间隔怎样变化 |
| [tutorial_single_izhikevich_ch.cpp](source_file_realtime_v1_async/mainprogram/tutorial_single_izhikevich_ch.cpp) | CH（簇状放电） | 多个脉冲是否密集成组出现，组与组之间停顿多久 |
| [tutorial_single_izhikevich_lts.cpp](source_file_realtime_v1_async/mainprogram/tutorial_single_izhikevich_lts.cpp) | LTS（低阈值放电） | 在较小的输入电流下，神经元何时开始放电 |

三个示例设置的输入电流分别为 22.5、15 和 5。比较曲线时，要同时考虑模型参数和输入电流的差异。

### 机械臂实验主程序

[input_output.cpp](source_file_realtime_v1_async/mainprogram/input_output.cpp)（输入输出主程序）把上面三类神经元组合到同一个网络中，让网络根据虚拟机械臂的位置选择动作。

1. **读取方向。** 程序从机械臂脚本接收左侧、右侧或已到达目标的信号，再给对应的神经元输入电流。
2. **选择动作。** 网络处理左右两侧的信号，程序将左转、右转或不转的指令发回机械臂。机械臂更新位置，再把新方向送回网络。
3. **根据反馈学习。** 到达目标后，程序训练上一轮选中的通路，这一轮不再发送转向指令。实验可设置奖励、惩罚或无反馈，比较不同条件下连接强度和机械臂轨迹的变化。

程序把每轮记录写入 `trials.csv`，把机械臂轨迹写入 `arm_log.csv`。对照 `weights_start.txt` 和 `weights_end.txt`，可以检查训练前后哪些连接变强或变弱。

### R-STDP 学习规则及测试

R-STDP（奖励调节的脉冲时序依赖可塑性）是一种根据放电时间和反馈调整连接强度的学习方法。以机械臂转向为例，两个神经元先后放电时，程序会给相关连接留下一条逐渐减弱的临时记录，称为“资格迹”。等机械臂到达目标，程序再结合这条记录和收到的反馈，计算每条连接应当增强还是减弱。这样，即使反馈来得较晚，也能影响先前参与动作的连接。

| 规则源码 | 使用位置 |
| --- | --- |
| [R_STDP_Paper.h](source_file_realtime_v1_async/LearningRule/inc/Rule/R_STDP_Paper.h) 和 [R_STDP_Paper.cpp](source_file_realtime_v1_async/LearningRule/src/Rule/R_STDP_Paper.cpp) | 机械臂主程序选用的 `R-STDP-Paper`（论文版规则）。可从 `input_output.cpp` 的 `ApplyDirectFeedback`（直接施加反馈）调用追踪连接强度的更新过程 |

### 相关模型与配套代码

| 源码 | 在实验中的作用 |
| --- | --- |
| [神经元模型实现](source_file_realtime_v1_async/NeuralModel/src/TimeDriven/TimeDrivenIzhikevic_Exponential_Decay.cpp) | 计算神经元电压的变化，处理放电后的状态重置 |
| [v1_to_spikes_arm.py](v1_to_spikes_arm.py) | 根据虚拟机械臂的位置生成方向信号，接收网络发回的动作 |
| [virtual_robot_arm.py](virtual_robot_arm.py) | 模拟二维平面内单关节机械臂的转动和位置变化 |
| [plot_voltage.py](plot_voltage.py) | 读取仿真记录，绘制神经元电压随时间变化的曲线 |
| [v1_to_spikes.py](v1_to_spikes.py) | 将串口收到的设备数据转换为网络可读取的脉冲信号 |
| [servicer_signal_sender_arm.py](servicer_signal_sender_arm.py) | 启动仿真程序，向虚拟机械臂转发转向指令 |
| [servicer_signal_sender.py](servicer_signal_sender.py) | 向外部接收程序转发方向信号，接收端 `servicer.py` 未随本项目提供 |

三个放电示例与机械臂主程序都在 [mainprogram](source_file_realtime_v1_async/mainprogram/)（程序入口目录）。下文用更简单的单神经元示例演示编译流程。要运行上表中的某个放电示例，将命令中的 `tutorial_single_lif` 全部替换为对应文件去掉 `.cpp` 后的名称，并重新执行配置、编译和运行命令。例如，规则放电示例使用 `tutorial_single_izhikevich_rs`，绘图时将输入文件改为 `tutorial_output/single_izhikevich_rs/monitor.txt`。

## 运行单神经元示例

### 1. 准备环境

以下步骤适用于 64 位 Windows（视窗操作系统）。

- 安装 Visual Studio 2026（开发环境），选中“使用 C++ 的桌面开发”，包含 C++17 编译器、系统开发工具包和 CMake（编译配置工具）。项目要求 CMake 至少为 3.24，以下命令使用开发环境自带的 4.3.1 版本。
- 准备 Boost（C++ 工具库）头文件。示例使用 1.90.0 版。找到包含 `boost/any.hpp` 的目录，例如文件在 `D:/ke/boost_1_90_0/boost/any.hpp`，就填写 `D:/ke/boost_1_90_0`。

### 2. 配置和编译

在包含本说明和 `CMakeLists.txt`（编译配置文件）的文件夹中，右键空白处，选择“在终端中打开”，使用 PowerShell（命令行工具）。先按本机安装位置调整下面两个路径，再逐行执行。每一步成功后再执行下一步。

```powershell
# 指向开发环境自带的编译配置工具，以下为社区版默认位置
$cm = "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
# 指向包含 boost 子文件夹的目录
$boost = "D:/ke/boost_1_90_0"
# 检查两个路径，均应返回 True（正确）
Test-Path $cm
Test-Path "$boost/boost/any.hpp"
```

下面的配置会把编译文件放入 `build`（构建目录），关闭本示例用不到的通信和机械动力学组件。项目默认使用显卡，运行此示例时请保留 `-DSNN_COMPUTE_BACKEND=CPU`。

```powershell
# 生成工程文件
& $cm -S . -B build -G "Visual Studio 18 2026" -A x64 -DSNN_COMPUTE_BACKEND=CPU -DSNN_BUILD_ALL_MAINS=OFF -DSNN_DEFAULT_MAIN=tutorial_single_lif -DSNN_ENABLE_ZMQ=OFF -DSNN_ENABLE_PINOCCHIO=OFF "-DSNN_BOOST_INCLUDE_DIR:PATH=$boost"
# 将示例编译为可执行程序
& $cm --build build --config Release --target tutorial_single_lif --parallel 4
```

### 3. 运行并查看结果

仍在项目根目录执行以下命令。程序会根据当前所在目录创建结果文件夹。

```powershell
# 运行单神经元示例
& .\build\Release\tutorial_single_lif.exe
```

看到 `Single LIF tutorial finished.`（单神经元示例运行完毕）后，打开 `tutorial_output/single_lif/`（示例输出目录）。

| 文件 | 记录内容 | 可以观察什么 |
| --- | --- | --- |
| `monitor.txt`（状态记录） | 前三列依次为时间步、神经元编号、电压 | 电压如何随时间变化 |
| `spikes.txt`（脉冲记录） | 神经元发出脉冲的时刻及编号 | 两次脉冲之间相隔多久 |

示例使用 LIF（漏积分发放）模型。可以把神经元想成一个有小漏孔的水桶。输入电流像持续注入的水，电压像水位。水位达到设定的高度，神经元就发出一次脉冲，电压随即回到初始水平。示例把这个触发值设为 −55 毫伏，复位值设为 −65 毫伏。

### 4. 绘制电压曲线（可选）

绘图需要 Python（脚本语言）和 Matplotlib（绘图库）。在项目根目录执行下面的命令，明确指定刚生成的记录文件，避免读取脚本中预设的其他示例路径。

```powershell
# 尚未安装绘图库时执行这一行
python -m pip install matplotlib
# 每个时间步按 0.1 毫秒换算，绘制编号为 0 的神经元
python .\plot_voltage.py --monitor .\tutorial_output\single_lif\monitor.txt --dt 0.1 --neuron 0 --output .\single_lif.png
```

打开项目根目录下的 `single_lif.png`（电压曲线图），可以将电压回落的位置与脉冲记录中的时间对照。本次用默认参数运行时，共记录了 1,001 个电压值，覆盖 0 至 100 毫秒。前三次脉冲出现在第 118、287、456 步，分别对应 11.8、28.7、45.6 毫秒。

## 从哪里阅读源码

核心源码位于 [source_file_realtime_v1_async](source_file_realtime_v1_async/) 目录。建议先从示例查看输入和输出，再按需要阅读对应模块。

| 目录或文件 | 用途 |
| --- | --- |
| [mainprogram](source_file_realtime_v1_async/mainprogram/)（程序入口） | 包含单神经元、多个神经元连接和机械臂等示例 |
| [virtual_robot_arm.py](virtual_robot_arm.py)（虚拟机械臂） | 模拟机械臂状态，配合信号处理脚本使用 |

## 机械臂示例的路径设置

[input_output.cpp](source_file_realtime_v1_async/mainprogram/input_output.cpp)（机械臂交互入口）会启动 [v1_to_spikes_arm.py](v1_to_spikes_arm.py)（机械臂信号处理脚本）。源码中写有原开发电脑的解释器和脚本路径。换电脑或移动目录后，请先在源码中搜索 `python.exe` 和 `v1_to_spikes_arm.py`，将两处路径改为本机实际位置，再重新编译该入口。即使原目录仍在，也要确认调用的是当前项目中的脚本。

上面的编译命令只生成单神经元示例。机械臂程序需要单独配置和编译，单神经元示例不依赖这些路径。
