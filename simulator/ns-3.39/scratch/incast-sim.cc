/*
 * unified-incast-sim.cc
 *
 * Research-grade ns-3 simulation for evaluating:
 *   DCTCP, D2TCP, SDN-D2TCP, SDN-D2TCP-MOD
 *
 * Metrics collected (per run, one CSV row appended to --csvOut):
 *   throughputMbps       — aggregate goodput at the receiver
 *   meanDelayMs          — mean per-packet end-to-end delay
 *   p95DelayMs           — 95th-percentile per-packet delay
 *   p99DelayMs           — 99th-percentile per-packet delay
 *   meanJitterMs         — mean inter-packet delay variation
 *   deadlineMissRate     — fraction of flows whose FCT exceeded deadline
 *   meanFctMs            — mean flow completion time (ms)
 *   p95FctMs             — 95th-percentile FCT (ms)
 *   p99FctMs             — 99th-percentile FCT (ms)
 *   lostPackets          — total packets lost
 *   txPackets            — total packets transmitted
 *   rxPackets            — total packets received
 *   pdr                  — packet delivery ratio (%)
 *   ecnMarkedFraction    — fraction of packets ECN-marked
 *   meanQueuePkts        — time-average queue occupancy (packets)
 *   linkUtilisation      — bottleneck utilisation (%)
 *   loadFraction         — offered load / link capacity
 *
 * Usage (called by run_sweeps.sh, no interactive menu):
 *   ./ns3 run "unified-incast-sim \
 *       --mode=dctcp \
 *       --nSenders=20 \
 *       --deadline=200 \
 *       --ecnThreshold=20 \
 *       --loadFraction=0.8 \
 *       --flowSizeKB=100 \
 *       --simTime=3.0 \
 *       --csvOut=results/sweep.csv"
 *
 * All parameters have sensible defaults so the binary runs stand-alone.
 *
 * Build:
 *   Copy to <ns3-root>/scratch/unified-incast-sim.cc, then
 *   ./ns3 build scratch/unified-incast-sim
 */

#include "ns3/applications-module.h"
#include "ns3/core-module.h"
#include "ns3/flow-monitor-module.h"
#include "ns3/internet-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/traffic-control-module.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE ("UnifiedIncastSim");

// ---------------------------------------------------------------------------
// Parameter struct — every field is a command-line argument
// ---------------------------------------------------------------------------
struct SimParams
{
    std::string mode            = "dctcp";   // dctcp | d2tcp | sdnd2tcp | sdnd2tcpmod
    uint32_t    nSenders        = 20;
    double      deadlineMs      = 200.0;
    double      simTime         = 3.0;

    // Topology
    std::string bottleneckBw    = "100Mbps"; // Shared downlink
    std::string accessBw        = "1Gbps";   // Per-sender uplink (oversubscribed)
    std::string accessDelay     = "10us";
    std::string bottleneckDelay = "100us";

    // Traffic
    double      loadFraction    = 0.8;       // Fraction of bottleneck capacity to offer
    uint32_t    flowSizeKB      = 100;       // Per-flow data volume (0 = unlimited/bulk)
    bool        mixedWorkload   = false;     // Mix short (10 KB) and long (1 MB) flows
    uint32_t    shortFlowRatio  = 50;        // % of senders that are short flows

    // ECN / congestion
    uint32_t    ecnThreshold    = 20;        // RED min/max threshold (packets) = K

    // SDN-mode settings
    uint32_t    nPriorityFlows  = 5;         // Flows assigned high priority (r > 0)
    double      priorityR       = 0.5;       // r-factor for priority flows

    // Output
    std::string csvOut          = "";        // Append one row here
    bool        verbose         = false;     // Print per-flow table
};

// ---------------------------------------------------------------------------
// Rich result struct — all research metrics
// ---------------------------------------------------------------------------
struct PerFlowResult
{
    uint32_t flowId;
    double   fctMs;          // Flow completion time (ms); -1 if not finished
    bool     missedDeadline;
    double   throughputMbps;
    double   delayMs;
    double   jitterMs;
    uint64_t txPkts;
    uint64_t rxPkts;
    uint64_t lostPkts;
    bool     isPriority;
    uint64_t compliantBytes;
};

