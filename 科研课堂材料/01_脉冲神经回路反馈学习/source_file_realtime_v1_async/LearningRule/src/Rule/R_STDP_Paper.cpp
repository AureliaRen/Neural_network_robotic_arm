#include "../source_file_realtime_v1_async/LearningRule/inc/Rule/R_STDP_Paper.h"
#include "../source_file_realtime_v1_async/Neuron/inc/Neuron.h"
#include "../source_file_realtime_v1_async/Simulation/inc/Simulation.h"
#include "../source_file_realtime_v1_async/connections/inc/Interconnections.h"
#include "../source_file_realtime_v1_async/Event/inc/Event.h"
#include "../source_file_realtime_v1_async/Network/inc/Network.h"

#include <cmath>
#include <boost/any.hpp>

// 每个仿真步驱动资格迹衰减；多巴胺窗口内同时做 s' = c * d
class R_STDP_Paper_StepEvent : public Event {
public:
    R_STDP_Paper_StepEvent(int Time, int QueueIndex, R_STDP_Paper* Rule)
        : Event(Time, QueueIndex), Rule(Rule) {}

    ~R_STDP_Paper_StepEvent() {}

    void ProcessEvent(Simulation* simulation) override {
        const int Time = this->getTime();
        this->Rule->ApplyTimeStep(Time, simulation);
        if (this->Rule->DopamineSign != 0) {
            simulation->EventHeap->Insert_a_Event(
                new R_STDP_Paper_StepEvent(Time + 1, this->getIndex(), this->Rule),
                this->getIndex());
        }
        else {
            // 多巴胺窗口结束，停止步进事件；下一次反馈再启动
            this->Rule->LearningStepScheduled = false;
        }
    }

    enum EventPriority getPriority() override {
        return TIMEEVENT;
    }

private:
    R_STDP_Paper* Rule;
};

R_STDP_Paper_State::R_STDP_Paper_State(int NumConnections, float tau_c)
    : SynapseState(NumConnections, 3), tau_c(tau_c) {
    this->inv_tau_c = (tau_c > 0.0f) ? (1.0f / tau_c) : 0.0f;
    this->decay_factor = 1.0f;
}

R_STDP_Paper_State::~R_STDP_Paper_State() {}

void R_STDP_Paper_State::SetUpdate(int ConnectionIndex, int Time, float Basetimestep) {
    (void)Basetimestep;
    float& c = this->StateValue[ConnectionIndex * this->NumberOfState + 0];
    c *= this->decay_factor;
    this->LastUpdate[ConnectionIndex] = Time;
}

void R_STDP_Paper_State::ApplyPresynapticSpike(int index) {
    (void)index;
}

void R_STDP_Paper_State::ApplyPostsynapticSpike(int index) {
    (void)index;
}

R_STDP_Paper::R_STDP_Paper(std::map<std::string, boost::any> parametermap)
    : WithTriggerAndPostSynaptic() {
    this->SetParameters(parametermap);
}

R_STDP_Paper::~R_STDP_Paper() {}

void R_STDP_Paper::InitState(int NumberOfConnections, int NumberOfNeuron, float basetimestep) {
    (void)NumberOfNeuron;

    this->dt_ms = basetimestep;
    this->State = new R_STDP_Paper_State(NumberOfConnections, this->tau_c);
    R_STDP_Paper_State* state = static_cast<R_STDP_Paper_State*>(this->State);
    state->decay_factor = (this->tau_c > 0.0f)
        ? std::exp(-basetimestep / this->tau_c)
        : 1.0f;

    const int table_size = (basetimestep > 0.0f)
        ? static_cast<int>(this->dopamine_window_ms / basetimestep) + 2
        : 2;
    this->decay_table_.assign(table_size, 1.0f);
    if (this->tau_c > 0.0f) {
        for (int k = 0; k < table_size; ++k) {
            this->decay_table_[k] =
                std::exp(-static_cast<float>(k) * basetimestep / this->tau_c);
        }
    }

    this->DopamineSign = 0;
    this->DopamineStartStep = -1;
    this->DopamineEndStep = -1;
    this->PlasticConnections.assign(NumberOfConnections, nullptr);
    this->PlasticStateCollected = false;
    this->LearningStepScheduled = false;

    for (int i = 0; i < NumberOfConnections; ++i) {
        this->Eligibility(i) = 0.0f;
        this->LastPostTime(i) = -1.0f;
        this->LastPreTime(i) = -1.0f;
        this->State->LastUpdate[i] = 0;
    }
}

void R_STDP_Paper::ResetState() {
    if (this->State == nullptr) {
        return;
    }
    for (int i = 0; i < this->State->NumberOfConnections; ++i) {
        this->Eligibility(i) = 0.0f;
        this->LastPostTime(i) = -1.0f;
        this->LastPreTime(i) = -1.0f;
        this->State->LastUpdate[i] = 0;
    }
    this->DopamineSign = 0;
    this->DopamineStartStep = -1;
    this->DopamineEndStep = -1;
    this->FeedbackSourceNeuron = nullptr;
    this->FeedbackTargetNeuron = nullptr;
    this->LearningStepScheduled = false;
}

