#include "ns3/core-module.h"
#include "ns3/network-module.h"
#include "ns3/internet-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/applications-module.h"
#include "ns3/traffic-control-module.h"
#include <fstream>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE ("DctcpIncastSimulation");

int main (int argc, char *argv[])
{
    uint32_t nSenders = 20;
    double deadlineMs = 200.0;
    std::string transport_prot = "ns3::TcpD2tcp";
    double simulationTime = 2.0;

    CommandLine cmd (__FILE__);
    cmd.AddValue ("nSenders", "Number of sender nodes", nSenders);
    cmd.AddValue ("deadline", "Deadline in milliseconds", deadlineMs);
    cmd.Parse (argc, argv);

    // --- 1. GLOBAL CONFIG (The 3.39 way) ---
    // In 3.39, you set the TypeId of the socket via the L4Protocol attribute
    Config::SetDefault ("ns3::TcpL4Protocol::SocketType", TypeIdValue (TypeId::LookupByName (transport_prot)));
    
    // Use standard ECN behavior: it's often enabled via the 'UseEcn' attribute in QueueDiscs 
    // and recognized automatically by TcpDctcp.
    Config::SetDefault ("ns3::RedQueueDisc::UseEcn", BooleanValue (true));

    NodeContainer senders;
    senders.Create (nSenders);
    Ptr<Node> receiver = CreateObject<Node> ();
    Ptr<Node> apRouter = CreateObject<Node> ();

    // --- 2. TOPOLOGY ---
    PointToPointHelper p2p;
    p2p.SetDeviceAttribute ("DataRate", StringValue ("1Gbps"));
    p2p.SetChannelAttribute ("Delay", StringValue ("10us"));

    PointToPointHelper bottleneckP2p;
    bottleneckP2p.SetDeviceAttribute ("DataRate", StringValue ("100Mbps"));
    bottleneckP2p.SetChannelAttribute ("Delay", StringValue ("100us"));

    NetDeviceContainer receiverDevices = bottleneckP2p.Install (apRouter, receiver);

    InternetStackHelper stack;
    stack.InstallAll ();

    // --- 3. TRAFFIC CONTROL (The "K" Threshold) ---
    TrafficControlHelper tch;
    uint32_t thresholdK = 20; // 
    
    tch.SetRootQueueDisc ("ns3::RedQueueDisc",
                          "LinkBandwidth", StringValue ("100Mbps"),
                          "MinTh", DoubleValue (thresholdK),
                          "MaxTh", DoubleValue (thresholdK),
                          "QW", DoubleValue (1.0)); // Step function for DCTCP 

    tch.Install (receiverDevices.Get (0));

    Ipv4AddressHelper address;
    for (uint32_t i = 0; i < nSenders; ++i)
    {
        NetDeviceContainer d = p2p.Install (senders.Get (i), apRouter);
        std::stringstream ss;
        ss << "10.2." << (i + 1) << ".0";
        address.SetBase (ss.str ().c_str (), "255.255.255.0");
        address.Assign (d);
    }
    
    address.SetBase ("10.1.1.0", "255.255.255.0");
    Ipv4InterfaceContainer receiverInterface = address.Assign (receiverDevices);

    // --- 4. APPLICATIONS ---
    uint16_t port = 911;
    PacketSinkHelper sink ("ns3::TcpSocketFactory", InetSocketAddress (Ipv4Address::GetAny (), port));
    ApplicationContainer sinkApp = sink.Install (receiver);
    sinkApp.Start (Seconds (0.0));
    sinkApp.Stop (Seconds (simulationTime));

    BulkSendHelper source ("ns3::TcpSocketFactory", InetSocketAddress (receiverInterface.GetAddress (1), port));
    for (uint32_t i = 0; i < nSenders; ++i)
    {
        ApplicationContainer sourceApp = source.Install (senders.Get (i));
        sourceApp.Start (Seconds (0.1 + (i * 0.001))); 
        sourceApp.Stop (Seconds (simulationTime));
    }
    
    Ipv4GlobalRoutingHelper::PopulateRoutingTables ();
    Simulator::Stop (Seconds (simulationTime));
    Simulator::Run ();

    uint32_t totalBytes = DynamicCast<PacketSink> (sinkApp.Get (0))->GetTotalRx ();
    double throughput = (totalBytes * 8.0) / (simulationTime * 1000000.0);

    std::cout << "\n--- D2TCP Incast Results ---" << std::endl;
    std::cout << "Throughput: " << throughput << " Mbps" << std::endl;
    
    Simulator::Destroy ();
    return 0;
}