struct SimResults
{
    // Identity
    std::string mode;
    uint32_t    nSenders;
    double      deadlineMs;
    double      loadFraction;
    uint32_t    ecnThreshold;
    bool        mixedWorkload;

    // Aggregate throughput
    double   throughputMbps;
    double   linkUtilisation;    // %

    // Delay (per-packet, across all flows)
    double   meanDelayMs;
    double   p95DelayMs;
    double   p99DelayMs;
    double   meanJitterMs;

    // FCT
    double   meanFctMs;
    double   p95FctMs;
    double   p99FctMs;
    double   deadlineMissRate;   // 0.0 – 1.0

    // Packet-level
    uint64_t txPackets;
    uint64_t rxPackets;
    uint64_t lostPackets;
    double   pdr;                // %

    // Congestion state
    double   ecnMarkedFraction;
    double   meanQueuePkts;
    
    double deadlineCompliantThroughputMbps;

    // Per-flow breakdown (for verbose output)
    std::vector<PerFlowResult> flows;
};

// ---------------------------------------------------------------------------
// Percentile helper (operates on a sorted or unsorted copy)
// ---------------------------------------------------------------------------
static double
Percentile (std::vector<double> v, double pct)
{
    if (v.empty ()) return 0.0;
    std::sort (v.begin (), v.end ());
    double idx = pct / 100.0 * (v.size () - 1);
    size_t lo  = static_cast<size_t> (idx);
    size_t hi  = std::min (lo + 1, v.size () - 1);
    double frac = idx - lo;
    return v[lo] * (1.0 - frac) + v[hi] * frac;
}

// ---------------------------------------------------------------------------
// Queue-length probe — scheduled every 1 ms, accumulates a time average
// ---------------------------------------------------------------------------
static uint32_t  g_queueSamples     = 0;
static double    g_queueSum         = 0.0;
static Ptr<QueueDisc> g_bottleneckQd;

static void
SampleQueue ()
{
    if (!g_bottleneckQd) return;
    g_queueSum += g_bottleneckQd->GetCurrentSize ().GetValue ();
    ++g_queueSamples;
    Simulator::Schedule (MilliSeconds (1), &SampleQueue);
}

// ---------------------------------------------------------------------------
// ECN mark counter — we tap into the RED queue's drop/mark trace
// ---------------------------------------------------------------------------
static uint64_t g_ecnMarked  = 0;
static uint64_t g_ecnTotal   = 0;

static void
TraceEcnMark (Ptr<const QueueDiscItem>, const char* /* reason */)
{
    ++g_ecnMarked;
}

static void
TraceEnqueue (Ptr<const QueueDiscItem>)
{
    ++g_ecnTotal;
}

// ---------------------------------------------------------------------------
// Flow start/finish time tracking (post-hoc via FlowMonitor end times)
// ---------------------------------------------------------------------------
static std::vector<double> g_flowStartTimes;  // indexed by sender index