float R_STDP_Paper::ComputeSTDP(float delta_ms) const {
    const float beta2 = this->stdp_beta * this->stdp_beta;
    if (beta2 <= 0.0f) {
        return this->stdp_b;
    }
    const float diff = delta_ms - this->stdp_c;
    const float value =
        (1.0f - this->stdp_b) * std::exp(-(diff * diff) / beta2) + this->stdp_b;
    return value;
}

void R_STDP_Paper::AdvanceEligibility(int index, int time) {
    const int last = this->State->LastUpdate[index];
    if (time <= last) {
        return;
    }
    const int gap = time - last;
    const float factor =
        (gap < static_cast<int>(this->decay_table_.size()))
            ? this->decay_table_[gap]
            : std::exp(-static_cast<float>(gap) * this->dt_ms / this->tau_c);
    this->Eligibility(index) *= factor;
    this->State->LastUpdate[index] = time;
}

void R_STDP_Paper::CollectPlasticConnections(Network* network) {
    if (this->PlasticStateCollected) {
        return;
    }

    for (int i = 0; i < network->intersNum; ++i) {
        Interconnections* connection = &network->inters[i];
        if (connection->LearningRule_withPostAndTrigger != this ||
            connection->TriggerLearning) {
            continue;
        }
        const int index = connection->LearningRuleIndex_withPostAndTrigger;
        if (index >= 0 && index < this->State->NumberOfConnections) {
            this->PlasticConnections[index] = connection;
        }
    }

    this->PlasticStateCollected = true;
}

void R_STDP_Paper::AccumulateOne(int index, float pre_ms) {
    const float post_ms = this->LastPostTime(index);
    if (post_ms < 0.0f) {
        return;
    }

    const float tau = this->tau_flip ? (pre_ms - post_ms) : (post_ms - pre_ms);
    this->Eligibility(index) += this->ComputeSTDP(tau);
}

void R_STDP_Paper::ApplyPreSynaticSpike(Interconnections* connection, int SpikeTime, Simulation* simulation) {
    if (connection->TriggerLearning) {
        return;
    }

    this->CollectPlasticConnections(simulation->network);

    const int index = connection->LearningRuleIndex_withPostAndTrigger;
    if (index < 0 || index >= this->State->NumberOfConnections) {
        return;
    }
    const float t_pre_ms =
        static_cast<float>(SpikeTime) * simulation->basetimesteps;
    this->LastPreTime(index) = t_pre_ms;

    // 先把迹衰减到当前步，再加新的 STDP
    this->AdvanceEligibility(index, SpikeTime);

    if (this->update_on_pre) {
        this->AccumulateOne(index, t_pre_ms);
    }
}

void R_STDP_Paper::ApplyPostSynaticSpike(Neuron* neuron, int SpikeTime, Simulation* simulation) {
    const int ruleID = this->LearningRuleID;
    if (ruleID < 0) {
        return;
    }

    const int connection_count = neuron->TriggerAndPostSynapticLearning_Number[ruleID];
    if (connection_count <= 0) {
        return;
    }

    const float t_post_ms = static_cast<float>(SpikeTime) * simulation->basetimesteps;

    for (int i = 0; i < connection_count; ++i) {
        const int index = neuron->IndexOfInputLearningIndex[2][ruleID][i];
        if (index < 0 || index >= this->State->NumberOfConnections) {
            continue;
        }

        Interconnections* connection = neuron->TriggerAndPostSynapticLearning[ruleID][i];
        if (connection == nullptr || connection->TriggerLearning) {
            continue;
        }
        this->AdvanceEligibility(index, SpikeTime);

        if (!this->update_on_pre) {
            const float t_pre_ms = this->LastPreTime(index);
            if (t_pre_ms >= 0.0f && t_pre_ms < t_post_ms) {
                const float tau = this->tau_flip
                    ? (t_pre_ms - t_post_ms)
                    : (t_post_ms - t_pre_ms);
                this->Eligibility(index) += this->ComputeSTDP(tau);
            }
        }

        this->LastPostTime(index) = t_post_ms;
    }
}

void R_STDP_Paper::ApplySourceSpike(Neuron* neuron, int Time, Simulation* simulation) {
    (void)neuron;
    (void)Time;
    (void)simulation;
}

void R_STDP_Paper::ApplyDirectFeedback(
    Neuron* active_source,
    Neuron* active_target,
    bool is_punishment,
    int Time,
    Simulation* simulation)
{
    if (active_source == nullptr || active_target == nullptr) {
        return;
    }
    this->CollectPlasticConnections(simulation->network);

    this->DopamineSign = is_punishment ? -1 : 1;
    this->DopamineStartStep = Time;
    this->FeedbackSourceNeuron = active_source;
    this->FeedbackTargetNeuron = active_target;
    const int window_steps = static_cast<int>(this->dopamine_window_ms / simulation->basetimesteps);
    this->DopamineEndStep = Time + window_steps;

    if (this->ClearEligibilityAfterTrigger) {
        for (int i = 0; i < this->State->NumberOfConnections; ++i) {
            this->Eligibility(i) = 0.0f;
            this->State->LastUpdate[i] = Time;
        }
    }

    this->ScheduleTimeStep(simulation, Time, 0);
}

