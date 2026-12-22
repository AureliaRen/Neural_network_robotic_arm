#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")

#include "source_file_realtime_v1_async/Simulation/inc/Simulation.h"
#include "source_file_realtime_v1_async/Network/inc/NetworkConstructStructure.h"
#include "source_file_realtime_v1_async/connections/inc/Interconnections.h"
#include "source_file_realtime_v1_async/NeuralModel/inc/TimeDriven/TimeDrivenIzhikevic_Exponential_Decay.h"
#include "source_file_realtime_v1_async/LearningRule/inc/Rule/R_STDP_Paper.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <list>
#include <string>
#include <random>
#include <cstdio>
#include <cstdlib>

// ===== 计算常量（main 与 Dispatch 共用）=====
const int kTrialSteps = 2000;            // 200 ms 不变权重决策轮
const int kLearnSteps = 20000;           // 2000 ms 训练轮
const int kTrialsPerDecision = 1;        // 每个方向事件直接运行 1 轮决策

// ===== 反馈开关：0=奖励（+lr），1=惩罚（-lr），2=无反馈（d=0）=====
// 默认值保持原实验条件；可通过环境变量 SNN_FEEDBACK 覆盖
int g_feedback = 1;

static int ReadEnvInt(const char* key, int fallback) {
    const char* raw = std::getenv(key);
    if (raw == nullptr || *raw == '\0') {
        return fallback;
    }
    try {
        return std::stoi(raw);
    } catch (...) {
        return fallback;
    }
}

static std::string ReadEnvString(const char* key, const std::string& fallback) {
    const char* raw = std::getenv(key);
    if (raw == nullptr || *raw == '\0') {
        return fallback;
    }
    return std::string(raw);
}
static float ReadEnvFloat(const char* key, float fallback) {
    const char* raw = std::getenv(key);
    if (raw == nullptr || *raw == '\0') {
        return fallback;
    }
    try {
        return std::stof(raw);
    } catch (...) {
        return fallback;
    }
}

constexpr float kCueCurrent = 20.0f;      // 决策阶段的输入电流
constexpr float kTrainingCueCurrent = 20.0f; // 训练阶段的输入电流
constexpr float kNoiseWeight = 2.0f;
constexpr float kNoiseSigma = 20.0f;
constexpr float kChToLtsWeight = 20.0f;   // 输出到抑制中继的总权重
constexpr float kLtsToChWeight = 50.0f;   // 抑制中继到对侧输出的总权重

// 同时设置左右线索电流，未选中一侧显式置零
static void AddCueCurrent(
    Simulation& simulation,
    int time,
    int active_neuron,
    float current)
{
    const int other_neuron = (active_neuron == 0) ? 8 : 0;
    simulation.AddExternalCurrentActivity(
        { time, time },
        { active_neuron, other_neuron },
        { current, 0.0f });
}

// 把一条侧向连接展开成 100 条、延迟 1..100 ms 的突触；总权重保持原单条值
static ConnectionDescription MakeFeedbackBank(
    int source,
    int target,
    int type,
    float total_weight)
{
    ConnectionDescription connection;
    const int n = 50;
    const float weight = total_weight / static_cast<float>(n);
    for (int k = 0; k < n; ++k) {
        connection.SourceNeuron.push_back(source);
        connection.TargetNeuron.push_back(target);
        connection.Type.push_back(type);
        connection.Weight.push_back(weight);
        connection.MaxWeight.push_back(weight);
        connection.Delay.push_back(10 + 990 * k / (n - 1));  // 1..100 ms
        connection.SynapseRule.push_back(-1);
        connection.TriggerRule.push_back(-1);
        connection.SynapseModel.push_back(ModelDescription{});
    }
    return connection;
}