// ---------------------------------------------------------------------------
// Build the many-to-one topology
//   Senders(N) ──[1Gbps, 10us]──> Router ──[100Mbps, 100us]──> Receiver
// ---------------------------------------------------------------------------
static Ipv4Address
BuildTopology (const SimParams&      p,
               NodeContainer&        senders,
               Ptr<Node>&            receiver,
               Ptr<Node>&            router,
               ApplicationContainer& sinkApp)
{
    senders.Create (p.nSenders);
    receiver = CreateObject<Node> ();
    router   = CreateObject<Node> ();

    // Access links: sender → router
    PointToPointHelper accessP2p;
    accessP2p.SetDeviceAttribute  ("DataRate", StringValue (p.accessBw));
    accessP2p.SetChannelAttribute ("Delay",    StringValue (p.accessDelay));

    // Bottleneck: router → receiver
    PointToPointHelper bottleneckP2p;
    bottleneckP2p.SetDeviceAttribute  ("DataRate", StringValue (p.bottleneckBw));
    bottleneckP2p.SetChannelAttribute ("Delay",    StringValue (p.bottleneckDelay));

    NetDeviceContainer bottleneckDevs = bottleneckP2p.Install (router, receiver);

    // IP stack on all nodes
    InternetStackHelper stack;
    stack.InstallAll ();

    // RED queue with ECN on the bottleneck egress (router → receiver)
    TrafficControlHelper tch;
    tch.SetRootQueueDisc ("ns3::RedQueueDisc",
                          "LinkBandwidth", StringValue (p.bottleneckBw),
                          "MinTh",         DoubleValue (p.ecnThreshold),
                          "MaxTh",         DoubleValue (p.ecnThreshold),
                          "QW",            DoubleValue (1.0),
                          "UseEcn",        BooleanValue (true));
    QueueDiscContainer qdiscs = tch.Install (bottleneckDevs.Get (0));
    g_bottleneckQd = qdiscs.Get (0);

    // Connect traces
    g_bottleneckQd->TraceConnectWithoutContext ("Mark",    MakeCallback (&TraceEcnMark));
    g_bottleneckQd->TraceConnectWithoutContext ("Enqueue", MakeCallback (&TraceEnqueue));

    // IP addresses
    Ipv4AddressHelper address;
    for (uint32_t i = 0; i < p.nSenders; ++i)
    {
        NetDeviceContainer d = accessP2p.Install (senders.Get (i), router);
        std::ostringstream base;
        base << "10.2." << (i + 1) << ".0";
        address.SetBase (base.str ().c_str (), "255.255.255.0");
        address.Assign (d);
    }

    address.SetBase ("10.1.1.0", "255.255.255.0");
    Ipv4InterfaceContainer bottleneckIf = address.Assign (bottleneckDevs);

    Ipv4GlobalRoutingHelper::PopulateRoutingTables ();

    // Sink at receiver
    const uint16_t port = 9000;
    PacketSinkHelper sink ("ns3::TcpSocketFactory",
                           InetSocketAddress (Ipv4Address::GetAny (), port));
    sinkApp = sink.Install (receiver);
    sinkApp.Start (Seconds (0.0));
    sinkApp.Stop  (Seconds (p.simTime + 0.5));

    return bottleneckIf.GetAddress (1);
}

// ---------------------------------------------------------------------------
// Compute per-sender send rate needed to achieve --loadFraction
//   offered_load = nSenders × perSenderRate  ≤  loadFraction × bottleneckBw
// ---------------------------------------------------------------------------
static uint32_t
SendRateBps (const SimParams& p)
{
    // Parse bottleneck bandwidth (e.g. "100Mbps")
    double bwBps = 100e6; // default 100 Mbps
    std::string bw = p.bottleneckBw;
    if      (bw.find ("Gbps") != std::string::npos) bwBps = std::stod (bw) * 1e9;
    else if (bw.find ("Mbps") != std::string::npos) bwBps = std::stod (bw) * 1e6;
    else if (bw.find ("Kbps") != std::string::npos) bwBps = std::stod (bw) * 1e3;

    double offered = p.loadFraction * bwBps;
    double perSender = offered / p.nSenders;
    return static_cast<uint32_t> (perSender);
}

