#include "ns3/applications-module.h"
#include "ns3/core-module.h"
#include "ns3/internet-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/traffic-control-module.h"

#include <algorithm>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE ("UnifiedIncastSim");

struct SimParams
{
    uint32_t    nSenders        = 20;
    double      deadlineMs      = 200.0;
    double      simTime         = 2.0;
    std::string bottleneckBw    = "100Mbps";
    std::string accessBw        = "1Gbps";
    std::string accessDelay     = "10us";
    std::string bottleneckDelay = "100us";
    uint32_t    ecnThreshold    = 20;
    uint32_t    nPriorityFlows  = 5;
    double      priorityR       = 0.5;
};

struct SimResults
{
    std::string protocol;
    double      throughputMbps = 0.0;
    uint64_t    totalBytesRx   = 0;
    double      simTimeSec     = 0.0;

    struct FlowInfo
    {
        uint32_t id;
        double   rFactor;
        uint64_t estimatedBytes;
        bool     isPriority;
    };
    std::vector<FlowInfo> flows;
};

static Ipv4Address
BuildTopology (const SimParams&      p,
               NodeContainer&        senders,
               Ptr<Node>&            receiver,
               Ptr<Node>&            apRouter,
               ApplicationContainer& sinkApp)
{
    senders.Create (p.nSenders);
    receiver = CreateObject<Node> ();
    apRouter = CreateObject<Node> ();

    PointToPointHelper accessP2p;
    accessP2p.SetDeviceAttribute  ("DataRate", StringValue (p.accessBw));
    accessP2p.SetChannelAttribute ("Delay",    StringValue (p.accessDelay));

    PointToPointHelper bottleneckP2p;
    bottleneckP2p.SetDeviceAttribute  ("DataRate", StringValue (p.bottleneckBw));
    bottleneckP2p.SetChannelAttribute ("Delay",    StringValue (p.bottleneckDelay));

    NetDeviceContainer bottleneckDevs = bottleneckP2p.Install (apRouter, receiver);

    InternetStackHelper stack;
    stack.InstallAll ();

    TrafficControlHelper tch;
    tch.SetRootQueueDisc ("ns3::RedQueueDisc",
                          "LinkBandwidth", StringValue (p.bottleneckBw),
                          "MinTh",         DoubleValue (p.ecnThreshold),
                          "MaxTh",         DoubleValue (p.ecnThreshold),
                          "QW",            DoubleValue (1.0));
    tch.Install (bottleneckDevs.Get (0));

    Ipv4AddressHelper address;
    for (uint32_t i = 0; i < p.nSenders; ++i)
    {
        NetDeviceContainer d = accessP2p.Install (senders.Get (i), apRouter);
        std::ostringstream ss;
        ss << "10.2." << (i + 1) << ".0";
        address.SetBase (ss.str ().c_str (), "255.255.255.0");
        address.Assign (d);
    }

    address.SetBase ("10.1.1.0", "255.255.255.0");
    Ipv4InterfaceContainer bottleneckIf = address.Assign (bottleneckDevs);

    Ipv4GlobalRoutingHelper::PopulateRoutingTables ();

    const uint16_t port = 911;
    PacketSinkHelper sink ("ns3::TcpSocketFactory",
                           InetSocketAddress (Ipv4Address::GetAny (), port));
    sinkApp = sink.Install (receiver);
    sinkApp.Start (Seconds (0.0));
    sinkApp.Stop  (Seconds (p.simTime));

    return bottleneckIf.GetAddress (1);
}

static void
LaunchSenders (const SimParams&     p,
               const NodeContainer& senders,
               Ipv4Address          receiverIp,
               bool                 useSDN       = false,
               const std::string&   congOpsClass = "")
{
    const uint16_t port = 911;
    BulkSendHelper source ("ns3::TcpSocketFactory",
                           InetSocketAddress (receiverIp, port));

    for (uint32_t i = 0; i < p.nSenders; ++i)
    {
        double startTime = 0.1 + (i * 0.001);

        ApplicationContainer srcApp = source.Install (senders.Get (i));
        srcApp.Start (Seconds (startTime));
        srcApp.Stop  (Seconds (p.simTime));

        if (useSDN && !congOpsClass.empty ())
        {
            double rFactor = (i < p.nPriorityFlows) ? p.priorityR : 0.0;

            std::string socketPath =
                "/NodeList/" + std::to_string (i) +
                "/$ns3::TcpL4Protocol/SocketList/0/CongestionOps/$" +
                congOpsClass + "/";

            double cfgTime = startTime + 0.001;

            Simulator::Schedule (Seconds (cfgTime), &Config::Set,
                                 socketPath + "Deadline",
                                 TimeValue (MilliSeconds (p.deadlineMs)));

            Simulator::Schedule (Seconds (cfgTime), &Config::Set,
                                 socketPath + "PriorityFactor",
                                 DoubleValue (rFactor));
        }
    }
}

