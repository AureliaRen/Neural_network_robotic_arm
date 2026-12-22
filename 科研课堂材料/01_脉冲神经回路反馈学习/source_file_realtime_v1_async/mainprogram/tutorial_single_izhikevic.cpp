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

    NeuronLayerDescription izhikevich;
    izhikevich.ModelName = "TimeDrivenIzhikevich_Exponential_Decay";
    izhikevich.numberofneuron = 1;
    izhikevich.isMonitored = true;
    izhikevich.isOutput = true;
    izhikevich.NeuronParameter["V_rest"] = -65.0f;
    izhikevich.NeuronParameter["V_th"] = 30.0f;
    izhikevich.NeuronParameter["R"] = 1.0f;
    izhikevich.NeuronParameter["V_reset"] = -65.0f;
    izhikevich.NeuronParameter["a"] = 0.02;
    izhikevich.NeuronParameter["b"] = 0.2;
    izhikevich.NeuronParameter["c"] = -65;
    izhikevich.NeuronParameter["d"] = 8;
    layers.push_back(izhikevic);

    NeuronLayerDescription current_input;
    current_input.ModelName = "InputCurrentNeuronModel";
    current_input.numberofneuron = 1;
    layers.push_back(current_input);

    ConnectionDescription current_to_izhikevich;
    current_to_izhikevic.SourceNeuron = {1};
    current_to_izhikevic.TargetNeuron = {0};
    current_to_izhikevic.Type = {3};
    current_to_izhikevic.Weight = {1.0f};
    current_to_izhikevic.MaxWeight = {1.0f};
    current_to_izhikevic.Delay = {1};
    current_to_izhikevic.SynapseRule = {-1};
    current_to_izhikevic.TriggerRule = {-1};
    current_to_izhikevic.SynapseModel = {ModelDescription{}};
    connections.push_back(current_to_izhikevich);

    const std::string output_root = "tutorial_output/single_izhikevich";
    std::filesystem::create_directories(output_root);
    Simulation simulation(layers, connections, learning_rules, 1000, 0.1f, 1);
    simulation.AddFileOutputSpikeDriver(output_root + "/spikes.txt");
    simulation.AddFileOutputMonitorDriver(output_root + "/monitor.txt");
    simulation.InitSimulation();
    simulation.AddExternalCurrentActivity({0}, {1}, {22.5f});
    simulation.RunSimulationStep(1000);

    std::cout << "Single Izhikevich tutorial finished.\n";
    std::cout << "Results: " << std::filesystem::absolute(output_root).string() << "\n";
    return 0;
}