// ---------------------------------------------------------------------------
// Install sender applications
//   Each sender runs OnOffApplication at the computed rate.
//   For mixed-workload mode: first shortFlowRatio% get 10 KB flows,
//   the remainder get 1 MB flows.
// ---------------------------------------------------------------------------
static void
LaunchSenders (const SimParams&     p,
               const NodeContainer& senders,
               Ipv4Address          rxIp,
               bool                 useSDN,
               const std::string&   congOpsClass)
{
    const uint16_t port     = 9000;
    DataRate accessRate (p.accessBw); // Use the full 1Gbps access rate
    uint32_t rateBps = accessRate.GetBitRate ();
    if (p.mixedWorkload || p.loadFraction < 0.99) 
    {
        rateBps = SendRateBps (p); 
    }
    else 
    {
        DataRate accessRate (p.accessBw); 
        rateBps = accessRate.GetBitRate (); 
    }

    g_flowStartTimes.resize (p.nSenders, 0.0);

    uint32_t baseSizeBytes  = p.flowSizeKB * 1024;
    uint32_t shortSizeBytes = 10  * 1024;   // 10 KB
    uint32_t longSizeBytes  = 1000 * 1024;  // 1 MB

    for (uint32_t i = 0; i < p.nSenders; ++i)
    {
        double startTime = 0.1 + i * 0.0005; // small stagger to avoid sync

        uint32_t flowBytes = baseSizeBytes;
        if (p.mixedWorkload)
        {
            uint32_t shortCount = p.nSenders * p.shortFlowRatio / 100;
            flowBytes = (i < shortCount) ? shortSizeBytes : longSizeBytes;
        }

        g_flowStartTimes[i] = startTime;

        if (flowBytes > 0)
        {
            // Bounded bulk send (models realistic flow sizes)
            BulkSendHelper src ("ns3::TcpSocketFactory",
                                InetSocketAddress (rxIp, port));
            src.SetAttribute ("MaxBytes", UintegerValue (flowBytes));
            ApplicationContainer app = src.Install (senders.Get (i));
            app.Start (Seconds (startTime));
            app.Stop  (Seconds (p.simTime));
        }
        else
        {
            // Unlimited: OnOff at specified rate
            OnOffHelper src ("ns3::TcpSocketFactory",
                             InetSocketAddress (rxIp, port));
            src.SetAttribute ("DataRate",  DataRateValue (DataRate (rateBps)));
            src.SetAttribute ("PacketSize", UintegerValue (1448));
            src.SetAttribute ("OnTime",
                              StringValue ("ns3::ConstantRandomVariable[Constant=1]"));
            src.SetAttribute ("OffTime",
                              StringValue ("ns3::ConstantRandomVariable[Constant=0]"));
            ApplicationContainer app = src.Install (senders.Get (i));
            app.Start (Seconds (startTime));
            app.Stop  (Seconds (p.simTime));
        }

        // Configure SDN priority/deadline attributes after socket is created
        if (!congOpsClass.empty ())
        {
            double rFactor = (i < p.nPriorityFlows) ? p.priorityR : 0.0;

            std::string base = "/NodeList/" + std::to_string (i) +
                               "/$ns3::TcpL4Protocol/SocketList/0/CongestionOps/$" +
                               congOpsClass + "/";

            double cfgTime = startTime + 0.001;

            Simulator::Schedule (Seconds (cfgTime), &Config::Set,
                                 base + "Deadline",
                                 TimeValue (MilliSeconds (p.deadlineMs)));
            Simulator::Schedule (Seconds (cfgTime), &Config::Set,
                                 base + "PriorityFactor",
                                 DoubleValue (rFactor));
        }
        else if (p.mode == "d2tcp")
        {
            std::string base = "/NodeList/" + std::to_string (i) +
                               "/$ns3::TcpL4Protocol/SocketList/0/CongestionOps/$ns3::TcpD2tcp/";
            Simulator::Schedule (Seconds (startTime + 0.001), &Config::Set,
                                 base + "Deadline",
                                 TimeValue (MilliSeconds (p.deadlineMs)));
        }
    }
}

