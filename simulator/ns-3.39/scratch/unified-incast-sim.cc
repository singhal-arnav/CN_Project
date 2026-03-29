/* =============================================================================
 * unified-incast-sim.cc
 * =============================================================================
 * Unified, menu-driven ns-3 simulation for TCP Incast experiments.
 *
 * Supported Protocols / Modes:
 *   1. DCTCP          — Baseline Data Centre TCP with ECN
 *   2. D2TCP          — Deadline-Driven TCP (penalty-function based on deadline)
 *   3. SDN-D2TCP      — SDN-assisted D2TCP with per-flow priority assignment
 *   4. SDN-D2TCP-MOD  — Modified SDN-D2TCP with tunable priority factor
 *   5. ALL            — Run all four schemes back-to-back and print comparison
 *
 * Build (from your ns-3 root):
 *   cp unified-incast-sim.cc scratch/unified-incast-sim.cc
 *   ./ns3 build
 *   ./ns3 run "scratch/unified-incast-sim"
 *
 * Command-line options:
 *   --mode=<1-5|dctcp|d2tcp|sdnd2tcp|sdnd2tcpmod|all>
 *   --nSenders=<N>         (default: 20)
 *   --deadline=<ms>        (default: 200.0)
 *   --simTime=<s>          (default: 2.0)
 *   --bottleneckBw=<str>   (default: "100Mbps")
 *   --accessBw=<str>       (default: "1Gbps")
 *   --accessDelay=<str>    (default: "10us")
 *   --bottleneckDelay=<str>(default: "100us")
 *   --ecnThreshold=<K>     (default: 20)
 *   --interactive          — Show the interactive ASCII menu (default if no --mode given)
 *
 * Example:
 *   ./ns3 run "scratch/unified-incast-sim --mode=all --nSenders=30"
 *   ./ns3 run "scratch/unified-incast-sim --interactive"
 * =============================================================================
 */

#include "ns3/applications-module.h"
#include "ns3/core-module.h"
#include "ns3/internet-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/traffic-control-module.h"

#include <algorithm>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE ("UnifiedIncastSim");

// =============================================================================
// SECTION 1 — Data Structures
// =============================================================================

/** Simulation parameters — single source of truth passed into every runner. */
struct SimParams
{
    uint32_t    nSenders        = 20;
    double      deadlineMs      = 200.0;
    double      simTime         = 2.0;
    std::string bottleneckBw    = "100Mbps";
    std::string accessBw        = "1Gbps";
    std::string accessDelay     = "10us";
    std::string bottleneckDelay = "100us";
    uint32_t    ecnThreshold    = 20;       // RED MinTh == MaxTh == K packets
    uint32_t    nPriorityFlows  = 5;        // SDN: first N senders get high priority
    double      priorityR       = 0.5;      // SDN: r-factor for priority flows
};

/** Results collected after each simulation run. */
struct SimResults
{
    std::string protocol;
    double      throughputMbps  = 0.0;
    uint64_t    totalBytesRx    = 0;
    double      simTimeSec      = 0.0;

    // Per-flow breakdown (populated for SDN variants)
    struct FlowInfo
    {
        uint32_t id;
        double   rFactor;
        uint64_t estimatedBytes;
        bool     isPriority;
    };
    std::vector<FlowInfo> flows;
};

// =============================================================================
// SECTION 2 — Shared Topology Builder
// =============================================================================

/**
 * Builds the shared star-with-bottleneck topology used by every protocol:
 *
 *   Sender[0..N-1]
 *        |  (accessBw, accessDelay)
 *        v
 *      apRouter  ---(bottleneckBw, bottleneckDelay)---> receiver
 *
 * Installs RED+ECN queue on the bottleneck egress port of apRouter.
 * Returns the receiver's IP address on the bottleneck interface.
 */
