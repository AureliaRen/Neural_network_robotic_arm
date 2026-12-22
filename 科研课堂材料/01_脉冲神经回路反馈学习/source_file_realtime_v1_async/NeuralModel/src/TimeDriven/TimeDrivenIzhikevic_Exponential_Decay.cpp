#include "../source_file_realtime_v1_async/NeuralModel/inc/TimeDriven/TimeDrivenIzhikevic_Exponential_Decay.h"
#include "../source_file_realtime_v1_async/NeuralModel/inc/NeuralStateVector/Neuron_State_Vector.h"
#include "../source_file_realtime_v1_async/Current/inc/CurrentSynapse.h"
#include "../source_file_realtime_v1_async/Simulation/inc/Simulation.h"
#include "../source_file_realtime_v1_async/connections/inc/Interconnections.h"
#include "../source_file_realtime_v1_async/ModelFactory/IntegrationMethodFactory.h"

#include <cmath>
#include <algorithm>

/*
 * 论文 Eq.(4) 的单脉冲 PSP alpha 函数。
 * t_ms:       当前时刻，单位毫秒
 * t_pre_ms:   突触前放电时刻，单位毫秒
 * t_delay_ms: 突触延迟，单位毫秒
 * w:          突触权重
 * tau_ms:     PSP 时间常数，论文取 5.0 ms
 */
float ComputePSP(float t_ms, float t_pre_ms, float t_delay_ms, float w, float tau_ms) {
    const float dt = t_ms - t_pre_ms - t_delay_ms;

    // 脉冲还没到达，或时间常数非法时，PSP 为 0
    if (dt <= 0.0f || tau_ms <= 0.0f) {
        return 0.0f;
    }

    return w * (dt / tau_ms) * std::exp(1.0f - dt / tau_ms);
}

/*
 * 用仿真步数计算 PSP。
 * basetimestep_ms 是每一步对应多少毫秒，例如 0.1。
 */
float ComputePSPFromSteps(int t, int t_pre, int t_delay,
                          float w, float tau_ms, float basetimestep_ms) {
    return ComputePSP(
        static_cast<float>(t) * basetimestep_ms,
        static_cast<float>(t_pre) * basetimestep_ms,
        static_cast<float>(t_delay) * basetimestep_ms,
        w,
        tau_ms
    );
}

TimeDrivenIzhikevic_I_Exponential_Decay::TimeDrivenIzhikevic_I_Exponential_Decay() : TimeDrivenModel(), synapse_exc(0) {
	this->StateVector = new Neuron_State_Vector(this->N_NeuronStateVariables, true);
	std::string name = std::string("TimeDrivenIzhikevic_I_Exponential_Decay");
	this->setModelName(name);
}

TimeDrivenIzhikevic_I_Exponential_Decay::TimeDrivenIzhikevic_I_Exponential_Decay(int timesteps) : TimeDrivenModel(timesteps), synapse_exc(0) {
	this->StateVector = new Neuron_State_Vector(this->N_NeuronStateVariables, true);
	std::string name = std::string("TimeDrivenIzhikevic_I_Exponential_Decay");
	this->setModelName(name);
}

TimeDrivenIzhikevic_I_Exponential_Decay::~TimeDrivenIzhikevic_I_Exponential_Decay() {
	if (this->synapse_exc != 0) {
		delete this->synapse_exc;
		this->synapse_exc = 0;
	}
	this->ampa_decay_lookup_.clear();
	this->gaba_decay_lookup_.clear();
	this->nmda_decay_lookup_.clear();
}

void TimeDrivenIzhikevic_I_Exponential_Decay::ResetConductanceDecayLookup(float dt) {
	const float inv_ampa_tau = (this->ampa_tau != 0.0f) ? (1.0f / this->ampa_tau) : 0.0f;
	const float inv_gaba_tau = (this->gaba_tau != 0.0f) ? (1.0f / this->gaba_tau) : 0.0f;
	const float inv_nmda_tau = (this->nmda_tau != 0.0f) ? (1.0f / this->nmda_tau) : 0.0f;
	this->ampa_decay_lookup_.assign(1, std::exp(-dt * inv_ampa_tau));
	this->gaba_decay_lookup_.assign(1, std::exp(-dt * inv_gaba_tau));
	this->nmda_decay_lookup_.assign(1, std::exp(-dt * inv_nmda_tau));
}

void TimeDrivenIzhikevic_I_Exponential_Decay::EnsureConductanceDecayLookupSize(float dt) {
	if (this->ampa_decay_lookup_.empty() || this->gaba_decay_lookup_.empty() || this->nmda_decay_lookup_.empty()) {
		this->ResetConductanceDecayLookup(dt);
	}
}