// ---------------------------------------------------------------------------
// Collect all FlowMonitor statistics into SimResults
// ---------------------------------------------------------------------------
static void
CollectStats (const SimParams&    p,
              SimResults&         res,
              FlowMonitorHelper&  fmHelper,
              Ptr<FlowMonitor>    monitor,
              double              simEndTime)
{
    monitor->CheckForLostPackets ();
    Ptr<Ipv4FlowClassifier> classifier =
        DynamicCast<Ipv4FlowClassifier> (fmHelper.GetClassifier ());
    FlowMonitor::FlowStatsContainer stats = monitor->GetFlowStats ();

    // Per-packet delay samples for percentile computation
    std::vector<double> delaySamples;   // ms, per received packet (approx)
    std::vector<double> fctSamples;     // ms, one per flow

    uint64_t totTx = 0, totRx = 0, totLost = 0;
    double   totDelaySum  = 0.0;
    double   totJitterSum = 0.0;
    uint64_t totRxPkts    = 0;
    uint64_t totBytes     = 0;
    uint64_t totCompliantBytes = 0;
    uint32_t missedCount  = 0;
    uint32_t flowIdx = 0;
    
    PerFlowResult pfr;
    pfr.compliantBytes = 0;
    for (auto& kv : stats)
    
    {
        const FlowMonitor::FlowStats& fs = kv.second;
        Ipv4FlowClassifier::FiveTuple ft = classifier->FindFlow (kv.first);

        // Skip reverse (ACK) flows — only count flows TO the receiver
        // Receiver IP is 10.1.1.2 (assigned last)
        bool isSenderFlow = (ft.destinationPort == 9000);
        if (!isSenderFlow) continue;

        totTx   += fs.txPackets;
        totRx   += fs.rxPackets;
        totLost += fs.lostPackets;
        totBytes += fs.rxBytes;

        bool finished = (fs.rxBytes > 0) &&
                        (fs.timeLastRxPacket.GetSeconds () < simEndTime - 0.01);

        double fctMs = -1.0;
        double startSec = fs.timeFirstTxPacket.GetSeconds ();
        if (finished)
        {
            double endSec = fs.timeLastRxPacket.GetSeconds ();
            fctMs = (endSec - startSec) * 1000.0;
            fctSamples.push_back (fctMs);
        }
        
        bool finishedOnTime = (fctMs > 0 && fctMs <= p.deadlineMs);
    
        if (finishedOnTime) {
            totCompliantBytes += fs.rxBytes;
            pfr.compliantBytes = fs.rxBytes;
        } else {
            pfr.compliantBytes = 0;
        }

        bool missed = false;
        if (p.deadlineMs > 0.0)
        {
            if (fctMs < 0.0 || fctMs > p.deadlineMs) // not finished or too slow
            {
                missed = true;
                ++missedCount;
            }
        }

        double flowDelayMs  = 0.0;
        double flowJitterMs = 0.0;
        if (fs.rxPackets > 0)
        {
            flowDelayMs  = fs.delaySum.GetSeconds () / fs.rxPackets * 1000.0;
            totDelaySum += fs.delaySum.GetSeconds ();
            totRxPkts   += fs.rxPackets;

            // Approximate per-packet delay distribution from mean + jitter
            // (FlowMonitor does not give us individual samples, so we use
            //  Gaussian approximation for percentile estimation)
            double sigma = (fs.rxPackets > 1)
                           ? fs.jitterSum.GetSeconds () / (fs.rxPackets - 1) * 1000.0
                           : 0.0;
            flowJitterMs = sigma;
            totJitterSum += fs.jitterSum.GetSeconds ();

            // Synthesise delay samples for percentile estimation
            // Using normal approximation around per-flow mean
            uint32_t sampleCap = (fs.rxPackets < 200u) ? fs.rxPackets : 200u;
            for (uint32_t k = 0; k < sampleCap; ++k)
            {
                double sample = flowDelayMs;
                if (sigma > 0.0)
                {
                    // Simple approximation: use jitter as std-dev
                    // Clamp to [0, 5x mean] to avoid negatives
                    double u = (double)rand () / RAND_MAX;
                    double v = (double)rand () / RAND_MAX;
                    double z = std::sqrt (-2.0 * std::log (u + 1e-12)) *
                               std::cos (2.0 * M_PI * v);
                    sample = std::max (0.0, flowDelayMs + sigma * z);
                }
                delaySamples.push_back (sample);
            }
        }

        pfr.flowId         = flowIdx;
        pfr.fctMs          = fctMs;
        pfr.missedDeadline = missed;
        pfr.throughputMbps = (fs.rxBytes * 8.0) / (simEndTime * 1e6);
        pfr.delayMs        = flowDelayMs;
        pfr.jitterMs       = flowJitterMs;
        pfr.txPkts         = fs.txPackets;
        pfr.rxPkts         = fs.rxPackets;
        pfr.lostPkts       = fs.lostPackets;
        pfr.isPriority     = (flowIdx < p.nPriorityFlows);
        res.flows.push_back (pfr);

        ++flowIdx;
    }

    // Aggregate metrics
    res.txPackets    = totTx;
    res.rxPackets    = totRx;
    res.lostPackets  = totLost;
    res.pdr          = (totTx > 0) ? 100.0 * (double)totRx / totTx : 0.0;
    res.meanDelayMs  = (totRxPkts > 0) ? totDelaySum / totRxPkts * 1000.0 : 0.0;
    res.meanJitterMs = (totRxPkts > 1) ? totJitterSum / (totRxPkts - 1) * 1000.0 : 0.0;

    res.p95DelayMs   = Percentile (delaySamples, 95.0);
    res.p99DelayMs   = Percentile (delaySamples, 99.0);

    res.meanFctMs    = fctSamples.empty () ? 0.0
                       : std::accumulate (fctSamples.begin (), fctSamples.end (), 0.0)
                         / fctSamples.size ();
    res.p95FctMs     = Percentile (fctSamples, 95.0);
    res.p99FctMs     = Percentile (fctSamples, 99.0);

    uint32_t totalFlows = std::max (flowIdx, 1u);
    res.deadlineMissRate = (double)missedCount / totalFlows;

    // Throughput and utilisation
    res.throughputMbps = (totBytes * 8.0) / (simEndTime * 1e6);
    res.deadlineCompliantThroughputMbps = (totCompliantBytes * 8.0) / (simEndTime * 1e6);

    // Parse bottleneck BW for utilisation calculation
    double bwBps = 100e6;
    std::string bw = p.bottleneckBw;
    if      (bw.find ("Gbps") != std::string::npos) bwBps = std::stod (bw) * 1e9;
    else if (bw.find ("Mbps") != std::string::npos) bwBps = std::stod (bw) * 1e6;
    else if (bw.find ("Kbps") != std::string::npos) bwBps = std::stod (bw) * 1e3;
    res.linkUtilisation = res.throughputMbps * 1e6 / bwBps * 100.0;

    // ECN marking fraction
    res.ecnMarkedFraction = (g_ecnTotal > 0)
                            ? (double)g_ecnMarked / g_ecnTotal
                            : 0.0;

    // Time-average queue occupancy
    res.meanQueuePkts = (g_queueSamples > 0)
                        ? g_queueSum / g_queueSamples
                        : 0.0;
}