static Ipv4Address
BuildTopology (const SimParams&        p,
               NodeContainer&          senders,
               Ptr<Node>&              receiver,
               Ptr<Node>&              apRouter,
               ApplicationContainer&   sinkApp)
{
    // --- Nodes ---
    senders.Create (p.nSenders);
    receiver = CreateObject<Node> ();
    apRouter = CreateObject<Node> ();

    // --- Links ---
    PointToPointHelper accessP2p;
    accessP2p.SetDeviceAttribute  ("DataRate", StringValue (p.accessBw));
    accessP2p.SetChannelAttribute ("Delay",    StringValue (p.accessDelay));

    PointToPointHelper bottleneckP2p;
    bottleneckP2p.SetDeviceAttribute  ("DataRate", StringValue (p.bottleneckBw));
    bottleneckP2p.SetChannelAttribute ("Delay",    StringValue (p.bottleneckDelay));

    NetDeviceContainer bottleneckDevs = bottleneckP2p.Install (apRouter, receiver);

    // --- Internet Stack ---
    InternetStackHelper stack;
    stack.InstallAll ();

    // --- RED + ECN queue on bottleneck (apRouter egress) ---
    TrafficControlHelper tch;
    tch.SetRootQueueDisc ("ns3::RedQueueDisc",
                          "LinkBandwidth", StringValue (p.bottleneckBw),
                          "MinTh",         DoubleValue (p.ecnThreshold),
                          "MaxTh",         DoubleValue (p.ecnThreshold),
                          "QW",            DoubleValue (1.0));  // step-function marking
    tch.Install (bottleneckDevs.Get (0));

    // --- IP Addressing ---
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

    // --- Sink Application ---
    const uint16_t port = 911;
    PacketSinkHelper sink ("ns3::TcpSocketFactory",
                           InetSocketAddress (Ipv4Address::GetAny (), port));
    sinkApp = sink.Install (receiver);
    sinkApp.Start (Seconds (0.0));
    sinkApp.Stop  (Seconds (p.simTime));

    // Return receiver IP (index 1 = receiver side of bottleneck link)
    return bottleneckIf.GetAddress (1);
}

// =============================================================================
// SECTION 3 — Shared Sender Launcher
// =============================================================================

/**
 * Installs BulkSend sources on all senders, staggered by 1 ms.
 * Optionally schedules SDN priority/deadline config on each socket.
 *
 * @param useSDN          If true, schedule per-socket SDN attribute setting.
 * @param congOpsClass    TypeId name of the CongestionOps class (e.g. "TcpSdnD2tcp").
 */
static void
LaunchSenders (const SimParams&       p,
               const NodeContainer&   senders,
               Ipv4Address            receiverIp,
               bool                   useSDN        = false,
               const std::string&     congOpsClass  = "")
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
            // SDN controller simulated: short flows (first nPriorityFlows) get
            // a higher r-factor, representing delay-sensitive flow prioritisation.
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

// =============================================================================
// SECTION 4 — Per-Protocol Runners
// =============================================================================

/** Run DCTCP incast simulation. */
static SimResults
RunDctcp (SimParams p)
{
    Config::SetDefault ("ns3::TcpL4Protocol::SocketType",
                        TypeIdValue (TypeId::LookupByName ("ns3::TcpDctcp")));
    Config::SetDefault ("ns3::RedQueueDisc::UseEcn", BooleanValue (true));

    NodeContainer          senders;
    Ptr<Node>              receiver, apRouter;
    ApplicationContainer   sinkApp;

    Ipv4Address rxIp = BuildTopology (p, senders, receiver, apRouter, sinkApp);
    LaunchSenders (p, senders, rxIp);

    Simulator::Stop (Seconds (p.simTime));
    Simulator::Run  ();

    SimResults res;
    res.protocol      = "DCTCP";
    res.simTimeSec    = p.simTime;
    res.totalBytesRx  = DynamicCast<PacketSink> (sinkApp.Get (0))->GetTotalRx ();
    res.throughputMbps = (res.totalBytesRx * 8.0) / (p.simTime * 1e6);

    Simulator::Destroy ();
    return res;
}