void TimeDrivenIzhikevic_I_Exponential_Decay::InitStateVector(int NumberOfNeurons, int GPUIndex) {
	(void)GPUIndex;
	float new_init[] = { this->V_rest + this->init[0], this->b * this->V_rest + this->init[1], this->init[2], this->init[3], this->init[4], this->init[5] };
	float new_sigma[] = { this->sigma[0], this->sigma[1], this->sigma[2], this->sigma[3], this->sigma[4], this->sigma[5] };
	this->StateVector->InitNeuronState(NumberOfNeurons, new_init, new_sigma);
	this->synapse_exc = new CurrentSynapse(NumberOfNeurons);

	// 初始化 PSP 查表与环形缓冲
	this->BuildPSPKernel(this->base_timestep_ms);
	this->psp_ring_.assign(
		NumberOfNeurons,
		std::vector<float>(this->psp_ring_size_, 0.0f));
	this->psp_ring_step_.assign(
		NumberOfNeurons,
		std::vector<int>(this->psp_ring_size_, -1000000000));
}

Neuron_State_Vector* TimeDrivenIzhikevic_I_Exponential_Decay::InitState() {
	return this->StateVector;
}

void TimeDrivenIzhikevic_I_Exponential_Decay::CaculateDifferentialEquation(float* NeuronState, float* AuxNeuronState, int index) {
	const float V = NeuronState[this->index_V];
	const float U = NeuronState[this->index_U];
	float total_current = 0.0f;

	// 论文 Eq.(4)：预计算核 + 环形缓冲，按 age 做乘加
	float psp_total = 0.0f;
	if (this->psp_ring_size_ > 0 && index >= 0 &&
		index < static_cast<int>(this->psp_ring_.size())) {
		for (int age = 0; age < this->psp_ring_size_; ++age) {
			const int step = this->current_step - age;
			if (step < 0) {
				break;
			}
			const int slot = step % this->psp_ring_size_;
			if (this->psp_ring_step_[index][slot] != step) {
				continue;
			}
			psp_total += this->psp_ring_[index][slot] * this->psp_kernel_[age];
		}
	}
	// 论文 Eq.(4) 直接作为突触输入，不再额外缩放
	total_current += psp_total;

	if (this->I_EXT) {
		total_current += NeuronState[this->index_I_ext];
	}

	if (this->StateVector->LastSpike[index] > 0) {
		AuxNeuronState[this->index_V] = 0.04f * V * V + 5.0f * V + 140.0f - U + this->R * total_current;
		AuxNeuronState[this->index_U] = this->a * (this->b * V - U);
	}
	else {
		AuxNeuronState[this->index_V] = 0.0f;
		AuxNeuronState[this->index_U] = 0.0f;
	}
}

void TimeDrivenIzhikevic_I_Exponential_Decay::CaculateTimeDependentEquation(float* NeuronState, int index, float dt) {
	(void)NeuronState;
	(void)index;
	(void)dt;
	// 电导指数衰减已停用，PSP 在 CaculateDifferentialEquation 里直接计算。
}

void TimeDrivenIzhikevic_I_Exponential_Decay::CaculateSpike(float previous_V, float* NeuronState, int index) {
	(void)previous_V;
	if (NeuronState[this->index_V] >= this->V_th) {
		NeuronState[this->index_V] = this->c;
		NeuronState[this->index_U] += this->d;
		this->StateVector->SpikeIndex[this->StateVector->NumberofSpike] = index;
		this->StateVector->NumberofSpike += 1;
		this->StateVector->LastSpike[index] = 0;
	}
}

void TimeDrivenIzhikevic_I_Exponential_Decay::UpdateState(int index, int time, Simulation* simulation) {
	(void)index;

	// 保存当前时刻和基准步长，供 Eq.(4) 计算使用
	this->current_step = time;
	this->base_timestep_ms = simulation->basetimesteps;

	this->StateVector->NumberofSpike = 0;
	this->integrationMethod->CaculateIncreament(simulation, time);
	this->CheckValidIntegeration(time, this->integrationMethod->GetValidIntegrationVariable());
}

void TimeDrivenIzhikevic_I_Exponential_Decay::BuildPSPKernel(float basetimestep) {
	this->base_timestep_ms = (basetimestep > 0.0f) ? basetimestep : 0.1f;
	this->psp_ring_size_ =
		static_cast<int>(this->kPspCutoffMs / this->base_timestep_ms) + 1;
	this->psp_kernel_.assign(this->psp_ring_size_, 0.0f);
	for (int k = 0; k < this->psp_ring_size_; ++k) {
		const float age_ms = static_cast<float>(k) * this->base_timestep_ms;
		if (age_ms <= 0.0f) {
			continue;
		}
		const float x = age_ms / this->kPspTauMs;
		this->psp_kernel_[k] = x * std::exp(1.0f - x);
	}
}

