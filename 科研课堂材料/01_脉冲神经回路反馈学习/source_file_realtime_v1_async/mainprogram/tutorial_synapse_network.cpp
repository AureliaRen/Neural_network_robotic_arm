#include "source_file_realtime_v1_async/Simulation/inc/Simulation.h"
#include "source_file_realtime_v1_async/Network/inc/NetworkConstructStructure.h"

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


    NeuronLayerDescription current_input;
    current_input.ModelName = "InputCurrentNeuronModel";
    current_input.numberofneuron = 1;
    layers.push_back(current_input);

    ConnectionDescription input_to_pre;
    input_to_pre.SourceNeuron = { 2 };
    input_to_pre.TargetNeuron = { 0 };
    input_to_pre.Type = { 0 };
    input_to_pre.Weight = { 20.0f };
    input_to_pre.MaxWeight = { 20.0f };
    input_to_pre.Delay = { 1 };
    input_to_pre.SynapseRule = { -1 };
    input_to_pre.TriggerRule = { -1 };
    input_to_pre.SynapseModel = { ModelDescription{} };
    connections.push_back(input_to_pre);
    ConnectionDescription input_to_post = input_to_pre;
    current_to_post.SourceNeuron = { 3 };
    current_to_post.TargetNeuron = { 1 };
    connections.push_back(input_to_post);

   

   
    ConnectionDescription pre_to_post;
    pre_to_post.SourceNeuron = { 1 };
    pre_to_post.TargetNeuron = { 2 };
    pre_to_post.Type = { 0 };
    pre_to_post.Weight = { 20.0f };
    pre_to_post.MaxWeight = { 20.0f };
    pre_to_post.Delay = { 5 };
    pre_to_post.SynapseRule = { -1 };
    pre_to_post.TriggerRule = { -1 };
    pre_to_post.SynapseModel = { ModelDescription{} };
    connections.push_back(pre_to_post);

    std::vector<int> input_times = { 10, 200, 400, 600, 800 };
    std::vector<int> input_neurons(input_times.size(), 0);

    const std::string output_root = "tutorial_output/synapse_network";
    std::filesystem::create_directories(output_root);
    Simulation simulation(layers, connections, learning_rules, 1000, 0.1f, 1);
    simulation.AddFileOutputSpikeDriver(output_root + "/spikes.txt");
    simulation.AddFileOutputMonitorDriver(output_root + "/monitor.txt");
    simulation.InitSimulation();
    simulation.AddExternalSpikeActivity(input_times, input_neurons);
    simulation.RunSimulationStep(1000);



    std::cout << "Single net tutorial finished.\n";
    std::cout << "Results: " << std::filesystem::absolute(output_root).string() << "\n";
    return 0;
}