// ---------------------------------------------------------------------------
// Write one CSV row (creates header on first call)
// ---------------------------------------------------------------------------
static void
AppendCsv (const SimResults& r, const std::string& path, uint32_t ecnThreshold)
{
    bool writeHeader = false;
    {
        std::ifstream chk (path);
        writeHeader = !chk.good ();
    }

    std::ofstream f (path, std::ios::app);
    if (!f.is_open ())
    {
        std::cerr << "[warn] Cannot open " << path << " for writing\n";
        return;
    }

    if (writeHeader)
        f << "protocol,nSenders,deadlineMs,loadFraction,ecnThreshold,mixedWorkload,"
          << "throughputMbps,deadlineCompliantThroughputMbps,linkUtilisation,"
          << "meanDelayMs,p95DelayMs,p99DelayMs,meanJitterMs,"
          << "meanFctMs,p95FctMs,p99FctMs,deadlineMissRate,"
          << "txPackets,rxPackets,lostPackets,pdr,"
          << "ecnMarkedFraction,meanQueuePkts\n";

    f << std::fixed << std::setprecision (4)
      << r.mode              << ","
      << r.nSenders          << ","
      << r.deadlineMs        << ","
      << r.loadFraction      << ","
      << ecnThreshold        << ","
      << (r.mixedWorkload ? 1 : 0) << ","
      << r.throughputMbps    << ","
      << r.deadlineCompliantThroughputMbps << ","
      << r.linkUtilisation   << ","
      << r.meanDelayMs       << ","
      << r.p95DelayMs        << ","
      << r.p99DelayMs        << ","
      << r.meanJitterMs      << ","
      << r.meanFctMs         << ","
      << r.p95FctMs          << ","
      << r.p99FctMs          << ","
      << r.deadlineMissRate  << ","
      << r.txPackets         << ","
      << r.rxPackets         << ","
      << r.lostPackets       << ","
      << r.pdr               << ","
      << r.ecnMarkedFraction << ","
      << r.meanQueuePkts     << "\n";
}