/** Run D2TCP incast simulation. */
static SimResults
RunD2tcp (SimParams p)
{
    Config::SetDefault ("ns3::TcpD2tcp::Deadline",
                        TimeValue (MilliSeconds (p.deadlineMs)));
    Config::SetDefault ("ns3::TcpL4Protocol::SocketType",
                        TypeIdValue (TypeId::LookupByName ("ns3::TcpD2tcp")));
    Config::SetDefault ("ns3::RedQueueDisc::UseEcn", BooleanValue (true));

    NodeContainer          senders;
    Ptr<Node>              receiver, apRouter;
    ApplicationContainer   sinkApp;

    Ipv4Address rxIp = BuildTopology (p, senders, receiver, apRouter, sinkApp);
    LaunchSenders (p, senders, rxIp);

    Simulator::Stop (Seconds (p.simTime));
    Simulator::Run  ();

    SimResults res;
    res.protocol      = "D2TCP";
    res.simTimeSec    = p.simTime;
    res.totalBytesRx  = DynamicCast<PacketSink> (sinkApp.Get (0))->GetTotalRx ();
    res.throughputMbps = (res.totalBytesRx * 8.0) / (p.simTime * 1e6);

    Simulator::Destroy ();
    return res;
}

/** Run SDN-D2TCP incast simulation. */
static SimResults
RunSdnD2tcp (SimParams p)
{
    Config::SetDefault ("ns3::TcpL4Protocol::SocketType",
                        TypeIdValue (TypeId::LookupByName ("ns3::TcpSdnD2tcp")));
    Config::SetDefault ("ns3::RedQueueDisc::UseEcn", BooleanValue (true));

    NodeContainer          senders;
    Ptr<Node>              receiver, apRouter;
    ApplicationContainer   sinkApp;

    Ipv4Address rxIp = BuildTopology (p, senders, receiver, apRouter, sinkApp);
    LaunchSenders (p, senders, rxIp, /*useSDN=*/ true, "ns3::TcpSdnD2tcp");

    Simulator::Stop (Seconds (p.simTime));
    Simulator::Run  ();

    SimResults res;
    res.protocol   = "SDN-D2TCP";
    res.simTimeSec = p.simTime;
    res.totalBytesRx  = DynamicCast<PacketSink> (sinkApp.Get (0))->GetTotalRx ();
    res.throughputMbps = (res.totalBytesRx * 8.0) / (p.simTime * 1e6);

    for (uint32_t i = 0; i < p.nSenders; ++i)
    {
        double rFactor = (i < p.nPriorityFlows) ? p.priorityR : 0.0;
        res.flows.push_back ({i, rFactor, res.totalBytesRx / p.nSenders, rFactor > 0});
    }

    Simulator::Destroy ();
    return res;
}

/** Run SDN-D2TCP-MOD incast simulation. */
static SimResults
RunSdnD2tcpMod (SimParams p)
{
    Config::SetDefault ("ns3::TcpL4Protocol::SocketType",
                        TypeIdValue (TypeId::LookupByName ("ns3::TcpSdnD2tcpMod")));
    Config::SetDefault ("ns3::RedQueueDisc::UseEcn", BooleanValue (true));

    NodeContainer          senders;
    Ptr<Node>              receiver, apRouter;
    ApplicationContainer   sinkApp;

    Ipv4Address rxIp = BuildTopology (p, senders, receiver, apRouter, sinkApp);
    LaunchSenders (p, senders, rxIp, /*useSDN=*/ true, "ns3::TcpSdnD2tcpMod");

    Simulator::Stop (Seconds (p.simTime));
    Simulator::Run  ();

    SimResults res;
    res.protocol   = "SDN-D2TCP-MOD";
    res.simTimeSec = p.simTime;
    res.totalBytesRx  = DynamicCast<PacketSink> (sinkApp.Get (0))->GetTotalRx ();
    res.throughputMbps = (res.totalBytesRx * 8.0) / (p.simTime * 1e6);

    for (uint32_t i = 0; i < p.nSenders; ++i)
    {
        double rFactor = (i < p.nPriorityFlows) ? p.priorityR : 0.0;
        res.flows.push_back ({i, rFactor, res.totalBytesRx / p.nSenders, rFactor > 0});
    }

    Simulator::Destroy ();
    return res;
}

