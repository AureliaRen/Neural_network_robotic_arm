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

    NeuronLayerDescription lif;
    lif.ModelName = "TimeDrivenLIF_Exponential_Decay";
    lif.numberofneuron = 1;
    lif.isMonitored = true;
    lif.isOutput = true;
    lif.NeuronParameter["V_rest"] = -65.0f;
    lif.NeuronParameter["tau"] = 20.0f;
    lif.NeuronParameter["V_th"] = -55.0f;
    lif.NeuronParameter["R"] = 1.0f;
    lif.NeuronParameter["V_reset"] = -65.0f;
    lif.NeuronParameter["t_ref"] = 50;
    layers.push_back(lif);

    NeuronLayerDescription current_input;
    current_input.ModelName = "InputCurrentNeuronModel";
    current_input.numberofneuron = 1;
    layers.push_back(current_input);

    ConnectionDescription current_to_lif;
    current_to_lif.SourceNeuron = {1};
    current_to_lif.TargetNeuron = {0};
    current_to_lif.Type = {3};
    current_to_lif.Weight = {1.0f};
    current_to_lif.MaxWeight = {1.0f};
    current_to_lif.Delay = {1};
    current_to_lif.SynapseRule = {-1};
    current_to_lif.TriggerRule = {-1};
    current_to_lif.SynapseModel = {ModelDescription{}};
    connections.push_back(current_to_lif);

    const std::string output_root = "tutorial_output/single_lif";
    std::filesystem::create_directories(output_root);
    Simulation simulation(layers, connections, learning_rules, 1000, 0.1f, 1);
    simulation.AddFileOutputSpikeDriver(output_root + "/spikes.txt");
    simulation.AddFileOutputMonitorDriver(output_root + "/monitor.txt");
    simulation.InitSimulation();
    simulation.AddExternalCurrentActivity({0}, {1}, {22.5f});
    simulation.RunSimulationStep(1000);

    std::cout << "Single LIF tutorial finished.\n";
    std::cout << "Results: " << std::filesystem::absolute(output_root).string() << "\n";
    return 0;
}