// ---------------------------------------------------------------------------
// Console summary (one line per metric)
// ---------------------------------------------------------------------------
static void
PrintResult (const SimResults& r, const SimParams& p)
{
    std::cout << "\n  [" << r.mode << "]  N=" << r.nSenders
              << "  DL=" << r.deadlineMs << "ms"
              << "  load=" << (int)(r.loadFraction * 100) << "%"
              << "  K="   << p.ecnThreshold << "\n";
    std::cout << "  ----------------------------------------\n";
    std::cout << std::fixed << std::setprecision (2);
    std::cout << "  Throughput        " << r.throughputMbps  << " Mbps"
              << "  (link util " << r.linkUtilisation << "%)\n";
    std::cout << "  Compliant Tp      " << r.deadlineCompliantThroughputMbps << " Mbps (Before Deadline)\n";
    std::cout << std::setprecision (3);
    std::cout << "  Mean Delay        " << r.meanDelayMs   << " ms"
              << "  P95=" << r.p95DelayMs << "  P99=" << r.p99DelayMs << "\n";
    std::cout << "  Mean Jitter       " << r.meanJitterMs  << " ms\n";
    std::cout << "  Mean FCT          " << r.meanFctMs     << " ms"
              << "  P95=" << r.p95FctMs  << "  P99=" << r.p99FctMs  << "\n";
    std::cout << std::setprecision (1);
    std::cout << "  Deadline Misses   " << r.deadlineMissRate * 100.0 << "%\n";
    std::cout << "  PDR               " << r.pdr << "%"
              << "  (lost=" << r.lostPackets << ")\n";
    std::cout << std::setprecision (3);
    std::cout << "  ECN Mark Frac.    " << r.ecnMarkedFraction * 100.0 << "%\n";
    std::cout << "  Mean Queue        " << r.meanQueuePkts << " pkts\n";

    if (p.verbose && !r.flows.empty ())
    {
        std::cout << "\n  Per-flow breakdown:\n";
        std::cout << "  " << std::left
                  << std::setw (8)  << "FlowID"
                  << std::setw (10) << "FCT(ms)"
                  << std::setw (10) << "Missed?"
                  << std::setw (12) << "Delay(ms)"
                  << std::setw (10) << "Lost"
                  << "Priority\n";
        for (const auto& f : r.flows)
        {
            std::cout << "  "
                      << std::setw (8)  << f.flowId
                      << std::setw (10) << (f.fctMs < 0 ? -1.0 : f.fctMs)
                      << std::setw (10) << (f.missedDeadline ? "YES" : "no")
                      << std::setw (12) << f.delayMs
                      << std::setw (10) << f.lostPkts
                      << (f.isPriority ? "PRIORITY" : "standard") << "\n";
        }
    }
    std::cout << "\n";
}