// =============================================================================
// SECTION 5 — Output / Printing Helpers
// =============================================================================

static void
PrintBanner ()
{
    std::cout << "\n";
    std::cout << "╔══════════════════════════════════════════════════════════════╗\n";
    std::cout << "║          UNIFIED TCP INCAST SIMULATION — ns-3               ║\n";
    std::cout << "║  Protocols: DCTCP | D2TCP | SDN-D2TCP | SDN-D2TCP-MOD       ║\n";
    std::cout << "╚══════════════════════════════════════════════════════════════╝\n";
}

static void
PrintParams (const SimParams& p)
{
    std::cout << "\n┌─── Simulation Parameters ─────────────────────────────────┐\n";
    std::cout << "│  Senders        : " << std::setw(5)  << p.nSenders        << "                              │\n";
    std::cout << "│  Deadline       : " << std::setw(5)  << p.deadlineMs      << " ms                          │\n";
    std::cout << "│  Sim Time       : " << std::setw(5)  << p.simTime         << " s                           │\n";
    std::cout << "│  Bottleneck BW  : " << std::setw(10) << p.bottleneckBw    << "                        │\n";
    std::cout << "│  Access BW      : " << std::setw(10) << p.accessBw        << "                        │\n";
    std::cout << "│  ECN Threshold K: " << std::setw(5)  << p.ecnThreshold    << " packets                     │\n";
    std::cout << "│  Priority Flows : " << std::setw(5)  << p.nPriorityFlows  << "  (SDN modes)                │\n";
    std::cout << "│  Priority r     : " << std::setw(5)  << p.priorityR       << "  (SDN modes)                │\n";
    std::cout << "└────────────────────────────────────────────────────────────┘\n\n";
}

static void
PrintResult (const SimResults& r)
{
    std::cout << "\n┌─── " << r.protocol << " Results ";
    std::string pad (55 - r.protocol.size (), '─');
    std::cout << pad << "┐\n";
    std::cout << "│  Total Bytes Rx : " << std::setw(12) << r.totalBytesRx  << " bytes                   │\n";
    std::cout << "│  Throughput     : " << std::fixed << std::setprecision(2)
              << std::setw(10) << r.throughputMbps << " Mbps                        │\n";

    if (!r.flows.empty ())
    {
        std::cout << "│                                                            │\n";
        std::cout << "│  Flow ID │ r-Factor │  Est. Bytes │  Priority              │\n";
        std::cout << "│  ────────┼──────────┼─────────────┼────────────────────── │\n";
        for (const auto& f : r.flows)
        {
            std::cout << "│  Flow " << std::setw(2) << f.id
                      << "  │   " << std::setw(4) << f.rFactor
                      << "   │ " << std::setw(11) << f.estimatedBytes
                      << " │  " << (f.isPriority ? "PRIORITY      " : "STANDARD      ")
                      << "         │\n";
        }
    }
    std::cout << "└────────────────────────────────────────────────────────────┘\n";
}