/*
* 函数 1：跑一轮。
* 给输入电流神经元注入配置的线索电流，噪声电流在本轮内保持不变，
* 跑完 200 ms 决策窗口，
* 数出左右两个输出神经元的放电次数。
* 返回值：0=左转胜，1=右转胜，-1=平局。
*/
static int RunOneRound(
    Simulation& simulation,
    int cue_current_neuron,
    int noise_neuron_a,
    int noise_neuron_b,
    int left_output,
    int right_output,
    int trial_steps,
    std::mt19937& noise_rng,
    int& sim_time,
    int& count_left_out,
    int& count_right_out)
{
    // 只清空输出统计，神经元、PSP 和资格迹保持连续
    simulation.output_spike_driver->ClearBuffer();

    const int t0 = sim_time;

    // 线索使用外部电流；噪声在决策窗内抽一次并保持整个决策窗口
    AddCueCurrent(simulation, t0, cue_current_neuron, kCueCurrent);

    std::normal_distribution<float> noise_dist(0.0f, kNoiseSigma);
    const float noise_a = noise_dist(noise_rng);
    const float noise_b = noise_dist(noise_rng);
    simulation.AddExternalCurrentActivity(
        { t0, t0 }, { noise_neuron_a, noise_neuron_b }, { noise_a, noise_b });

    // 非活动单元的两个噪声通道显式置 0
    const int other_a = (noise_neuron_a == 6) ? 14 : 6;
    const int other_b = (noise_neuron_b == 7) ? 15 : 7;
    simulation.AddExternalCurrentActivity(
        { t0, t0 }, { other_a, other_b }, { 0.0f, 0.0f });

    // 按指定步数运行决策窗口
    simulation.RunSimulationStep(trial_steps);
    sim_time += trial_steps;

    // 决策结束，4 个噪声通道全部置 0，训练期无噪声
    simulation.AddExternalCurrentActivity(
        { sim_time, sim_time, sim_time, sim_time },
        { 6, 7, 14, 15 },
        { 0.0f, 0.0f, 0.0f, 0.0f });

    // 统计两个输出神经元的放电次数
    int count_left = 0, count_right = 0;
    int t = 0, c = 0;
    while (simulation.output_spike_driver->RemoveBufferedSpike(t, c)) {
        if (c == left_output) ++count_left;
        if (c == right_output) ++count_right;
    }
    count_left_out = count_left;
    count_right_out = count_right;

    if (count_left > count_right) return 0;   // 左转胜
    if (count_right > count_left) return 1;   // 右转胜
    return -1;                                 // 平局
}

/*
* 函数 2：训练 2000 ms。
* 轮初对本侧输入和本侧输出发一次奖励触发，学习规则里的 2000 ms 窗口让 d 全程保持 +lr。
* 线索保持输入，训练轮不加入随机噪声。
*/
static void Train2000ms(
    Simulation& simulation,
    int cue_current_neuron,
    int input_neuron,
    int feedback_mode,
    int left_output,
    int right_output,
    int same_output,
    int learn_steps,
    int& sim_time,
    std::ofstream& trial_log,
    int unit,
    int trial_index)
{
    const int t0 = sim_time;

    // d 只允许修改“本侧输入 → 本侧输出”这一组突触；
    // feedback_mode == 2 表示无反馈，保持 d = 0，不调用反馈接口
    auto* rule = dynamic_cast<R_STDP_Paper*>(
        simulation.network->LearningRules[0]);
    if (rule != nullptr && feedback_mode != 2) {
        rule->ApplyDirectFeedback(
            &simulation.network->neurons[input_neuron],
            &simulation.network->neurons[same_output],
            feedback_mode == 1,
            t0,
            &simulation);
    }

    // 训练轮继续驱动上一轮的输入神经元，电流使用训练阶段配置
    AddCueCurrent(simulation, t0, cue_current_neuron, kTrainingCueCurrent);

    simulation.RunSimulationStep(learn_steps);
    sim_time += learn_steps;

    // 记录训练轮左右输出的放电数，便于检查胜者是否保持
    int count_left = 0, count_right = 0;
    int t = 0, c = 0;
    while (simulation.output_spike_driver->RemoveBufferedSpike(t, c)) {
        if (c == left_output) ++count_left;
        if (c == right_output) ++count_right;
    }
    trial_log << unit << "," << trial_index << "," << count_left << ","
              << count_right << ",training,-,training\n";
    trial_log.flush();
}

// 一个基本单元的神经元编号集合
struct UnitIds {
    int cue_current;
    int input_neuron;
    int noise_a;
    int noise_b;
    int left_out;
    int right_out;
};

static UnitIds GetUnitIds(int unit) {
    UnitIds u;
    u.cue_current = (unit == 0) ? 0 : 8;
    u.input_neuron = (unit == 0) ? 1 : 9;
    u.noise_a = (unit == 0) ? 6 : 14;
    u.noise_b = (unit == 0) ? 7 : 15;
    u.left_out = (unit == 0) ? 2 : 10;
    u.right_out = (unit == 0) ? 3 : 11;
    return u;
}