static SimResults
RunDctcp (SimParams p)
{
    Config::SetDefault ("ns3::TcpL4Protocol::SocketType",
                        TypeIdValue (TypeId::LookupByName ("ns3::TcpDctcp")));
    Config::SetDefault ("ns3::RedQueueDisc::UseEcn", BooleanValue (true));

    NodeContainer senders;
    Ptr<Node> receiver, apRouter;
    ApplicationContainer sinkApp;

    Ipv4Address rxIp = BuildTopology (p, senders, receiver, apRouter, sinkApp);
    LaunchSenders (p, senders, rxIp);

    Simulator::Stop (Seconds (p.simTime));
    Simulator::Run  ();

    SimResults res;
    res.protocol       = "DCTCP";
    res.simTimeSec     = p.simTime;
    res.totalBytesRx   = DynamicCast<PacketSink> (sinkApp.Get (0))->GetTotalRx ();
    res.throughputMbps = (res.totalBytesRx * 8.0) / (p.simTime * 1e6);

    Simulator::Destroy ();
    return res;
}

static SimResults
RunD2tcp (SimParams p)
{
    Config::SetDefault ("ns3::TcpD2tcp::Deadline",
                        TimeValue (MilliSeconds (p.deadlineMs)));
    Config::SetDefault ("ns3::TcpL4Protocol::SocketType",
                        TypeIdValue (TypeId::LookupByName ("ns3::TcpD2tcp")));
    Config::SetDefault ("ns3::RedQueueDisc::UseEcn", BooleanValue (true));

    NodeContainer senders;
    Ptr<Node> receiver, apRouter;
    ApplicationContainer sinkApp;

    Ipv4Address rxIp = BuildTopology (p, senders, receiver, apRouter, sinkApp);
    LaunchSenders (p, senders, rxIp);

    Simulator::Stop (Seconds (p.simTime));
    Simulator::Run  ();

    SimResults res;
    res.protocol       = "D2TCP";
    res.simTimeSec     = p.simTime;
    res.totalBytesRx   = DynamicCast<PacketSink> (sinkApp.Get (0))->GetTotalRx ();
    res.throughputMbps = (res.totalBytesRx * 8.0) / (p.simTime * 1e6);

    Simulator::Destroy ();
    return res;
}

static SimResults
RunSdnD2tcp (SimParams p)
{
    Config::SetDefault ("ns3::TcpL4Protocol::SocketType",
                        TypeIdValue (TypeId::LookupByName ("ns3::TcpSdnD2tcp")));
    Config::SetDefault ("ns3::RedQueueDisc::UseEcn", BooleanValue (true));

    NodeContainer senders;
    Ptr<Node> receiver, apRouter;
    ApplicationContainer sinkApp;

    Ipv4Address rxIp = BuildTopology (p, senders, receiver, apRouter, sinkApp);
    LaunchSenders (p, senders, rxIp, true, "ns3::TcpSdnD2tcp");

    Simulator::Stop (Seconds (p.simTime));
    Simulator::Run  ();

    SimResults res;
    res.protocol       = "SDN-D2TCP";
    res.simTimeSec     = p.simTime;
    res.totalBytesRx   = DynamicCast<PacketSink> (sinkApp.Get (0))->GetTotalRx ();
    res.throughputMbps = (res.totalBytesRx * 8.0) / (p.simTime * 1e6);

    for (uint32_t i = 0; i < p.nSenders; ++i)
    {
        double rFactor = (i < p.nPriorityFlows) ? p.priorityR : 0.0;
        res.flows.push_back ({i, rFactor, res.totalBytesRx / p.nSenders, rFactor > 0});
    }

    Simulator::Destroy ();
    return res;
}