static void
PrintComparison (const std::vector<SimResults>& results)
{
    std::cout << "\n╔══════════════════════════════════════════════════════════════╗\n";
    std::cout << "║                  COMPARISON SUMMARY                         ║\n";
    std::cout << "╠══════════════╦═══════════════╦══════════════════════════════╣\n";
    std::cout << "║  Protocol    ║  Throughput   ║  Total Rx Bytes              ║\n";
    std::cout << "╠══════════════╬═══════════════╬══════════════════════════════╣\n";

    double best = 0.0;
    for (const auto& r : results) best = std::max (best, r.throughputMbps);

    for (const auto& r : results)
    {
        std::string marker = (r.throughputMbps == best) ? " ◀ BEST" : "       ";
        std::cout << "║  " << std::left  << std::setw(12) << r.protocol
                  << "║  " << std::right << std::fixed << std::setprecision(2)
                  << std::setw(8) << r.throughputMbps << " Mbps"
                  << " ║  " << std::setw(14) << r.totalBytesRx
                  << " bytes" << marker << " ║\n";
    }
    std::cout << "╚══════════════╩═══════════════╩══════════════════════════════╝\n\n";
}

// =============================================================================
// SECTION 6 — Interactive ASCII Menu
// =============================================================================

static void
PrintMenu ()
{
    std::cout << "\n┌─── Select Simulation Mode ────────────────────────────────┐\n";
    std::cout << "│                                                            │\n";
    std::cout << "│   1.  DCTCP           — Baseline Data Centre TCP           │\n";
    std::cout << "│   2.  D2TCP           — Deadline-Driven TCP                │\n";
    std::cout << "│   3.  SDN-D2TCP       — SDN-assisted D2TCP                 │\n";
    std::cout << "│   4.  SDN-D2TCP-MOD   — Modified SDN-D2TCP                 │\n";
    std::cout << "│   5.  ALL             — Run all schemes & compare          │\n";
    std::cout << "│   0.  Exit                                                 │\n";
    std::cout << "│                                                            │\n";
    std::cout << "└────────────────────────────────────────────────────────────┘\n";
    std::cout << "  Choice: ";
}

static void
ConfigMenu (SimParams& p)
{
    std::cout << "\n┌─── Configure Parameters (press Enter to keep default) ────┐\n";

    auto AskUint = [](const std::string& label, uint32_t def) -> uint32_t
    {
        std::cout << "│  " << label << " [" << def << "]: ";
        std::string line;
        std::getline (std::cin, line);
        if (line.empty ()) return def;
        try { return static_cast<uint32_t> (std::stoul (line)); }
        catch (...) { return def; }
    };

    auto AskDouble = [](const std::string& label, double def) -> double
    {
        std::cout << "│  " << label << " [" << def << "]: ";
        std::string line;
        std::getline (std::cin, line);
        if (line.empty ()) return def;
        try { return std::stod (line); }
        catch (...) { return def; }
    };

    auto AskStr = [](const std::string& label, const std::string& def) -> std::string
    {
        std::cout << "│  " << label << " [" << def << "]: ";
        std::string line;
        std::getline (std::cin, line);
        return line.empty () ? def : line;
    };

    p.nSenders        = AskUint   ("Number of senders  ", p.nSenders);
    p.deadlineMs      = AskDouble ("Deadline (ms)       ", p.deadlineMs);
    p.simTime         = AskDouble ("Sim time (s)        ", p.simTime);
    p.bottleneckBw    = AskStr    ("Bottleneck bandwidth", p.bottleneckBw);
    p.accessBw        = AskStr    ("Access bandwidth    ", p.accessBw);
    p.ecnThreshold    = AskUint   ("ECN threshold K     ", p.ecnThreshold);
    p.nPriorityFlows  = AskUint   ("Priority flows (SDN)", p.nPriorityFlows);
    p.priorityR       = AskDouble ("Priority r factor   ", p.priorityR);

    std::cout << "└────────────────────────────────────────────────────────────┘\n";
}

// =============================================================================
// SECTION 7 — Mode Dispatcher
// =============================================================================

static SimResults
Dispatch (int mode, const SimParams& p)
{
    switch (mode)
    {
        case 1: return RunDctcp      (p);
        case 2: return RunD2tcp      (p);
        case 3: return RunSdnD2tcp   (p);
        case 4: return RunSdnD2tcpMod(p);
        default:
            NS_FATAL_ERROR ("Unknown mode: " << mode);
    }
    return {};
}