/*
* 线索调度函数：
*   cue =  1：线索在左，调用左路决策轮；
*   cue = -1：线索在右，调用右路决策轮；
*   cue =  0：线索重合，按上一次决策轮是左还是右，调用对应路的训练轮。
* 每个方向事件直接运行 1 轮，并采用该轮左右输出脉冲数的胜者。
* 返回值：决策轮返回最终胜者（0=左，1=右，-1=平局）；训练轮返回 -2。
*/
static int Dispatch(
    int cue,
    Simulation& simulation,
    std::ofstream& trial_log,
    std::mt19937& noise_rng,
    int& sim_time,
    int& last_unit,
    int& trial_index,
    int& decision_left_wins,
    int& decision_right_wins,
    int& decision_ties)
{
    decision_left_wins = 0;
    decision_right_wins = 0;
    decision_ties = 0;

    if (cue == 0) {
        // 重合：对上一次决策轮所用单元跑训练轮；还没有决策轮则跳过
        if (last_unit < 0) {
            return -2;
        }
        const UnitIds u = GetUnitIds(last_unit);
        const int same_out = (last_unit == 0) ? u.left_out : u.right_out;
        Train2000ms(simulation, u.cue_current, u.input_neuron, g_feedback,
                    u.left_out, u.right_out, same_out, kLearnSteps, sim_time,
                    trial_log, last_unit, trial_index);
        return -2;
    }

    if (cue != 1 && cue != -1) {
        return -2;
    }

    const int unit = (cue == 1) ? 0 : 1;
    const UnitIds u = GetUnitIds(unit);
    last_unit = unit;

    const int same_out = (unit == 0) ? u.left_out : u.right_out;

    // 每个方向事件只运行一轮决策
    for (int trial = 0; trial < kTrialsPerDecision; ++trial) {
        int count_left = 0;
        int count_right = 0;
        const int winner = RunOneRound(
            simulation,
            u.cue_current,
            u.noise_a,
            u.noise_b,
            u.left_out,
            u.right_out,
            kTrialSteps,
            noise_rng,
            sim_time,
            count_left,
            count_right);

        if (winner == 0) {
            ++decision_left_wins;
        } else if (winner == 1) {
            ++decision_right_wins;
        } else {
            ++decision_ties;
        }

        const char* winner_name =
            (winner == -1) ? "tie" : (winner == 0 ? "left" : "right");
        const char* same_dir = "no";
        if (winner == -1) {
            same_dir = "tie";
        } else if ((winner == 0 ? u.left_out : u.right_out) == same_out) {
            same_dir = "yes";
        }
        ++trial_index;
        trial_log << unit << "," << trial_index << "," << count_left << "," << count_right << ","
                  << winner_name << "," << same_dir << ",decision\n";
    }

    if (decision_left_wins > decision_right_wins) {
        return 0;
    }
    if (decision_right_wins > decision_left_wins) {
        return 1;
    }
    return -1;
}

// 把一次转向结果回送给 Python 机械臂进程，构成闭环。
// 协议与 virtual_robot_arm.parse_action 一致：turn left / turn right / turn none
static bool SendTurnToArm(int port, const char* text) {
    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) {
        return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<u_short>(port));
    addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    bool ok = false;
    if (connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
        const std::string msg = std::string(text) + "\n";
        ok = send(sock, msg.c_str(), static_cast<int>(msg.size()), 0) > 0;
    }
    closesocket(sock);
    return ok;
}

