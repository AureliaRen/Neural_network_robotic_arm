#include "source_file_realtime_v1_async/Simulation/inc/Simulation.h"
#include "source_file_realtime_v1_async/Network/inc/NetworkConstructStructure.h"
#include "source_file_realtime_v1_async/connections/inc/Interconnections.h"

#include <filesystem>
#include <iostream>
#include <list>
#include <string>

int main() {
    std::list<NeuronLayerDescription> layers;
    std::list<ConnectionDescription> connections;
    std::list<LearningRuleDescription> learning_rules;

   

    NeuronLayerDescription pre;
    pre.ModelName = "TimeDrivenLIF_Exponential_Decay";
    pre.numberofneuron = 1;
    pre.isMonitored = true;
    pre.isOutput = true;
    pre.NeuronParameter["V_th"] = -55.0f;
    layers.push_back(pre);
    
    NeuronLayerDescription post = pre;
    layers.push_back(post);

    NeuronLayerDescription current_input1;
    current_input1.ModelName = "InputCurrentNeuronModel";
    current_input1.numberofneuron = 1;
    layers.push_back(current_input1);

    NeuronLayerDescription current_input2;
    current_input2.ModelName = "InputCurrentNeuronModel";
    current_input2.numberofneuron = 1;
    layers.push_back(current_input2);
    
    LearningRuleDescription stdp;
    stdp.RuleName = "STDP";
    stdp.RuleParameter["Max_LTP"] = 0.92f;
    stdp.RuleParameter["LTP_tau"] = 16.8f;
    stdp.RuleParameter["Max_LTD"] = 0.53f;
    stdp.RuleParameter["LTD_tau"] = 33.1f;
    learning_rules.push_back(stdp);
    
    ConnectionDescription plastic_connection;
    plastic_connection.SourceNeuron = { 0 };
    plastic_connection.TargetNeuron = { 1 };
    plastic_connection.Type = { 0 };
    plastic_connection.Weight = { 1.0f };
    plastic_connection.MaxWeight = { 10.0f };
    plastic_connection.Delay = { 5 };
    plastic_connection.SynapseRule = { 0 };
    plastic_connection.TriggerRule = { -1 };
    plastic_connection.SynapseModel = { ModelDescription{} };
    connections.push_back(plastic_connection);

    ConnectionDescription current_to_pre;
    current_to_pre.SourceNeuron = { 2 };
    current_to_pre.TargetNeuron = { 0 };
    current_to_pre.Type = { 3 };
    current_to_pre.Weight = { 1.0f };
    current_to_pre.MaxWeight = { 1.0f };
    current_to_pre.Delay = { 1 };
    current_to_pre.SynapseRule = { -1 };
    current_to_pre.TriggerRule = { -1 };
    current_to_pre.SynapseModel = { ModelDescription{} };
    connections.push_back(current_to_pre);

    ConnectionDescription current_to_post= current_to_pre;
    current_to_post.SourceNeuron = { 3 };
    current_to_post.TargetNeuron = { 1 };
	connections.push_back(current_to_post);


    const std::string output_root = "tutorial_output/stdp";
    std::filesystem::create_directories(output_root);
    Simulation simulation(layers, connections, learning_rules, 1000, 0.1f, 1);
    simulation.AddFileOutputSpikeDriver("tutorial_output/stdp/spikes.txt");
    simulation.AddFileOutputMonitorDriver("tutorial_output/stdp/monitor.txt");
    simulation.AddFileOutputWeightDriver("tutorial_output/stdp/weights.txt", 100);
    simulation.InitSimulation();
    simulation.AddExternalCurrentActivity({ 0, 80 }, { 2, 3 }, { 22.5f, 22.5f });
    const float initial_weight = simulation.network->inters[0].weight;
    simulation.RunSimulationStep(1000);
    const float final_weight = simulation.network->inters[0].weight;

    std::cout << "STDP tutorial finished.\n";
    std::cout << "Results: " << std::filesystem::absolute(output_root).string() << "\n";
    return 0;
}