void R_STDP_Paper::ScheduleTimeStep(Simulation* simulation, int Time, int QueueIndex) {
    if (this->LearningStepScheduled) {
        return;
    }
    this->LearningStepScheduled = true;
    simulation->EventHeap->Insert_a_Event(
        new R_STDP_Paper_StepEvent(Time, QueueIndex, this),
        QueueIndex);
}

void R_STDP_Paper::ApplyTimeStep(int Time, Simulation* simulation) {
    // 没有多巴胺时不做任何遍历；资格迹用惰性衰减，等事件到来再补齐
    if (this->DopamineSign == 0) {
        return;
    }
    if (Time >= this->DopamineEndStep) {
        this->DopamineSign = 0;
        this->DopamineStartStep = -1;
        this->DopamineEndStep = -1;
        this->FeedbackSourceNeuron = nullptr;
        this->FeedbackTargetNeuron = nullptr;
        return;
    }
    if (Time < this->DopamineStartStep) {
        return;
    }

    const float dt = simulation->basetimesteps;
    for (int i = 0; i < this->State->NumberOfConnections; ++i) {
        Interconnections* connection = this->PlasticConnections[i];
        if (connection == nullptr) {
            continue;
        }
        if (connection->SourceNeuron != this->FeedbackSourceNeuron ||
            connection->TargetNeuron != this->FeedbackTargetNeuron) {
            continue;
        }
        if (this->DopamineSign > 0 &&
            connection->weight >= connection->maximum_weight) {
            continue;
        }
        if (this->DopamineSign < 0 && connection->weight <= 0.0f) {
            continue;
        }

        this->AdvanceEligibility(i, Time);

        // lr = 0.00025 * maximum_weight；s' = c * d
        const float d = static_cast<float>(this->DopamineSign) *
                        this->lr_ratio * connection->maximum_weight;
        connection->UpdateWeight(dt * this->Eligibility(i) * d);
    }
}

void R_STDP_Paper::SetParameters(std::map<std::string, boost::any> parametermap) {
    std::map<std::string, boost::any>::iterator iter;

    iter = parametermap.find("tau_c");
    if (iter != parametermap.end()) {
        this->tau_c = boost::any_cast<float>(iter->second);
        parametermap.erase(iter);
    }

    iter = parametermap.find("stdp_b");
    if (iter != parametermap.end()) {
        this->stdp_b = boost::any_cast<float>(iter->second);
        parametermap.erase(iter);
    }

    iter = parametermap.find("stdp_c");
    if (iter != parametermap.end()) {
        this->stdp_c = boost::any_cast<float>(iter->second);
        parametermap.erase(iter);
    }

    iter = parametermap.find("stdp_beta");
    if (iter != parametermap.end()) {
        this->stdp_beta = boost::any_cast<float>(iter->second);
        parametermap.erase(iter);
    }

    iter = parametermap.find("lr_ratio");
    if (iter != parametermap.end()) {
        this->lr_ratio = boost::any_cast<float>(iter->second);
        parametermap.erase(iter);
    }

    iter = parametermap.find("dopamine_window_ms");
    if (iter != parametermap.end()) {
        this->dopamine_window_ms = boost::any_cast<float>(iter->second);
        parametermap.erase(iter);
    }

    iter = parametermap.find("update_on_pre");
    if (iter != parametermap.end()) {
        this->update_on_pre = boost::any_cast<bool>(iter->second);
        parametermap.erase(iter);
    }

    iter = parametermap.find("tau_flip");
    if (iter != parametermap.end()) {
        this->tau_flip = boost::any_cast<bool>(iter->second);
        parametermap.erase(iter);
    }

    iter = parametermap.find("ClearEligibilityAfterTrigger");
    if (iter != parametermap.end()) {
        this->ClearEligibilityAfterTrigger = boost::any_cast<bool>(iter->second);
        parametermap.erase(iter);
    }
}

std::map<std::string, boost::any> R_STDP_Paper::GetParameters() {
    std::map<std::string, boost::any> parametermap;
    parametermap["tau_c"] = this->tau_c;
    parametermap["stdp_b"] = this->stdp_b;
    parametermap["stdp_c"] = this->stdp_c;
    parametermap["stdp_beta"] = this->stdp_beta;
    parametermap["lr_ratio"] = this->lr_ratio;
    parametermap["dopamine_window_ms"] = this->dopamine_window_ms;
    parametermap["update_on_pre"] = this->update_on_pre;
    parametermap["tau_flip"] = this->tau_flip;
    parametermap["ClearEligibilityAfterTrigger"] = this->ClearEligibilityAfterTrigger;
    return parametermap;
}