InternalSpike* TimeDrivenIzhikevic_I_Exponential_Decay::ProcessSpike(Interconnections* inter, int time) {
	const int target_index = inter->TargetNeuronModelIndex;
	if (this->psp_ring_size_ <= 0 || target_index < 0 ||
		target_index >= static_cast<int>(this->psp_ring_.size())) {
		return 0;
	}

	// 按到达步把带符号权重累加到环形槽，等神经元更新时按 age 查表求和
	float weight = 0.0f;
	if (inter->type == 0 || inter->type == 2) {
		weight = inter->weight;
	}
	else if (inter->type == 1) {
		weight = -inter->weight;
	}
	else {
		return 0;
	}

	const int slot = time % this->psp_ring_size_;
	// 同一槽位可能残留 N 步前的旧事件，先清掉再累加
	if (this->psp_ring_step_[target_index][slot] != time) {
		this->psp_ring_[target_index][slot] = 0.0f;
		this->psp_ring_step_[target_index][slot] = time;
	}
	this->psp_ring_[target_index][slot] += weight;
	return 0;
}

/*
 * 清空所有神经元保存的 PSP 历史脉冲。
 * 在“跑一轮 / 训练 2000 ms”函数开头调用，让每一轮从干净状态开始。
 */
void TimeDrivenIzhikevic_I_Exponential_Decay::ClearPSPHistory() {
	for (auto& ring : this->psp_ring_) {
		std::fill(ring.begin(), ring.end(), 0.0f);
	}
	for (auto& steps : this->psp_ring_step_) {
		std::fill(steps.begin(), steps.end(), -1000000000);
	}
}

void TimeDrivenIzhikevic_I_Exponential_Decay::ProcessCurrent(Interconnections* inter, Neuron* Target, float current) {
	this->synapse_exc->SetInputCurrentPerSynapse(Target->index_in_NeuronModel, inter->subindex_type, current);
	float total_current = this->synapse_exc->GetTotalInputCurrentPerNeuron(Target->index_in_NeuronModel);
	this->StateVector->Vector_of_StateVariable[this->N_NeuronStateVariables * Target->index_in_NeuronModel + this->index_I_ext] = total_current;
}

void TimeDrivenIzhikevic_I_Exponential_Decay::InitializeInputCurrentSynapseStructure() {
	if (this->synapse_exc != 0) {
		this->synapse_exc->InitializeInputCurrentPerSynapseStructure();
	}
}

void TimeDrivenIzhikevic_I_Exponential_Decay::CheckType(Interconnections* inter) {
	int Type = inter->type;
	if (Type == 0) {
		this->Excited = true;
		this->AMPA = true;
	}
	else if (Type == 1) {
		this->Inhibitory = true;
		this->GABA = true;
	}
	else if (Type == 2) {
		this->NMDA = true;
	}
	else if (Type == 3) {
		this->I_EXT = true;
		inter->subindex_type = this->synapse_exc->N_connections[inter->TargetNeuron->index_in_NeuronModel];
		this->synapse_exc->IncrementNInputCurrentSynapsesPerNeuron(inter->TargetNeuron->index_in_NeuronModel);
	}
	else {
		std::cout << "Error: Type of synapse is not supported in this model" << std::endl;
	}
}

int TimeDrivenIzhikevic_I_Exponential_Decay::getV_index() {
	return this->index_V;
}

int TimeDrivenIzhikevic_I_Exponential_Decay::get_NumberOfState() {
	return this->N_NeuronStateVariables;
}

enum NeuronModelType TimeDrivenIzhikevic_I_Exponential_Decay::getNeuronModelType() {
	return NEURAL_LAYER;
}