static SimResults
RunSdnD2tcpMod (SimParams p)
{
    Config::SetDefault ("ns3::TcpL4Protocol::SocketType",
                        TypeIdValue (TypeId::LookupByName ("ns3::TcpSdnD2tcpMod")));
    Config::SetDefault ("ns3::RedQueueDisc::UseEcn", BooleanValue (true));

    NodeContainer senders;
    Ptr<Node> receiver, apRouter;
    ApplicationContainer sinkApp;

    Ipv4Address rxIp = BuildTopology (p, senders, receiver, apRouter, sinkApp);
    LaunchSenders (p, senders, rxIp, true, "ns3::TcpSdnD2tcpMod");

    Simulator::Stop (Seconds (p.simTime));
    Simulator::Run  ();

    SimResults res;
    res.protocol       = "SDN-D2TCP-MOD";
    res.simTimeSec     = p.simTime;
    res.totalBytesRx   = DynamicCast<PacketSink> (sinkApp.Get (0))->GetTotalRx ();
    res.throughputMbps = (res.totalBytesRx * 8.0) / (p.simTime * 1e6);

    for (uint32_t i = 0; i < p.nSenders; ++i)
    {
        double rFactor = (i < p.nPriorityFlows) ? p.priorityR : 0.0;
        res.flows.push_back ({i, rFactor, res.totalBytesRx / p.nSenders, rFactor > 0});
    }

    Simulator::Destroy ();
    return res;
}

static void
PrintBanner ()
{
    std::cout << "\n";
    std::cout << "  Unified TCP Incast Simulation\n";
    std::cout << "  Protocols: DCTCP  D2TCP  SDN-D2TCP  SDN-D2TCP-MOD\n";
    std::cout << "\n";
}

static void
PrintParams (const SimParams& p)
{
    std::cout << "  Simulation Parameters\n";
    std::cout << "  ---------------------\n";
    std::cout << "  Senders          " << p.nSenders        << "\n";
    std::cout << "  Deadline         " << p.deadlineMs      << " ms\n";
    std::cout << "  Sim Time         " << p.simTime         << " s\n";
    std::cout << "  Bottleneck BW    " << p.bottleneckBw    << "\n";
    std::cout << "  Access BW        " << p.accessBw        << "\n";
    std::cout << "  ECN Threshold K  " << p.ecnThreshold    << " packets\n";
    std::cout << "  Priority Flows   " << p.nPriorityFlows  << "  (SDN modes)\n";
    std::cout << "  Priority r       " << p.priorityR       << "  (SDN modes)\n";
    std::cout << "\n";
}

static void
PrintResult (const SimResults& r)
{
    std::cout << "\n  " << r.protocol << " Results\n";
    std::cout << "  " << std::string (r.protocol.size () + 8, '-') << "\n";
    std::cout << "  Total Bytes Rx   " << r.totalBytesRx << " bytes\n";
    std::cout << "  Throughput       " << std::fixed << std::setprecision (2)
              << r.throughputMbps << " Mbps\n";

    if (!r.flows.empty ())
    {
        std::cout << "\n";
        std::cout << "  " << std::left
                  << std::setw (10) << "Flow ID"
                  << std::setw (12) << "r-Factor"
                  << std::setw (18) << "Est. Bytes"
                  << "Priority\n";
        std::cout << "  "
                  << std::setw (10) << "-------"
                  << std::setw (12) << "--------"
                  << std::setw (18) << "----------"
                  << "--------\n";

        for (const auto& f : r.flows)
        {
            std::cout << "  "
                      << std::left  << std::setw (10) << ("Flow " + std::to_string (f.id))
                      << std::setw (12) << f.rFactor
                      << std::setw (18) << f.estimatedBytes
                      << (f.isPriority ? "PRIORITY" : "STANDARD") << "\n";
        }
    }
    std::cout << "\n";
}

static void
PrintComparison (const std::vector<SimResults>& results)
{
    std::cout << "\n  Comparison Summary\n";
    std::cout << "  ------------------\n";
    std::cout << "  " << std::left
              << std::setw (18) << "Protocol"
              << std::setw (18) << "Throughput"
              << "Total Rx Bytes\n";
    std::cout << "  "
              << std::setw (18) << "--------"
              << std::setw (18) << "----------"
              << "--------------\n";

    double best = 0.0;
    for (const auto& r : results) best = std::max (best, r.throughputMbps);

    for (const auto& r : results)
    {
        std::string marker = (r.throughputMbps == best) ? "  <- best" : "";
        std::cout << "  "
                  << std::left  << std::setw (18) << r.protocol
                  << std::right << std::fixed << std::setprecision (2)
                  << std::setw (8) << r.throughputMbps << " Mbps    "
                  << std::left  << std::setw (14) << r.totalBytesRx
                  << marker << "\n";
    }
    std::cout << "\n";
}