// ---------------------------------------------------------------------------
// Core run function — resets global state, builds topology, runs sim
// ---------------------------------------------------------------------------
static SimResults
RunProtocol (const SimParams& p)
{
    // Reset global ECN / queue counters
    g_ecnMarked   = 0;
    g_ecnTotal    = 0;
    g_queueSamples = 0;
    g_queueSum    = 0.0;
    g_bottleneckQd = nullptr;
    srand (42); // deterministic delay sampling

    // Map mode string to ns-3 TypeId
    std::string protoTypeId;
    std::string congOpsClass;
    bool        useSDN = false;

    std::string m = p.mode;
    std::transform (m.begin (), m.end (), m.begin (), ::tolower);

    if (m == "dctcp")
    {
        protoTypeId  = "ns3::TcpDctcp";
        congOpsClass = "";
    }
    else if (m == "d2tcp")
    {
        protoTypeId  = "ns3::TcpD2tcp";
        congOpsClass = "";
        Config::SetDefault ("ns3::TcpD2tcp::Deadline",
                            TimeValue (MilliSeconds (p.deadlineMs)));
    }
    else if (m == "sdnd2tcp")
    {
        protoTypeId  = "ns3::TcpSdnD2tcp";
        congOpsClass = "ns3::TcpSdnD2tcp";
        useSDN       = true;
    }
    else if (m == "sdnd2tcpmod")
    {
        protoTypeId  = "ns3::TcpSdnD2tcpMod";
        congOpsClass = "ns3::TcpSdnD2tcpMod";
        useSDN       = true;
    }
    else
    {
        NS_FATAL_ERROR ("Unknown mode: " << p.mode
                        << ". Valid: dctcp | d2tcp | sdnd2tcp | sdnd2tcpmod");
    }

    Config::SetDefault ("ns3::TcpL4Protocol::SocketType",
                        TypeIdValue (TypeId::LookupByName (protoTypeId)));
    Config::SetDefault ("ns3::RedQueueDisc::UseEcn", BooleanValue (true));

    // Build topology
    NodeContainer senders;
    Ptr<Node>     receiver, router;
    ApplicationContainer sinkApp;
    Ipv4Address rxIp = BuildTopology (p, senders, receiver, router, sinkApp);

    // Install senders
    LaunchSenders (p, senders, rxIp, useSDN, congOpsClass);

    // FlowMonitor
    FlowMonitorHelper fmHelper;
    Ptr<FlowMonitor>  monitor = fmHelper.InstallAll ();

    // Start queue sampling at t=0.1s (after flows start)
    Simulator::Schedule (Seconds (0.1), &SampleQueue);

    Simulator::Stop (Seconds (p.simTime));
    Simulator::Run  ();

    // Collect results
    SimResults res;
    res.mode         = p.mode;
    res.nSenders     = p.nSenders;
    res.deadlineMs   = p.deadlineMs;
    res.loadFraction = p.loadFraction;
    res.mixedWorkload = p.mixedWorkload;

    CollectStats (p, res, fmHelper, monitor, p.simTime);

    Simulator::Destroy ();
    return res;
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int
main (int argc, char* argv[])
{
    SimParams p;

    CommandLine cmd (__FILE__);
    cmd.AddValue ("mode",           "Protocol: dctcp|d2tcp|sdnd2tcp|sdnd2tcpmod",
                  p.mode);
    cmd.AddValue ("nSenders",       "Number of sender nodes",            p.nSenders);
    cmd.AddValue ("deadline",       "Deadline in ms (0 = none)",         p.deadlineMs);
    cmd.AddValue ("simTime",        "Simulation duration (s)",           p.simTime);
    cmd.AddValue ("bottleneckBw",   "Bottleneck link bandwidth",         p.bottleneckBw);
    cmd.AddValue ("accessBw",       "Access link bandwidth",             p.accessBw);
    cmd.AddValue ("accessDelay",    "Access link one-way delay",         p.accessDelay);
    cmd.AddValue ("bottleneckDelay","Bottleneck link one-way delay",     p.bottleneckDelay);
    cmd.AddValue ("loadFraction",   "Offered load / bottleneck BW",      p.loadFraction);
    cmd.AddValue ("flowSizeKB",     "Per-flow data (KB, 0=unlimited)",   p.flowSizeKB);
    cmd.AddValue ("mixedWorkload",  "Mix short(10KB) and long(1MB) flows",p.mixedWorkload);
    cmd.AddValue ("shortFlowRatio", "% of senders as short flows",       p.shortFlowRatio);
    cmd.AddValue ("ecnThreshold",   "RED ECN threshold K (packets)",     p.ecnThreshold);
    cmd.AddValue ("nPriorityFlows", "SDN priority-flow count",           p.nPriorityFlows);
    cmd.AddValue ("priorityR",      "SDN r-factor for priority flows",   p.priorityR);
    cmd.AddValue ("csvOut",         "CSV file to append one result row", p.csvOut);
    cmd.AddValue ("verbose",        "Print per-flow table",              p.verbose);
    cmd.Parse (argc, argv);

    SimResults r = RunProtocol (p);
    PrintResult (r, p);

    if (!p.csvOut.empty ())
        AppendCsv (r, p.csvOut, p.ecnThreshold);

    return 0;
}
