
#ifndef R_STDP_PAPER_H
#define R_STDP_PAPER_H

#include "../source_file_realtime_v1_async/LearningRule/inc/Rule/WithTriggerAndPostSynaptic.h"
#include "../source_file_realtime_v1_async/LearningRule/inc/SynapseState.h"

#include <vector>

class R_STDP_Paper_StepEvent;
class Network;

// 每个可塑连接的状态：
//   [0] 资格迹 c
//   [1] 最近一次突触后放电时刻（ms，-1 表示还没有）
//   [2] 最近一次突触前放电时刻（ms，-1 表示还没有）
class R_STDP_Paper_State : public SynapseState {
public:
    float tau_c;
    float inv_tau_c;
    float decay_factor;

    R_STDP_Paper_State(int NumConnections, float tau_c);
    virtual ~R_STDP_Paper_State();

    virtual void SetUpdate(int ConnectionIndex, int Time, float Basetimestep);

    virtual void ApplyPresynapticSpike(int index);
    virtual void ApplyPostsynapticSpike(int index);
};

// 论文 Eq.(5)-(8) 的多巴胺调制 STDP：
//   c' = -c / tau_c + STDP(tau) * delta(t - t_pre)
//   s' = c * d
//   d  = +lr（奖励）/ 0（无）/ -lr（惩罚）
// STDP(tau) = (1 - b) * exp(-(tau - c_peak)^2 / beta^2) + b
class R_STDP_Paper : public WithTriggerAndPostSynaptic {
public:
    float tau_c = 5.0f;
    float stdp_b = -0.21f;
    float stdp_c = -12.7f;
    float stdp_beta = 13.61f;
    float lr_ratio = 0.00025f;

    // 论文：奖励后再仿真 2000 ms，d 在该窗口内保持有效
    float dopamine_window_ms = 2000.0f;

    // 论文文字的歧义项。默认严格按论文文字：
    //   update_on_pre = true  -> 资格迹只在突触前放电时更新
    //   tau_flip      = false -> tau = t_post - t_pre
    bool update_on_pre = true;
    bool tau_flip = false;

    bool ClearEligibilityAfterTrigger = false;

    R_STDP_Paper(std::map<std::string, boost::any> parametermap);
    virtual ~R_STDP_Paper();

    virtual void InitState(int NumberOfConnections, int NumberOfNeuron, float basetimestep);
    virtual void ResetState() override;

    virtual void ApplyPreSynaticSpike(Interconnections* connection, int SpikeTime, Simulation* simulation);
    virtual void ApplyPostSynaticSpike(Neuron* neuron, int SpikeTime, Simulation* simulation);

    // 兼容旧接口：源神经元放电回调，本规则不再在这里写迹
    void ApplySourceSpike(Neuron* neuron, int Time, Simulation* simulation);

    // active_source/active_target 不能为空；d 只作用于两者之间的突触
    void ApplyDirectFeedback(Neuron* active_source, Neuron* active_target,
                             bool is_punishment, int Time, Simulation* simulation);

    void SetParameters(std::map<std::string, boost::any> parametermap);
    virtual std::map<std::string, boost::any> GetParameters();

    int GetDopamineSign() const { return this->DopamineSign; }
    float GetEligibility(int index) const {
        return this->State->StateValue[index * this->State->NumberOfState + 0];
    }

private:
    float ComputeSTDP(float delta_ms) const;
    void CollectPlasticConnections(Network* network);
    void AccumulateOne(int index, float pre_ms);
    void AdvanceEligibility(int index, int time);
    void ApplyTimeStep(int Time, Simulation* simulation);
    void ScheduleTimeStep(Simulation* simulation, int Time, int QueueIndex);

    std::vector<float> decay_table_;

    std::vector<Interconnections*> PlasticConnections;
    bool PlasticStateCollected = false;
    bool LearningStepScheduled = false;

    // 0 表示当前没有多巴胺；+1 奖励，-1 惩罚
    int DopamineSign = 0;
    int DopamineStartStep = -1;
    int DopamineEndStep = -1;
    Neuron* FeedbackSourceNeuron = nullptr;
    Neuron* FeedbackTargetNeuron = nullptr;

    float dt_ms = 0.1f;

    inline float& Eligibility(int index) {
        return this->State->StateValue[index * this->State->NumberOfState + 0];
    }
    inline float& LastPostTime(int index) {
        return this->State->StateValue[index * this->State->NumberOfState + 1];
    }
    inline float& LastPreTime(int index) {
        return this->State->StateValue[index * this->State->NumberOfState + 2];
    }

    friend class R_STDP_Paper_StepEvent;
};

#endif