static void
PrintMenu ()
{
    std::cout << "\n  Select a mode to run:\n\n";
    std::cout << "   1  DCTCP          Baseline Data Centre TCP\n";
    std::cout << "   2  D2TCP          Deadline-Driven TCP\n";
    std::cout << "   3  SDN-D2TCP      SDN-assisted D2TCP\n";
    std::cout << "   4  SDN-D2TCP-MOD  Modified SDN-D2TCP\n";
    std::cout << "   5  ALL            Run all schemes and compare\n";
    std::cout << "   0  Exit\n\n";
    std::cout << "  Choice: ";
}

static SimResults
Dispatch (int mode, const SimParams& p)
{
    switch (mode)
    {
        case 1: return RunDctcp       (p);
        case 2: return RunD2tcp       (p);
        case 3: return RunSdnD2tcp    (p);
        case 4: return RunSdnD2tcpMod (p);
        default:
            NS_FATAL_ERROR ("Unknown mode: " << mode);
    }
    return {};
}

static int
ParseModeArg (const std::string& s)
{
    std::string lower = s;
    std::transform (lower.begin (), lower.end (), lower.begin (), ::tolower);

    if (lower == "1" || lower == "dctcp")       return 1;
    if (lower == "2" || lower == "d2tcp")        return 2;
    if (lower == "3" || lower == "sdnd2tcp")     return 3;
    if (lower == "4" || lower == "sdnd2tcpmod")  return 4;
    if (lower == "5" || lower == "all")          return 5;
    return -1;
}

int
main (int argc, char* argv[])
{
    SimParams   p;
    std::string modeArg     = "";
    bool        interactive = false;

    CommandLine cmd (__FILE__);
    cmd.AddValue ("mode",            "Protocol mode: 1-5, dctcp, d2tcp, sdnd2tcp, sdnd2tcpmod, all", modeArg);
    cmd.AddValue ("nSenders",        "Number of sender nodes",             p.nSenders);
    cmd.AddValue ("deadline",        "Deadline in milliseconds",           p.deadlineMs);
    cmd.AddValue ("simTime",         "Simulation duration in seconds",     p.simTime);
    cmd.AddValue ("bottleneckBw",    "Bottleneck link bandwidth",          p.bottleneckBw);
    cmd.AddValue ("accessBw",        "Access link bandwidth",              p.accessBw);
    cmd.AddValue ("accessDelay",     "Access link one-way delay",          p.accessDelay);
    cmd.AddValue ("bottleneckDelay", "Bottleneck link one-way delay",      p.bottleneckDelay);
    cmd.AddValue ("ecnThreshold",    "RED ECN marking threshold K (pkts)", p.ecnThreshold);
    cmd.AddValue ("nPriorityFlows",  "Number of priority flows (SDN)",     p.nPriorityFlows);
    cmd.AddValue ("priorityR",       "SDN priority r-factor",              p.priorityR);
    cmd.AddValue ("interactive",     "Force interactive menu",             interactive);
    cmd.Parse (argc, argv);

    PrintBanner ();

    int mode = ParseModeArg (modeArg);

    if (mode < 0 || interactive)
    {
        while (true)
        {
            PrintMenu ();
            std::string line;
            std::getline (std::cin, line);
            if (line.empty ()) continue;

            try { mode = std::stoi (line); }
            catch (...) { mode = -1; }

            if (mode == 0)
            {
                std::cout << "\n  Exiting.\n\n";
                return 0;
            }
            if (mode >= 1 && mode <= 5) break;

            std::cout << "  Invalid choice. Please enter 0-5.\n";
        }
    }

    PrintParams (p);

    if (mode == 5)
    {
        std::cout << "  Running all four protocols...\n\n";
        std::vector<SimResults> allResults;

        for (int m = 1; m <= 4; ++m)
        {
            std::cout << "  Running mode " << m << "...\n";
            SimResults r = Dispatch (m, p);
            PrintResult (r);
            allResults.push_back (r);
        }

        PrintComparison (allResults);
    }
    else
    {
        SimResults r = Dispatch (mode, p);
        PrintResult (r);
    }

    return 0;
}