void TimeDrivenIzhikevic_I_Exponential_Decay::SetParameters(std::map<std::string, boost::any> parametermap, float basetimestep) {
	std::map<std::string, boost::any>::iterator iter = parametermap.find("a");
	if (iter != parametermap.end()) {
		this->a = boost::any_cast<float>(iter->second);
		parametermap.erase(iter);
	}
	iter = parametermap.find("b");
	if (iter != parametermap.end()) {
		this->b = boost::any_cast<float>(iter->second);
		parametermap.erase(iter);
	}
	iter = parametermap.find("c");
	if (iter != parametermap.end()) {
		this->c = boost::any_cast<float>(iter->second);
		this->V_reset = this->c;
		parametermap.erase(iter);
	}
	iter = parametermap.find("d");
	if (iter != parametermap.end()) {
		this->d = boost::any_cast<float>(iter->second);
		parametermap.erase(iter);
	}
	iter = parametermap.find("V_rest");
	if (iter != parametermap.end()) {
		this->V_rest = boost::any_cast<float>(iter->second);
		parametermap.erase(iter);
	}
	iter = parametermap.find("V_reset");
	if (iter != parametermap.end()) {
		this->V_reset = boost::any_cast<float>(iter->second);
		this->c = this->V_reset;
		parametermap.erase(iter);
	}
	iter = parametermap.find("V_th");
	if (iter != parametermap.end()) {
		this->V_th = boost::any_cast<float>(iter->second);
		parametermap.erase(iter);
	}
	iter = parametermap.find("R");
	if (iter != parametermap.end()) {
		this->R = boost::any_cast<float>(iter->second);
		parametermap.erase(iter);
	}
	iter = parametermap.find("E_ampa");
	if (iter != parametermap.end()) {
		this->E_ampa = boost::any_cast<float>(iter->second);
		parametermap.erase(iter);
	}
	iter = parametermap.find("ampa_tau");
	if (iter != parametermap.end()) {
		this->ampa_tau = boost::any_cast<float>(iter->second);
		parametermap.erase(iter);
	}
	iter = parametermap.find("E_gaba");
	if (iter != parametermap.end()) {
		this->E_gaba = boost::any_cast<float>(iter->second);
		parametermap.erase(iter);
	}
	iter = parametermap.find("gaba_tau");
	if (iter != parametermap.end()) {
		this->gaba_tau = boost::any_cast<float>(iter->second);
		parametermap.erase(iter);
	}
	iter = parametermap.find("nmda_tau");
	if (iter != parametermap.end()) {
		this->nmda_tau = boost::any_cast<float>(iter->second);
		parametermap.erase(iter);
	}
	iter = parametermap.find("random_mu");
	if (iter != parametermap.end()) {
		this->init = boost::any_cast<std::array<float, 6>>(iter->second);
		parametermap.erase(iter);
	}
	iter = parametermap.find("random_sigma");
	if (iter != parametermap.end()) {
		this->sigma = boost::any_cast<std::array<float, 6>>(iter->second);
		parametermap.erase(iter);
	}

	if (this->integrationMethod != 0) {
		delete this->integrationMethod;
		this->integrationMethod = 0;
	}

	iter = parametermap.find("int_method");
	if (iter != parametermap.end()) {
		ModelDescription temp = boost::any_cast<ModelDescription>(iter->second);
		temp.ModelParameter["step"] = basetimestep;
		this->integrationMethod = IntegrationMethodFactory<TimeDrivenIzhikevic_I_Exponential_Decay>::createIntegerationMethod(temp, this);
		parametermap.erase(iter);
	}
	else {
		ModelDescription temp_modelDescription;
		temp_modelDescription.ModelName = "ForwardEulerMethod";
		temp_modelDescription.ModelParameter["step"] = basetimestep;
		this->integrationMethod = IntegrationMethodFactory<TimeDrivenIzhikevic_I_Exponential_Decay>::createIntegerationMethod(temp_modelDescription, this);
	}

	this->BuildPSPKernel(basetimestep);
}

std::map<std::string, boost::any> TimeDrivenIzhikevic_I_Exponential_Decay::getParameters() {
	std::map<std::string, boost::any> parametermap;
	parametermap["a"] = this->a;
	parametermap["b"] = this->b;
	parametermap["c"] = this->c;
	parametermap["d"] = this->d;
	parametermap["V_rest"] = this->V_rest;
	parametermap["V_reset"] = this->V_reset;
	parametermap["V_th"] = this->V_th;
	parametermap["R"] = this->R;
	parametermap["E_ampa"] = this->E_ampa;
	parametermap["ampa_tau"] = this->ampa_tau;
	parametermap["E_gaba"] = this->E_gaba;
	parametermap["gaba_tau"] = this->gaba_tau;
	parametermap["nmda_tau"] = this->nmda_tau;
	parametermap["random_mu"] = this->init;
	parametermap["random_sigma"] = this->sigma;
	ModelDescription temp;
	temp.ModelParameter = this->integrationMethod->getParameters();
	temp.ModelName = boost::any_cast<std::string>(temp.ModelParameter["name"]);
	parametermap["int_method"] = temp;
	return parametermap;
}