/** Parse a string mode argument to an integer (1-4), or 0 for "all". */
static int
ParseModeArg (const std::string& s)
{
    std::string lower = s;
    std::transform (lower.begin (), lower.end (), lower.begin (), ::tolower);

    if (lower == "1" || lower == "dctcp")         return 1;
    if (lower == "2" || lower == "d2tcp")          return 2;
    if (lower == "3" || lower == "sdnd2tcp")       return 3;
    if (lower == "4" || lower == "sdnd2tcpmod")    return 4;
    if (lower == "5" || lower == "all")            return 5;
    return -1;  // invalid / not provided
}

// =============================================================================
// SECTION 8 — main()
// =============================================================================

int
main (int argc, char* argv[])
{
    // -------------------------------------------------------------------------
    // Default parameters
    // -------------------------------------------------------------------------
    SimParams p;
    std::string modeArg   = "";
    bool        interactive = false;

    // -------------------------------------------------------------------------
    // Command-line parsing
    // -------------------------------------------------------------------------
    CommandLine cmd (__FILE__);
    cmd.AddValue ("mode",           "Protocol mode: 1-5, dctcp, d2tcp, sdnd2tcp, sdnd2tcpmod, all", modeArg);
    cmd.AddValue ("nSenders",       "Number of sender nodes",            p.nSenders);
    cmd.AddValue ("deadline",       "Deadline in milliseconds",          p.deadlineMs);
    cmd.AddValue ("simTime",        "Simulation duration in seconds",    p.simTime);
    cmd.AddValue ("bottleneckBw",   "Bottleneck link bandwidth",         p.bottleneckBw);
    cmd.AddValue ("accessBw",       "Access link bandwidth",             p.accessBw);
    cmd.AddValue ("accessDelay",    "Access link one-way delay",         p.accessDelay);
    cmd.AddValue ("bottleneckDelay","Bottleneck link one-way delay",     p.bottleneckDelay);
    cmd.AddValue ("ecnThreshold",   "RED ECN marking threshold K (pkts)",p.ecnThreshold);
    cmd.AddValue ("nPriorityFlows", "Number of priority flows (SDN)",    p.nPriorityFlows);
    cmd.AddValue ("priorityR",      "SDN priority r-factor",             p.priorityR);
    cmd.AddValue ("interactive",    "Force interactive menu",            interactive);
    cmd.Parse (argc, argv);

    PrintBanner ();

    int mode = ParseModeArg (modeArg);

    // -------------------------------------------------------------------------
    // Interactive menu if no valid mode provided on command line
    // -------------------------------------------------------------------------
    if (mode < 0 || interactive)
    {
        std::cout << "\nNo --mode provided or --interactive flag set. Entering interactive mode.\n";

        char configChoice;
        std::cout << "\n  Configure parameters before running? (y/N): ";
        std::string line;
        std::getline (std::cin, line);
        configChoice = line.empty () ? 'n' : std::tolower (line[0]);

        if (configChoice == 'y')
            ConfigMenu (p);

        while (true)
        {
            PrintMenu ();
            std::getline (std::cin, line);
            if (line.empty ()) continue;

            try { mode = std::stoi (line); }
            catch (...) { mode = -1; }

            if (mode == 0)
            {
                std::cout << "\n  Exiting. Goodbye!\n\n";
                return 0;
            }
            if (mode >= 1 && mode <= 5) break;

            std::cout << "  ⚠  Invalid choice. Please enter 0-5.\n";
        }
    }

    // -------------------------------------------------------------------------
    // Print chosen config, then run
    // -------------------------------------------------------------------------
    PrintParams (p);

    if (mode == 5)
    {
        // Run ALL four protocols sequentially and compare
        std::cout << "Running all four protocols sequentially...\n\n";
        std::vector<SimResults> allResults;

        for (int m = 1; m <= 4; ++m)
        {
            std::cout << "▶  Running mode " << m << " ...\n";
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