// 逐条读取 Python 方向，并立即执行对应的决策或训练
static void ProcessPythonDirections(
    Simulation& simulation,
    std::ofstream& trial_log,
    const std::string& output_root,
    int cycles,
    int seed)
{
    // 当前两个路径都不含空格；不加引号可避开 _popen/cmd 的引号解析问题
    const int arm_port = ReadEnvInt("SNN_PORT", 9000);
    std::string command =
        "D:\\ke\\python\\python.exe -u "
        "D:\\snnplatform\\net_package-main\\v1_to_spikes_arm.py"
        " --cycles " + std::to_string(cycles) +
        " --port " + std::to_string(arm_port) +
        " --csv " + output_root + "/arm_log.csv";
    FILE* pipe = _popen(command.c_str(), "r");
    if (pipe == nullptr) {
        std::cerr << "无法启动 Python 子进程" << std::endl;
        return;
    }

    WSADATA wsa_data{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0) {
        std::cerr << "WSAStartup 失败，无法回送转向" << std::endl;
        _pclose(pipe);
        return;
    }

    std::mt19937 noise_rng(seed);
    int sim_time = 0;
    int last_unit = -1;
    int trial_index = 0;
    char line[128];

    while (fgets(line, sizeof(line), pipe) != nullptr) {
        int direction = 0;
        if (std::sscanf(line, "DIR,%d", &direction) != 1 ||
            direction < -1 || direction > 2) {
            continue;
        }

        // 2 表示方向丢失，不进行计算
        if (direction == 2) {
            std::cout << "gap" << std::endl;
            continue;
        }

        // Python：-1左、0中、1右；Dispatch：+1左、0中、-1右
        const int cue =
            (direction == -1) ? 1 :
            (direction == 1) ? -1 : 0;

        // 对外输出的 left/right/tie 由 Python 输入决定，不受神经网络胜者影响
        if (direction == -1) {
            std::cout << "left" << std::endl;
        } else if (direction == 0) {
            std::cout << "tie" << std::endl;
        } else {
            std::cout << "right" << std::endl;
        }

        int decision_left_wins = 0;
        int decision_right_wins = 0;
        int decision_ties = 0;
        const int turn = Dispatch(
            cue,
            simulation,
            trial_log,
            noise_rng,
            sim_time,
            last_unit,
            trial_index,
            decision_left_wins,
            decision_right_wins,
            decision_ties);

        // 方向 0 只训练上一轮所选路，不产生左右决策统计。
        // 这里不能再给机械臂补发动作：机械臂在到达时已经自动重放到 ±1 并发出新的方向，
        // 多发的动作会插进动作队列，导致之后每一轮的动作错位。
        if (direction == 0) {
            std::cout << "training only" << std::endl;
            continue;
        }

        const char* turn_text =
            (turn == 0) ? "turn left" :
            (turn == 1) ? "turn right" : "turn none";
        std::cout << turn_text << std::endl;
        SendTurnToArm(arm_port, turn_text);
    }

    _pclose(pipe);
    WSACleanup();
}

int main() {
    std::list<NeuronLayerDescription> layers;
    std::list<ConnectionDescription> connections;
    std::list<LearningRuleDescription> learning_rules;

    // 运行条件全部可由环境变量覆盖，默认值与原实验一致：
    //   SNN_SEED     初始权重与决策噪声种子（默认 2027）
    //   SNN_FEEDBACK 0=奖励 1=惩罚 2=无反馈（默认 1）
    //   SNN_OUT_ROOT 结果目录（默认 tutorial_output/input_output_stage1_reward_left）
    //   SNN_CYCLES   机械臂闭环动作轮数（默认 500）
    //   SNN_MAX_WEIGHT 可学习连接权重上限（默认 2.0；原论文为 1.0）
    //   SNN_LR_RATIO   学习率系数，实际 lr = lr_ratio * 权重上限（默认 0.00025）
    const int run_seed = ReadEnvInt("SNN_SEED", 2027);
    g_feedback = ReadEnvInt("SNN_FEEDBACK", 1);
    const std::string output_root = ReadEnvString(
        "SNN_OUT_ROOT", "tutorial_output/input_output_stage1_reward_left");
    const int run_cycles = ReadEnvInt("SNN_CYCLES", 500);
    const float run_max_weight = ReadEnvFloat("SNN_MAX_WEIGHT", 2.0f);
    const float run_lr_ratio = ReadEnvFloat("SNN_LR_RATIO", 0.00025f);

    std::mt19937 rng(run_seed);
    std::uniform_real_distribution<float> weight_dist(0.4f, 0.6f);
    LearningRuleDescription stdp;
    stdp.RuleName = "R-STDP-Paper";
    stdp.RuleParameter["tau_c"] = 5.0f;
    stdp.RuleParameter["stdp_b"] = -0.21f;
    stdp.RuleParameter["stdp_c"] = -12.7f;
    stdp.RuleParameter["stdp_beta"] = 13.61f;
    stdp.RuleParameter["lr_ratio"] = run_lr_ratio; 
    stdp.RuleParameter["ClearEligibilityAfterTrigger"] = false;
    learning_rules.push_back(stdp);
    //0
    NeuronLayerDescription current_input;
    current_input.ModelName = "InputCurrentNeuronModel";
    current_input.numberofneuron = 1;
    layers.push_back(current_input);
    //1
    NeuronLayerDescription izhikevich_rs;
    izhikevich_rs.ModelName = "TimeDrivenIzhikevic_I_Exponential_Decay";
    izhikevich_rs.numberofneuron = 1;
    izhikevich_rs.isMonitored = true;
    izhikevich_rs.isOutput = true;
    izhikevich_rs.NeuronParameter["V_rest"] = -65.0f;
    izhikevich_rs.NeuronParameter["V_th"] = 30.0f;
    izhikevich_rs.NeuronParameter["R"] = 1.0f;
    izhikevich_rs.NeuronParameter["a"] = 0.02f;
    izhikevich_rs.NeuronParameter["b"] = 0.2f;
    izhikevich_rs.NeuronParameter["c"] = -65.0f;
    izhikevich_rs.NeuronParameter["d"] = 8.0f;
    layers.push_back(izhikevich_rs);
    //2
    NeuronLayerDescription izhikevich_ch_l;
    izhikevich_ch_l.ModelName = "TimeDrivenIzhikevic_I_Exponential_Decay";
    izhikevich_ch_l.numberofneuron = 1;
    izhikevich_ch_l.isMonitored = true;
    izhikevich_ch_l.isOutput = true;
    izhikevich_ch_l.NeuronParameter["V_rest"] = -65.0f;
    izhikevich_ch_l.NeuronParameter["V_th"] = 30.0f;
    izhikevich_ch_l.NeuronParameter["R"] = 1.0f;
    izhikevich_ch_l.NeuronParameter["a"] = 0.02f;
    izhikevich_ch_l.NeuronParameter["b"] = 0.2f;
    izhikevich_ch_l.NeuronParameter["c"] = -50.0f;
    izhikevich_ch_l.NeuronParameter["d"] = 2.0f;
    izhikevich_ch_l.NeuronParameter["ampa_tau"] = 5.0f;
    layers.push_back(izhikevich_ch_l);
    //3
    NeuronLayerDescription izhikevich_ch_r=izhikevich_ch_l;
    layers.push_back(izhikevich_ch_r);
    //4
    NeuronLayerDescription izhikevich_lts_l;
    izhikevich_lts_l.ModelName = "TimeDrivenIzhikevic_I_Exponential_Decay";
    izhikevich_lts_l.numberofneuron = 1;
    izhikevich_lts_l.isMonitored = true;
    izhikevich_lts_l.isOutput = true;
    izhikevich_lts_l.NeuronParameter["V_rest"] = -65.0f;
    izhikevich_lts_l.NeuronParameter["V_th"] = 30.0f;
    izhikevich_lts_l.NeuronParameter["R"] = 1.0f;
    izhikevich_lts_l.NeuronParameter["a"] = 0.02f;
    izhikevich_lts_l.NeuronParameter["b"] = 0.25f;
    izhikevich_lts_l.NeuronParameter["c"] = -65.0f;
    izhikevich_lts_l.NeuronParameter["d"] = 2.0f;
    layers.push_back(izhikevich_lts_l);
    //5
    NeuronLayerDescription izhikevich_lts_r = izhikevich_lts_l;
    layers.push_back(izhikevich_lts_r);
    //6,7
    NeuronLayerDescription noise_layer;
    noise_layer.ModelName = "InputCurrentNeuronModel";
    noise_layer.numberofneuron = 2;
    layers.push_back(noise_layer);

    // ===== 第二个基本单元 =====
    //8
    NeuronLayerDescription current_input2;
    current_input2.ModelName = "InputCurrentNeuronModel";
    current_input2.numberofneuron = 1;
    layers.push_back(current_input2);
    //9
    NeuronLayerDescription izhikevich_rs2 = izhikevich_rs;
    layers.push_back(izhikevich_rs2);
    //10
    NeuronLayerDescription izhikevich_ch_l2 = izhikevich_ch_l;
    layers.push_back(izhikevich_ch_l2);
    //11
    NeuronLayerDescription izhikevich_ch_r2 = izhikevich_ch_l;
    layers.push_back(izhikevich_ch_r2);
    //12
    NeuronLayerDescription izhikevich_lts_l2 = izhikevich_lts_l;
    layers.push_back(izhikevich_lts_l2);
    //13
    NeuronLayerDescription izhikevich_lts_r2 = izhikevich_lts_l;
    layers.push_back(izhikevich_lts_r2);
    //14,15
    NeuronLayerDescription noise_layer2 = noise_layer;
    layers.push_back(noise_layer2);

    ConnectionDescription current_to_izhikevich_rs;
    current_to_izhikevich_rs.SourceNeuron = { 0 };
    current_to_izhikevich_rs.TargetNeuron = { 1 };
    current_to_izhikevich_rs.Type = { 3 };
    current_to_izhikevich_rs.Weight = { 1.0f };
    current_to_izhikevich_rs.MaxWeight = { 1.0f };
    current_to_izhikevich_rs.Delay = { 1 };
    current_to_izhikevich_rs.SynapseRule = { -1 };
    current_to_izhikevich_rs.TriggerRule = { -1 };
    current_to_izhikevich_rs.SynapseModel = { ModelDescription{} };
    connections.push_back(current_to_izhikevich_rs);

    // 每组RS→CH连接独立抽样
    for (int k = 0; k < 100; ++k) {
        ConnectionDescription one_synapse_l;
        one_synapse_l.SourceNeuron = { 1 };                           
        one_synapse_l.TargetNeuron = { 2 };
        one_synapse_l.Type = { 0 };  
        one_synapse_l.Weight = { weight_dist(rng) };
        one_synapse_l.MaxWeight = { run_max_weight };
        one_synapse_l.Delay = { (k + 1) * 10 };
        one_synapse_l.SynapseRule = { 0 };
        one_synapse_l.TriggerRule = { -1 };
        one_synapse_l.SynapseModel = { ModelDescription{} };
        connections.push_back(one_synapse_l);
    }


    for (int k = 0; k < 100; ++k) {
        ConnectionDescription one_synapse_r;
        one_synapse_r.SourceNeuron = { 1 };
        one_synapse_r.TargetNeuron = { 3 };
        one_synapse_r.Type = { 0 };
        one_synapse_r.Weight = { weight_dist(rng) };
        one_synapse_r.MaxWeight = { run_max_weight };
        one_synapse_r.Delay = { (k + 1) * 10 };
        one_synapse_r.SynapseRule = { 0 };
        one_synapse_r.TriggerRule = { -1 };
        one_synapse_r.SynapseModel = { ModelDescription{} };
        connections.push_back(one_synapse_r);
    }

    connections.push_back(MakeFeedbackBank(2, 5, 0, kChToLtsWeight));
    connections.push_back(MakeFeedbackBank(3, 4, 0, kChToLtsWeight));
    connections.push_back(MakeFeedbackBank(4, 2, 1, kLtsToChWeight));
    connections.push_back(MakeFeedbackBank(5, 3, 1, kLtsToChWeight));

    ConnectionDescription noise_to_ch_l;
    noise_to_ch_l.SourceNeuron = { 6 };
    noise_to_ch_l.TargetNeuron = { 2 };
    noise_to_ch_l.Type = { 3 };
    noise_to_ch_l.Weight = { 1.0f };
    noise_to_ch_l.MaxWeight = { 1.0f };
    noise_to_ch_l.Delay = { 1 };
    noise_to_ch_l.SynapseRule = { -1 };
    noise_to_ch_l.TriggerRule = { -1 };
    noise_to_ch_l.SynapseModel = { ModelDescription{} };
    connections.push_back(noise_to_ch_l);

    ConnectionDescription noise_to_ch_r = noise_to_ch_l;
    noise_to_ch_r.SourceNeuron = { 7 };
    noise_to_ch_r.TargetNeuron = { 3 };
    connections.push_back(noise_to_ch_r);

    // ===== 右路连接：8~15 号神经元 =====
    // 8 -> 9：右路外界电流输入到 RS 神经元
    ConnectionDescription current_to_izhikevich_rs2;
    current_to_izhikevich_rs2.SourceNeuron = { 8 };
    current_to_izhikevich_rs2.TargetNeuron = { 9 };
    current_to_izhikevich_rs2.Type = { 3 };
    current_to_izhikevich_rs2.Weight = { 1.0f };
    current_to_izhikevich_rs2.MaxWeight = { 1.0f };
    current_to_izhikevich_rs2.Delay = { 1 };
    current_to_izhikevich_rs2.SynapseRule = { -1 };
    current_to_izhikevich_rs2.TriggerRule = { -1 };
    current_to_izhikevich_rs2.SynapseModel = { ModelDescription{} };
    connections.push_back(current_to_izhikevich_rs2);

    // 9 -> 10：右路 RS 到左动作输出
    for (int k = 0; k < 100; ++k) {
        ConnectionDescription one_synapse_l2;
        one_synapse_l2.SourceNeuron = { 9 };
        one_synapse_l2.TargetNeuron = { 10 };
        one_synapse_l2.Type = { 0 };
        one_synapse_l2.Weight = { weight_dist(rng) };
        one_synapse_l2.MaxWeight = { run_max_weight };
        one_synapse_l2.Delay = { (k + 1) * 10 };
        one_synapse_l2.SynapseRule = { 0 };
        one_synapse_l2.TriggerRule = { -1 };
        one_synapse_l2.SynapseModel = { ModelDescription{} };
        connections.push_back(one_synapse_l2);
    }

    // 9 -> 11：右路 RS 到右动作输出
    for (int k = 0; k < 100; ++k) {
        ConnectionDescription one_synapse_r2;
        one_synapse_r2.SourceNeuron = { 9 };
        one_synapse_r2.TargetNeuron = { 11 };
        one_synapse_r2.Type = { 0 };
        one_synapse_r2.Weight = { weight_dist(rng) };
        one_synapse_r2.MaxWeight = { run_max_weight };
        one_synapse_r2.Delay = { (k + 1) * 10 };
        one_synapse_r2.SynapseRule = { 0 };
        one_synapse_r2.TriggerRule = { -1 };
        one_synapse_r2.SynapseModel = { ModelDescription{} };
        connections.push_back(one_synapse_r2);
    }

    // 10 -> 13、11 -> 12、12 -> 10、13 -> 11：100 条突触、延迟 1..100 ms
    connections.push_back(MakeFeedbackBank(10, 13, 0, kChToLtsWeight));
    connections.push_back(MakeFeedbackBank(11, 12, 0, kChToLtsWeight));
    connections.push_back(MakeFeedbackBank(12, 10, 1, kLtsToChWeight));
    connections.push_back(MakeFeedbackBank(13, 11, 1, kLtsToChWeight));

    // 14 -> 10、15 -> 11：右路噪声输入
    ConnectionDescription noise_to_ch_l2;
    noise_to_ch_l2.SourceNeuron = { 14 };
    noise_to_ch_l2.TargetNeuron = { 10 };
    noise_to_ch_l2.Type = { 3 };
    noise_to_ch_l2.Weight = { 1.0f };
    noise_to_ch_l2.MaxWeight = { 1.0f };
    noise_to_ch_l2.Delay = { 1 };
    noise_to_ch_l2.SynapseRule = { -1 };
    noise_to_ch_l2.TriggerRule = { -1 };
    noise_to_ch_l2.SynapseModel = { ModelDescription{} };
    connections.push_back(noise_to_ch_l2);

    ConnectionDescription noise_to_ch_r2 = noise_to_ch_l2;
    noise_to_ch_r2.SourceNeuron = { 15 };
    noise_to_ch_r2.TargetNeuron = { 11 };
    connections.push_back(noise_to_ch_r2);

    // 0 表示不设置全局总步数上限
    const int kTotalSteps = 0;

    std::filesystem::create_directories(output_root);
    Simulation simulation(layers, connections, learning_rules, kTotalSteps, 0.1f, 1);
    simulation.AddFileOutputSpikeDriver(output_root + "/spikes.txt");
    // simulation.AddFileOutputMonitorDriver(output_root + "/monitor.txt");
    simulation.AddFileOutputWeightDriver(output_root + "/weights.txt", 10000);
    simulation.InitSimulation();
    simulation.SaveWeightToFile((output_root + "/weights_start.txt").c_str());

    // 记录本轮的运行条件
    {
        std::ofstream meta(output_root + "/run_meta.txt");
        meta << "seed=" << run_seed << "\n"
             << "feedback=" << g_feedback << "\n"
             << "cycles=" << run_cycles << "\n"
             << "max_weight=" << run_max_weight << "\n"
             << "lr_ratio=" << run_lr_ratio << "\n"
             << "trial_steps=" << kTrialSteps << "\n"
             << "learn_steps=" << kLearnSteps << "\n";
    }

    std::ofstream trial_log(output_root + "/trials.csv");
    trial_log << "block,trial,count_left,count_right,winner,same_direction,phase\n";

    ProcessPythonDirections(simulation, trial_log, output_root, run_cycles, run_seed);

    simulation.SaveWeightToFile((output_root + "/weights_end.txt").c_str());
    trial_log.close();
    return 0;
}


   

