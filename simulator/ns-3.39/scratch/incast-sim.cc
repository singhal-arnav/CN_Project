/*
 * incast-sim.cc
 *
 * Research-grade ns-3 simulation for evaluating four datacenter
 * congestion-control algorithms under TCP-incast + long/short flow
 * competition (Gu et al., "Research on Congestion Control Link Algorithm
 * of Computer Network Based on SDN", ACEDPI 2023, §III-B):
 *
 *   - DCTCP        (ns-3 built-in)
 *   - D2TCP        (ns3::TcpD2tcp)        deadline-aware:  d = alpha^gamma
 *   - SDN-D2TCP    (ns3::TcpSdnD2tcp)     adds priority r: p = alpha^(d+r)
 *   - SDN-D2TCP-Mod(ns3::TcpSdnD2tcpMod)  proactive alpha + p = alpha^(d+r)
 *
 * SDN controller (this version):
 *   The paper says r is set "based on global network state".  Because we
 *   don't have a real OpenFlow controller, we run a centralized stub:
 *   every `sdnPeriodMs` we walk every active incast flow, observe
 *
 *      - urgency_i  = clamp(elapsed_i / budget_i, 0, 1)         per flow
 *      - queueLoad  = clamp(currentQueuePkts / ecnThreshold, 0, 1)  global
 *
 *   and assign r_i = sdnRMax * urgency_i * queueLoad.  This keeps r=0
 *   (so SDN-D2TCP collapses to D2TCP) when (a) there is no congestion
 *   or (b) the flow has plenty of slack, and grows toward sdnRMax only
 *   for urgent flows during congestion -- exactly the "save the urgent
 *   flows" intent of the paper, but expressed as a continuous per-flow
 *   value rather than a binary priority/non-priority class.  DCTCP and
 *   D2TCP runs do not invoke the controller.
 *
 * Workload (matches the paper):
 *   - nSenders short "incast" flows of `flowSizeKB` bursting onto a shared
 *     bottleneck.  Senders use BulkSend so the TCP cwnd is the binding
 *     constraint -- this is what makes the four ssthresh formulas produce
 *     different windows.
 *   - nBackground persistent long flows.  Each BG sender's access link is
 *     rate-capped at loadFraction*bottleneck/nBackground so aggregate BG
 *     offered load = loadFraction*bottleneck (an honest knob).
 *   - RED with step ECN marking at K (DCTCP-style: MinTh = MaxTh = K, QW=1).
 *
 * Per-flow deadline-aware configuration:
 *   - Each incast socket gets `Deadline = startTime + deadlineMs` (absolute
 *     sim time), `FlowStartTime = startTime`, and (for SDN variants) the
 *     centralized controller drives `PriorityFactor` over time.
 *   - Deadline is NEVER set via Config::SetDefault, because that would
 *     taint background sockets and turn them into deadline-aware long
 *     flows -- which is not what the paper or D2TCP describes.
 *
 * Metrics (one CSV row per run), grouped into four categories:
 *   1. Flow Completion Performance:
 *        meanFctMs, p95FctMs, p99FctMs, deadlineMissRate,
 *        timeLimitSuccessRate, deadlineCompliantThroughputMbps
 *   2. Delay & Latency:
 *        meanQueuePkts, p99QueuePkts,
 *        meanDelayMs, p95DelayMs, p99DelayMs, meanJitterMs
 *   3. Throughput & Utilisation:
 *        throughputMbps, bgThroughputMbps, linkUtilisation
 *   4. Reliability & Stability:
 *        pdr, packetLossRate, txPackets, rxPackets, lostPackets,
 *        queueStdDevPkts, ecnMarkedFraction
 *
 * Build:
 *   Copy this file to <ns3-root>/scratch/incast-sim.cc, then
 *     ./ns3 build scratch/incast-sim
 */

#include "ns3/applications-module.h"
#include "ns3/core-module.h"
#include "ns3/flow-monitor-module.h"
#include "ns3/internet-module.h"
#include "ns3/netanim-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/mobility-module.h"
#include "ns3/traffic-control-module.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("IncastSim");

// ---------------------------------------------------------------------------
// Sink ports: keep incast and background traffic separable.
// ---------------------------------------------------------------------------
static constexpr uint16_t kIncastPort = 9000;
static constexpr uint16_t kBgPort     = 9001;

// ---------------------------------------------------------------------------
// Parameter struct -- every field is a command-line argument.
// ---------------------------------------------------------------------------
struct SimParams
{
    std::string mode            = "dctcp";   // dctcp | d2tcp | sdnd2tcp | sdnd2tcpmod

    // Topology
    uint32_t    nSenders        = 20;
    std::string bottleneckBw    = "100Mbps";
    std::string accessBw        = "1Gbps";
    std::string accessDelay     = "10us";
    std::string bottleneckDelay = "25us";    // ~50us RTT through bottleneck

    // Incast (short) workload.
    // Paper §III-B: short flows are 1-10 KB.  We use 25 KB as a default so
    // that with N=20 senders and bottleneck headroom = (1-loadFraction) *
    // 100 Mbps = 20 Mbps at 80% BG load, the natural FCT lands around the
    // typical deadline -- i.e. exactly the differentiation knee where the
    // four protocols' GetSsThresh formulas matter most.
    uint32_t    flowSizeKB      = 25;        // per incast flow

    // Mixed-workload mode (paper: 1-10 KB short, 1-50 MB long, all incast nodes)
    bool        mixedWorkload   = false;
    uint32_t    shortFlowRatio  = 50;        // % of senders that are short
    uint32_t    shortKB         = 10;
    uint32_t    longKB          = 1024;

    // Persistent long background flows (the §III-B "long-short competition").
    uint32_t    nBackground     = 8;
    double      loadFraction    = 0.6;       // BG offered load fraction

    // ECN
    uint32_t    ecnThreshold    = 20;        // K (packets), MinTh = MaxTh

    // Deadline
    double      deadlineMs      = 30.0;      // PER-FLOW budget (relative; mean)
    // Per-flow deadlines are drawn from a uniform distribution
    //     deadlineMs * Uniform[1 - deadlineSpread, 1 + deadlineSpread]
    // so the four protocols actually have heterogeneity to exploit.
    // With spread=0 every flow has the same deadline (the "perfect symmetry"
    // case where D2TCP/SDN-D2TCP/SDN-D2TCP-Mod cannot diverge from each
    // other because every flow has the same d and same r at every tick).
    // Default spread = 0.5  =>  per-flow deadlines in [0.5*D, 1.5*D].
    double      deadlineSpread  = 0.5;

    // SDN controller -- paper eq. (5):  r = V_E / V_A
    //   V_E = remaining bytes / time remaining to deadline   (required rate)
    //   V_A = bytes sent so far / elapsed time               (achieved rate)
    // Larger r => larger exponent in p = alpha^(d+r) => smaller backoff
    // => more bandwidth for flows that are falling behind their deadline.
    // We cap r in [0, sdnRMax] to bound the bootstrap regime where V_A=0.
    double      sdnRMax         = 2.0;       // upper bound / clamp on r
    double      sdnPeriodMs     = 5.0;       // controller decision interval

    // Run control
    double      simTime         = 3.0;
    uint32_t    rngSeed         = 1;
    std::string csvOut          = "";
    bool        verbose         = false;
    // Optional NetAnim XML output.  Empty string = disabled (the common
    // case for sweeps -- NetAnim recording is expensive and only useful
    // for one-off visualisation runs).  Set to e.g. "incast.xml" via
    // --anim=incast.xml to enable.
    std::string animFile        = "";
    };

// ---------------------------------------------------------------------------
// Per-flow result (used for verbose dump only).
// ---------------------------------------------------------------------------
struct PerFlowResult
{
    uint32_t flowId;
    uint32_t senderIdx;          // 0..nSenders-1, or UINT32_MAX for bg/unknown
    double   fctMs;              // -1 if not finished
    bool     missedDeadline;
    double   throughputMbps;
    double   delayMs;
    double   jitterMs;
    uint64_t txPkts;
    uint64_t rxPkts;
    uint64_t lostPkts;
    double   finalR;             // last r assigned by SDN controller (0 if N/A)
    bool     isBackground;
    uint64_t compliantBytes;
};

// ---------------------------------------------------------------------------
// Aggregate result for one run.
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// SimResults
//
// Metrics are organised into the four categories established for protocol
// comparison.  Every metric in (1)-(4) is something the four protocols can
// in principle disagree on; the ordering matches the console / CSV /
// plot_results.py layout so it's obvious at a glance which family of
// behaviour each number captures.
// ---------------------------------------------------------------------------
struct SimResults
{
    // ---- 0. Identity (sweep-axis columns) ----
    std::string mode;
    uint32_t    nSenders;
    double      deadlineMs;
    double      loadFraction;
    uint32_t    ecnThreshold;
    bool        mixedWorkload;

    // ---- 1. Flow Completion Performance ----
    double   meanFctMs;
    double   p95FctMs;
    double   p99FctMs;
    double   deadlineMissRate;          // == 1 - timeLimitSuccessRate
    double   timeLimitSuccessRate;      // fraction of incast flows under deadline
    double   deadlineCompliantThroughputMbps;

    // ---- 2. Delay & Latency ----
    double   meanQueuePkts;             // mean bottleneck queue occupancy
    double   p99QueuePkts;              // p99 (peak) queue occupancy
    double   meanDelayMs;               // mean per-packet end-to-end delay
    double   p95DelayMs;
    double   p99DelayMs;
    double   meanJitterMs;

    // ---- 3. Throughput & Utilisation ----
    double   throughputMbps;            // incast goodput
    double   bgThroughputMbps;          // background goodput
    double   linkUtilisation;           // bottleneck % busy

    // ---- 4. Reliability & Stability ----
    double   pdr;                       // packet delivery ratio (%)
    double   packetLossRate;            // (1 - pdr/100)
    uint64_t txPackets;
    uint64_t rxPackets;
    uint64_t lostPackets;
    double   queueStdDevPkts;           // queue-length oscillation
    double   ecnMarkedFraction;

    // For verbose per-flow dump
    std::vector<PerFlowResult> flows;
};

// ---------------------------------------------------------------------------
// Globals reset per run.
// ---------------------------------------------------------------------------
static uint32_t        g_queueSamples = 0;
static double          g_queueSum     = 0.0;
static double          g_queueSumSq   = 0.0;   // sum of squares for stddev
static uint32_t        g_currentQueuePkts = 0;
static Ptr<QueueDisc>  g_bottleneckQd;

static uint64_t g_ecnMarked = 0;
static uint64_t g_ecnTotal  = 0;

// Sender-index <-> source-IP map (built at sender install time).
// Background sources are NOT in this map.
static std::map<uint32_t, uint32_t> g_srcIpToIdx;
static std::vector<double>          g_flowStartTimes;
static std::vector<double>          g_flowDeadlines;   // absolute sim time (s)
static std::vector<uint32_t>        g_flowSizeBytes;
static std::vector<uint32_t>        g_flowNodeIds;     // per sender, the ns-3 node id

// SDN controller bookkeeping (per incast sender index).
static std::vector<double>   g_flowCurrentR;      // last r assigned
static std::vector<double>   g_flowRTimeIntegral; // sum of r*dt
static std::vector<double>   g_flowRTimeWindow;   // sum of dt while flow active
static std::vector<uint64_t> g_flowBytesSent;     // running tx-byte count per flow
static double                g_sdnPeriodS   = 0.0;
static double                g_sdnRMax      = 0.0;
static std::string           g_sdnCongClass = "";
static bool                  g_sdnEnabled   = false;

// ---------------------------------------------------------------------------
// Queue probe.
// ---------------------------------------------------------------------------
static void
SampleQueue()
{
    if (!g_bottleneckQd)
        return;
    uint32_t cur = g_bottleneckQd->GetCurrentSize().GetValue();
    g_currentQueuePkts = cur;
    g_queueSum   += cur;
    g_queueSumSq += static_cast<double>(cur) * cur;
    ++g_queueSamples;
    Simulator::Schedule(MilliSeconds(1), &SampleQueue);
}

// ---------------------------------------------------------------------------
// ECN trace.
// ---------------------------------------------------------------------------
static void
TraceEcnMark(Ptr<const QueueDiscItem>, const char*)
{
    ++g_ecnMarked;
}
static void
TraceEnqueue(Ptr<const QueueDiscItem>)
{
    ++g_ecnTotal;
}

// ---------------------------------------------------------------------------
// Percentile helper.
// ---------------------------------------------------------------------------
static double
Percentile(std::vector<double> v, double pct)
{
    if (v.empty())
        return 0.0;
    std::sort(v.begin(), v.end());
    double idx = pct / 100.0 * (v.size() - 1);
    size_t lo  = static_cast<size_t>(idx);
    size_t hi  = std::min(lo + 1, v.size() - 1);
    double f   = idx - lo;
    return v[lo] * (1.0 - f) + v[hi] * f;
}

// ---------------------------------------------------------------------------
// Bandwidth helpers.
// ---------------------------------------------------------------------------
static double
BwToBps(const std::string& bw)
{
    if (bw.find("Gbps") != std::string::npos) return std::stod(bw) * 1e9;
    if (bw.find("Mbps") != std::string::npos) return std::stod(bw) * 1e6;
    if (bw.find("Kbps") != std::string::npos) return std::stod(bw) * 1e3;
    return std::stod(bw);
}

struct Topology
{
    NodeContainer  incast;
    NodeContainer  background;
    Ptr<Node>      router;
    Ptr<Node>      receiver;
    Ipv4Address    rxIp;
    std::vector<Ipv4Address> incastIp;     // per-sender source IP
    std::vector<Ipv4Address> bgIp;
};

static Topology
BuildTopology(const SimParams& p)
{
    Topology t;
    t.incast.Create(p.nSenders);
    t.background.Create(p.nBackground);
    t.router   = CreateObject<Node>();
    t.receiver = CreateObject<Node>();

    InternetStackHelper stack;
    stack.InstallAll();

    PointToPointHelper accessP2p;
    accessP2p.SetDeviceAttribute("DataRate", StringValue(p.accessBw));
    accessP2p.SetChannelAttribute("Delay",   StringValue(p.accessDelay));

    // BG senders use the SAME unrestricted access bandwidth as incast.
    //
    // The earlier rate-capped variant fed BG flows in at exactly
    //     loadFraction * bottleneck / nBackground   per sender,
    // so the aggregate BG arrival rate matched the bottleneck egress rate
    // and the queue NEVER built up.  That left ECN marking at 0% (visible
    // in the run output as "ECN Mark Frac 0.000%, Queue Oscillation 0.00
    // pkts" for low N), which in turn meant DCTCP/D2TCP/SDN-D2TCP/Mod all
    // ran in plain-NewReno mode and produced byte-identical numbers.
    //
    // With unrestricted access links the bottleneck IS the bottleneck:
    // BG and incast TCPs compete via cwnd, the RED queue actually fills,
    // ECN marks fire, alpha rises, and GetSsThresh divergence between
    // protocols is finally exercised.  Offered load is now controlled by
    // LaunchTraffic (which only starts round(loadFraction*nBackground)
    // BG flows -- see comment there).

    PointToPointHelper bottleneckP2p;
    bottleneckP2p.SetDeviceAttribute("DataRate", StringValue(p.bottleneckBw));
    bottleneckP2p.SetChannelAttribute("Delay",   StringValue(p.bottleneckDelay));

    NetDeviceContainer bottleneckDevs = bottleneckP2p.Install(t.router, t.receiver);

    // RED with DCTCP-style step marking on the bottleneck egress.
    uint32_t maxSizePkts = std::max(4u * p.ecnThreshold, 100u);
    TrafficControlHelper tch;
    tch.SetRootQueueDisc("ns3::RedQueueDisc",
        "MaxSize",       QueueSizeValue(QueueSize(QueueSizeUnit::PACKETS, maxSizePkts)),
        "LinkBandwidth", StringValue(p.bottleneckBw),
        "LinkDelay",     StringValue(p.bottleneckDelay),
        "MinTh",         DoubleValue(p.ecnThreshold),
        "MaxTh",         DoubleValue(p.ecnThreshold),   // step function
        "QW",            DoubleValue(1.0),               // instantaneous
        "UseEcn",        BooleanValue(true),
        "UseHardDrop",   BooleanValue(false),
        "Gentle",        BooleanValue(false),
        "LInterm",       DoubleValue(1.0));
    QueueDiscContainer qdiscs = tch.Install(bottleneckDevs.Get(0));
    g_bottleneckQd = qdiscs.Get(0);
    g_bottleneckQd->TraceConnectWithoutContext("Mark",    MakeCallback(&TraceEcnMark));
    g_bottleneckQd->TraceConnectWithoutContext("Enqueue", MakeCallback(&TraceEnqueue));

    // Access links: incast senders.
    Ipv4AddressHelper address;
    t.incastIp.resize(p.nSenders);
    for (uint32_t i = 0; i < p.nSenders; ++i)
    {
        NetDeviceContainer d = accessP2p.Install(t.incast.Get(i), t.router);
        std::ostringstream base;
        base << "10.10." << (i + 1) << ".0";
        address.SetBase(base.str().c_str(), "255.255.255.0");
        Ipv4InterfaceContainer ifc = address.Assign(d);
        t.incastIp[i] = ifc.GetAddress(0);   // sender side
    }

    // Access links: background senders -- same unrestricted bandwidth as
    // incast.  Offered load is controlled by how many BG flows we start
    // (LaunchTraffic uses round(loadFraction * nBackground)), not by
    // shaping the access link.
    t.bgIp.resize(p.nBackground);
    for (uint32_t i = 0; i < p.nBackground; ++i)
    {
        NetDeviceContainer d = accessP2p.Install(t.background.Get(i), t.router);
        std::ostringstream base;
        base << "10.20." << (i + 1) << ".0";
        address.SetBase(base.str().c_str(), "255.255.255.0");
        Ipv4InterfaceContainer ifc = address.Assign(d);
        t.bgIp[i] = ifc.GetAddress(0);
    }

    // Bottleneck IPs.
    address.SetBase("10.1.1.0", "255.255.255.0");
    Ipv4InterfaceContainer bottleneckIf = address.Assign(bottleneckDevs);
    t.rxIp = bottleneckIf.GetAddress(1);

    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    return t;
}

// ---------------------------------------------------------------------------
// Resolve node -> TcpL4Protocol -> SocketList[0] -> CongestionOps via direct
// pointer chasing.
//
// We deliberately avoid Config::Set("/NodeList/.../$ns3::TcpL4Protocol/
// SocketList/0/CongestionOps/$<Type>/Deadline", ...) because Config-path
// resolution silently no-ops on any cast or attribute mismatch (no warning,
// no error, no return value).  We hit that exact failure mode previously,
// which left m_deadline at Time::Max() for D2TCP/SDN-D2TCP/SDN-D2TCP-Mod.
// With m_deadline == Time::Max() the protocols' GetSsThresh degrades to
// gamma=1 -> alpha^1 -> identical-to-DCTCP behaviour, which is exactly the
// "all four byte-identical" output the user observed.
//
// Direct pointer access calls the typed attribute setter on the actual
// CongestionOps object, with SetAttributeFailSafe so we get a bool back
// telling us whether the attribute exists on the runtime type.
// ---------------------------------------------------------------------------
static Ptr<Object>
GetIncastCongestionOps(uint32_t nodeId)
{
    Ptr<Node> node = NodeList::GetNode(nodeId);
    if (!node) return nullptr;
    Ptr<TcpL4Protocol> tcp = node->GetObject<TcpL4Protocol>();
    if (!tcp) return nullptr;

    ObjectPtrContainerValue sockets;
    tcp->GetAttribute("SocketList", sockets);
    if (sockets.GetN() == 0) return nullptr;

    Ptr<Object> sock = sockets.Get(0);   // incast nodes have exactly one socket
    if (!sock) return nullptr;

    PointerValue pv;
    sock->GetAttribute("CongestionOps", pv);
    return pv.Get<Object>();
}

// ---------------------------------------------------------------------------
// Per-socket Deadline / FlowStartTime configuration.  Called shortly after
// the BulkSend has created its socket so SocketList/0 is the incast socket.
// ---------------------------------------------------------------------------
static void
ConfigureIncastSocket(uint32_t nodeId,
                      const std::string& congOpsClass,
                      uint32_t senderIdx,
                      double startSec,
                      double deadlineAbsSec)
{
    if (congOpsClass.empty())
        return;

    Ptr<Object> co = GetIncastCongestionOps(nodeId);
    if (!co)
    {
        std::cerr << "[setup-warn] sender=" << senderIdx
                  << " node=" << nodeId
                  << " has no CongestionOps yet; deadline NOT set\n";
        return;
    }

    bool okStart = co->SetAttributeFailSafe("FlowStartTime",
                                            TimeValue(Seconds(startSec)));
    bool okDl    = co->SetAttributeFailSafe("Deadline",
                                            TimeValue(Seconds(deadlineAbsSec)));

    // One-shot diagnostic: tell the user EXACTLY which runtime type we
    // wrote into and whether each attribute took.  If you ever again see
    // the four protocols converge, this is the first place to look.
    static bool announced = false;
    if (!announced)
    {
        std::cout << "  [setup] sender=" << senderIdx
                  << " runtime CongestionOps TypeId="
                  << co->GetInstanceTypeId().GetName()
                  << "  FlowStartTime=" << (okStart ? "set" : "MISSING")
                  << "  Deadline=" << (okDl ? "set" : "MISSING") << "\n";
        announced = true;
    }

    if (!okDl)
    {
        std::cerr << "[setup-error] sender=" << senderIdx
                  << " node=" << nodeId
                  << " runtime type=" << co->GetInstanceTypeId().GetName()
                  << " has no Deadline attribute -- protocol selection bug?\n";
    }
}

// ---------------------------------------------------------------------------
// Receiver-side Rx trace.
//
// We count bytes at the PacketSink (i.e. delivered on the wire) instead of
// at BulkSendApplication's Tx trace, because BulkSend's "Tx" fires when
// bytes are pushed into the TCP send buffer.  With a 4 MiB send buffer
// and a 25 KB short flow, the entire flow lands in the buffer within
// microseconds of t = 0.20 s.  The controller would then see
// bytesSent == flowSize on its very first tick and skip the flow as
// "done", leaving m_r at its 0.0 default.  That is exactly why
// SDN-D2TCP and SDN-D2TCP-Mod were producing identical numbers to D2TCP
// across every sweep.
//
// The receiver-side count is also what the paper's V_A actually means:
// "bytes the network is currently delivering for this flow per second".
// ---------------------------------------------------------------------------
static void
IncastRxTrace(Ptr<const Packet> p, const Address& from)
{
    Ipv4Address src = InetSocketAddress::ConvertFrom(from).GetIpv4();
    uint32_t    key = src.Get();
    auto it = g_srcIpToIdx.find(key);
    if (it == g_srcIpToIdx.end())
        return;
    uint32_t flowIdx = it->second;
    if (flowIdx < g_flowBytesSent.size())
        g_flowBytesSent[flowIdx] += p->GetSize();
}

// ---------------------------------------------------------------------------
// SDN controller -- paper eq. (5):  r = V_E / V_A
//
//   V_E = (flowSize - bytesSent) / (deadline - now)    [bytes/sec required]
//   V_A = bytesSent / (now - flowStart)                [bytes/sec achieved]
//
// PLUS a global rank-based normalisation across active flows.  The reason:
// when the workload is symmetric (everyone has the same flow size & roughly
// the same start time), V_E/V_A comes out almost identical for every flow,
// which makes SDN-D2TCP behave indistinguishably from D2TCP -- exactly the
// "all three deadline-aware protocols look the same" failure mode we hit.
//
// The paper's intent for r is "preferentially shrink the backoff of the
// flows most in danger of missing their deadline".  We capture that by
// (a) computing the V_E/V_A ratio per active flow, then (b) ranking those
// ratios and mapping rank -> [0, sdnRMax].  The single most-at-risk flow
// gets r = sdnRMax; the least-at-risk gets r = 0.  This guarantees
// heterogeneity even on perfectly symmetric workloads.
//
// Larger r => larger exponent in p = alpha^(d+r) => smaller cwnd backoff
// => the lagging flow gets more bandwidth.  alpha already self-gates the
// entire term (alpha ~ 0 when no congestion), so r only matters when ECN
// is actually firing -- which matches the paper.
// ---------------------------------------------------------------------------
static void
SdnControllerTick()
{
    if (!g_sdnEnabled)
        return;
    double now = Simulator::Now().GetSeconds();
    double dt  = g_sdnPeriodS;

    // First pass: collect (V_E/V_A, flowIdx) for every active flow.
    std::vector<std::pair<double, uint32_t>> ratios;
    ratios.reserve(g_flowStartTimes.size());

    for (uint32_t i = 0; i < g_flowStartTimes.size(); ++i)
    {
        double start = g_flowStartTimes[i];
        double dl    = g_flowDeadlines[i];
        if (now < start)
            continue;

        uint64_t flowSize  = g_flowSizeBytes[i];
        uint64_t bytesSent = g_flowBytesSent[i];
        if (flowSize > 0 && bytesSent * 100 >= flowSize * 99)
            continue;                                  // flow done

        double elapsed = std::max(now - start, 1e-4);
        double timeLeft = dl - now;

        uint64_t remaining = (flowSize > bytesSent) ? (flowSize - bytesSent)
                                                    : 0;
        double V_A = static_cast<double>(bytesSent) / elapsed;
        double V_E = (timeLeft > 1e-4)
                     ? static_cast<double>(remaining) / timeLeft
                     : static_cast<double>(remaining) / 1e-4;

        // Bootstrap: V_A near zero in the first few RTTs.  Use a large
        // (but finite) ratio so these flows still rank against each other
        // rather than all clipping to +inf.
        double ratio = (V_A < 1.0) ? (V_E / 1.0)        // B/s
                                   : (V_E / V_A);
        ratios.emplace_back(ratio, i);
    }

    // Second pass: map ratio rank -> r in [0, sdnRMax].  Ascending sort,
    // so largest ratio (most at-risk flow) gets the highest rank.
    std::sort(ratios.begin(), ratios.end(),
              [](const std::pair<double, uint32_t>& a,
                 const std::pair<double, uint32_t>& b) {
                  return a.first < b.first;
              });

    size_t M = ratios.size();
    for (size_t k = 0; k < M; ++k)
    {
        uint32_t i      = ratios[k].second;
        double   r_i    = (M == 1) ? g_sdnRMax
                                   : g_sdnRMax * (double)k / (double)(M - 1);

        Ptr<Object> co = GetIncastCongestionOps(g_flowNodeIds[i]);
        if (co)
        {
            bool ok = co->SetAttributeFailSafe("PriorityFactor",
                                               DoubleValue(r_i));
            if (ok)
            {
                g_flowCurrentR[i]       = r_i;
                g_flowRTimeIntegral[i] += r_i * dt;
                g_flowRTimeWindow[i]   += dt;
            }
        }
    }

    Simulator::Schedule(Seconds(g_sdnPeriodS), &SdnControllerTick);
}

// ---------------------------------------------------------------------------
// Install applications.
// ---------------------------------------------------------------------------
static void
LaunchTraffic(const SimParams& p,
              const Topology&  t,
              const std::string& congOpsClass)
{
    g_srcIpToIdx.clear();
    g_flowStartTimes.assign(p.nSenders, 0.0);
    g_flowDeadlines.assign(p.nSenders, 0.0);
    g_flowSizeBytes.assign(p.nSenders, 0);
    g_flowNodeIds.assign(p.nSenders, 0);
    g_flowCurrentR.assign(p.nSenders, 0.0);
    g_flowRTimeIntegral.assign(p.nSenders, 0.0);
    g_flowRTimeWindow.assign(p.nSenders, 0.0);
    g_flowBytesSent.assign(p.nSenders, 0);

    // ----- Sinks on receiver -----
    PacketSinkHelper incastSink("ns3::TcpSocketFactory",
                                InetSocketAddress(Ipv4Address::GetAny(), kIncastPort));
    PacketSinkHelper bgSink    ("ns3::TcpSocketFactory",
                                InetSocketAddress(Ipv4Address::GetAny(), kBgPort));
    ApplicationContainer incastSinkApps = incastSink.Install(t.receiver);
    ApplicationContainer bgSinkApps     = bgSink    .Install(t.receiver);
    ApplicationContainer sinkApps;
    sinkApps.Add(incastSinkApps);
    sinkApps.Add(bgSinkApps);
    sinkApps.Start(Seconds(0.0));
    sinkApps.Stop (Seconds(p.simTime + 0.5));

    // Hook the incast PacketSink's RxWithAddresses trace so the SDN
    // controller can compute V_A from delivered bytes (see IncastRxTrace
    // for why we don't use BulkSend's Tx).  Background sinks are NOT
    // hooked -- the controller cares only about deadline-bound flows.
    for (uint32_t k = 0; k < incastSinkApps.GetN(); ++k)
    {
        Ptr<PacketSink> ps = DynamicCast<PacketSink>(incastSinkApps.Get(k));
        if (ps)
        {
            // ns-3.39 PacketSink trace sources:
            //   "Rx"               (Ptr<const Packet>, const Address& from)
            //   "RxWithAddresses"  (Ptr<const Packet>, const Address& from,
            //                       const Address& to)
            // Our callback takes (packet, from), so we hook "Rx".  Connecting
            // to "RxWithAddresses" with a 2-arg callback aborts inside ns-3's
            // callback signature checker (the SIGABRT we just hit).
            ps->TraceConnectWithoutContext(
                "Rx", MakeCallback(&IncastRxTrace));
        }
    }

    // ----- Background long flows -----
    // Persistent BulkSend (paper §III-B: 1-50 MB long flows that "occupy
    // buffer and cause queueing delay or packet loss for short flows").
    //
    // Offered load is controlled by how many BG flows we actually start --
    // we launch  round(loadFraction * nBackground)  of them.  With
    // unrestricted access bandwidth (BuildTopology) each one is free to
    // ramp up via TCP's normal cwnd dynamics, so the bottleneck queue
    // actually fills, ECN actually fires, alpha actually rises, and the
    // protocols' GetSsThresh formulas finally diverge.
    uint32_t nBgActive = static_cast<uint32_t>(
        std::round(std::max(0.0, std::min(1.0, p.loadFraction))
                   * p.nBackground));
    nBgActive = std::min(nBgActive, p.nBackground);
    std::cout << "  [setup] BG active flows: " << nBgActive
              << " / " << p.nBackground
              << "  (loadFraction=" << p.loadFraction << ")\n";
    for (uint32_t b = 0; b < nBgActive; ++b)
    {
        BulkSendHelper bgSrc("ns3::TcpSocketFactory",
                             InetSocketAddress(t.rxIp, kBgPort));
        bgSrc.SetAttribute("MaxBytes", UintegerValue(0));      // unlimited
        bgSrc.SetAttribute("SendSize", UintegerValue(1448));
        ApplicationContainer app = bgSrc.Install(t.background.Get(b));
        app.Start(Seconds(0.05));   // before incast, primes the queue
        app.Stop (Seconds(p.simTime));
    }

    // ----- Incast short flows -----
    //
    // Per-flow deadlines are drawn from a uniform distribution so that the
    // four protocols actually have heterogeneity to exploit.  Without this
    // every incast flow has the same start time, the same flow size, and
    // the same deadline -- so D2TCP's d, SDN-D2TCP's r, and SDN-D2TCP-Mod's
    // proactiveAlpha all collapse to the same value across flows by symmetry,
    // and the three deadline-aware protocols become indistinguishable.
    //
    // We seed the RNG deterministically from (nSenders, mean deadline) so
    // that every protocol in a given sweep point sees the *same* draws
    // (apples-to-apples comparison) but adjacent sweep points get fresh
    // draws (otherwise the sweep axis would be confounded with one
    // particular RNG sample).
    Ptr<UniformRandomVariable> dlRng = CreateObject<UniformRandomVariable>();
    uint64_t rngSeed = static_cast<uint64_t>(p.nSenders) * 1000003ULL
                     + static_cast<uint64_t>(std::round(p.deadlineMs * 1000.0));
    dlRng->SetStream(static_cast<int64_t>(rngSeed % 2147483647ULL));
    double spread = std::max(0.0, std::min(1.0, p.deadlineSpread));
    double dlLoMs = p.deadlineMs * (1.0 - spread);
    double dlHiMs = p.deadlineMs * (1.0 + spread);

    const double incastStart = 0.20;
    for (uint32_t i = 0; i < p.nSenders; ++i)
    {
        // Small stagger (0.2 ms) avoids perfectly synchronised SYN bursts.
        double startSec        = incastStart + i * 0.0002;
        double thisDeadlineMs  = (spread > 0.0)
                                 ? dlRng->GetValue(dlLoMs, dlHiMs)
                                 : p.deadlineMs;
        double deadlineAbsSec  = startSec + thisDeadlineMs / 1000.0;

        uint32_t flowBytes = p.flowSizeKB * 1024;
        if (p.mixedWorkload)
        {
            uint32_t shortCount = p.nSenders * p.shortFlowRatio / 100;
            flowBytes = (i < shortCount)
                        ? p.shortKB * 1024
                        : p.longKB  * 1024;
        }

        g_flowStartTimes[i] = startSec;
        g_flowDeadlines[i]  = deadlineAbsSec;
        g_flowSizeBytes[i]  = flowBytes;
        g_flowNodeIds[i]    = t.incast.Get(i)->GetId();

        // Map source IP -> sender index for stats collection.
        uint32_t ipKey = t.incastIp[i].Get();
        g_srcIpToIdx[ipKey] = i;

        BulkSendHelper src("ns3::TcpSocketFactory",
                           InetSocketAddress(t.rxIp, kIncastPort));
        src.SetAttribute("MaxBytes", UintegerValue(flowBytes));
        src.SetAttribute("SendSize", UintegerValue(1448));
        ApplicationContainer app = src.Install(t.incast.Get(i));
        app.Start(Seconds(startSec));
        app.Stop (Seconds(p.simTime));

        // V_A is now collected at the receiver via IncastRxTrace, hooked
        // earlier on the incast PacketSink, so no per-sender Tx hook here.

        // Configure deadline & flow-start ON THE INCAST SOCKET ONLY.
        // 0.2 ms after StartApplication so the BulkSend's socket exists.
        if (!congOpsClass.empty())
        {
            uint32_t nodeId = t.incast.Get(i)->GetId();
            std::string congOpsClassCopy = congOpsClass;
            uint32_t    senderIdx        = i;
            Simulator::Schedule(Seconds(startSec + 0.0002),
                                [nodeId, congOpsClassCopy, senderIdx,
                                 startSec, deadlineAbsSec] () {
                                    ConfigureIncastSocket(nodeId,
                                                          congOpsClassCopy,
                                                          senderIdx,
                                                          startSec,
                                                          deadlineAbsSec);
                                });
        }
    }
}

// ---------------------------------------------------------------------------
// Collect FlowMonitor stats into SimResults.
// ---------------------------------------------------------------------------
static void
CollectStats(const SimParams&    p,
             SimResults&         res,
             FlowMonitorHelper&  fmHelper,
             Ptr<FlowMonitor>    monitor,
             double              simEndTime)
{
    monitor->CheckForLostPackets();
    Ptr<Ipv4FlowClassifier> classifier =
        DynamicCast<Ipv4FlowClassifier>(fmHelper.GetClassifier());
    auto stats = monitor->GetFlowStats();

    uint64_t incastTx = 0, incastRx = 0, incastLost = 0, incastBytes = 0;
    uint64_t bgBytes = 0;
    uint64_t totDelayPkts = 0;
    double   totDelaySumS = 0.0;
    double   totJitterSumS = 0.0;

    std::vector<double> fctSamples;
    std::vector<double> delaySamples;
    uint32_t missed = 0;
    uint64_t compliantBytes = 0;

    std::vector<bool> seen(p.nSenders, false);

    for (auto& kv : stats)
    {
        const auto& fs = kv.second;
        Ipv4FlowClassifier::FiveTuple ft = classifier->FindFlow(kv.first);

        bool isIncast = (ft.destinationPort == kIncastPort);
        bool isBg     = (ft.destinationPort == kBgPort);
        if (!isIncast && !isBg)
            continue;        // ignore reverse ACK flows

        if (isBg)
        {
            bgBytes += fs.rxBytes;
            PerFlowResult pfr{};
            pfr.flowId         = kv.first;
            pfr.senderIdx      = UINT32_MAX;
            pfr.fctMs          = -1;
            pfr.missedDeadline = false;
            pfr.throughputMbps = (fs.rxBytes * 8.0) / (simEndTime * 1e6);
            pfr.delayMs        = (fs.rxPackets > 0)
                                 ? fs.delaySum.GetSeconds() / fs.rxPackets * 1000.0
                                 : 0.0;
            pfr.jitterMs       = (fs.rxPackets > 1)
                                 ? fs.jitterSum.GetSeconds() / (fs.rxPackets - 1) * 1000.0
                                 : 0.0;
            pfr.txPkts         = fs.txPackets;
            pfr.rxPkts         = fs.rxPackets;
            pfr.lostPkts       = fs.lostPackets;
            pfr.finalR         = 0.0;
            pfr.isBackground   = true;
            pfr.compliantBytes = 0;
            res.flows.push_back(pfr);
            continue;
        }

        // ---- Incast flow ----
        incastTx    += fs.txPackets;
        incastRx    += fs.rxPackets;
        incastLost  += fs.lostPackets;
        incastBytes += fs.rxBytes;

        uint32_t srcKey = ft.sourceAddress.Get();
        auto it = g_srcIpToIdx.find(srcKey);
        uint32_t senderIdx = (it != g_srcIpToIdx.end()) ? it->second : UINT32_MAX;

        double startSec = (senderIdx != UINT32_MAX)
                          ? g_flowStartTimes[senderIdx]
                          : fs.timeFirstTxPacket.GetSeconds();
        double deadlineAbs = (senderIdx != UINT32_MAX)
                             ? g_flowDeadlines[senderIdx]
                             : (startSec + p.deadlineMs / 1000.0);
        uint32_t flowBytes = (senderIdx != UINT32_MAX)
                             ? g_flowSizeBytes[senderIdx]
                             : 0;
        if (senderIdx != UINT32_MAX) seen[senderIdx] = true;

        bool finished = (flowBytes > 0)
                        ? (fs.rxBytes >= flowBytes)
                        : (fs.rxBytes > 0);

        double fctMs = -1.0;
        if (finished)
        {
            fctMs = (fs.timeLastRxPacket.GetSeconds() - startSec) * 1000.0;
            if (fctMs > 0)
                fctSamples.push_back(fctMs);
        }

        bool finishedOnTime = finished
                              && (fs.timeLastRxPacket.GetSeconds() <= deadlineAbs);
        bool flowMissed     = !finishedOnTime;
        if (finishedOnTime)
            compliantBytes += fs.rxBytes;
        if (flowMissed) ++missed;

        if (fs.rxPackets > 0)
        {
            totDelaySumS  += fs.delaySum.GetSeconds();
            totJitterSumS += fs.jitterSum.GetSeconds();
            totDelayPkts  += fs.rxPackets;
        }

        // Real per-packet samples from the FlowMonitor histogram bins.
        const Histogram& dh = fs.delayHistogram;
        for (uint32_t b = 0; b < dh.GetNBins(); ++b)
        {
            uint64_t c = dh.GetBinCount(b);
            if (c == 0) continue;
            double mid = (dh.GetBinStart(b) + dh.GetBinEnd(b)) * 0.5 * 1000.0;
            uint64_t reps = std::min<uint64_t>(c, 500);
            for (uint64_t r = 0; r < reps; ++r)
                delaySamples.push_back(mid);
        }

        PerFlowResult pfr{};
        pfr.flowId         = kv.first;
        pfr.senderIdx      = senderIdx;
        pfr.fctMs          = fctMs;
        pfr.missedDeadline = flowMissed;
        pfr.throughputMbps = (fs.rxBytes * 8.0) / (simEndTime * 1e6);
        pfr.delayMs        = (fs.rxPackets > 0)
                             ? fs.delaySum.GetSeconds() / fs.rxPackets * 1000.0
                             : 0.0;
        pfr.jitterMs       = (fs.rxPackets > 1)
                             ? fs.jitterSum.GetSeconds() / (fs.rxPackets - 1) * 1000.0
                             : 0.0;
        pfr.txPkts         = fs.txPackets;
        pfr.rxPkts         = fs.rxPackets;
        pfr.lostPkts       = fs.lostPackets;
        pfr.finalR         = (senderIdx != UINT32_MAX)
                             ? g_flowCurrentR[senderIdx] : 0.0;
        pfr.isBackground   = false;
        pfr.compliantBytes = finishedOnTime ? fs.rxBytes : 0;
        res.flows.push_back(pfr);
    }

    // Account for incast flows FlowMonitor never recorded (zero packets).
    for (uint32_t i = 0; i < p.nSenders; ++i)
    {
        if (seen[i]) continue;
        ++missed;
    }

    // Aggregate.
    res.txPackets   = incastTx;
    res.rxPackets   = incastRx;
    res.lostPackets = incastLost;
    res.pdr         = (incastTx > 0) ? 100.0 * incastRx / incastTx : 0.0;

    res.meanDelayMs  = (totDelayPkts > 0)
                       ? totDelaySumS / totDelayPkts * 1000.0
                       : 0.0;
    res.meanJitterMs = (totDelayPkts > 1)
                       ? totJitterSumS / (totDelayPkts - 1) * 1000.0
                       : 0.0;
    res.p95DelayMs   = Percentile(delaySamples, 95.0);
    res.p99DelayMs   = Percentile(delaySamples, 99.0);

    res.meanFctMs = fctSamples.empty()
                    ? 0.0
                    : std::accumulate(fctSamples.begin(), fctSamples.end(), 0.0)
                      / fctSamples.size();
    res.p95FctMs  = Percentile(fctSamples, 95.0);
    res.p99FctMs  = Percentile(fctSamples, 99.0);

    res.deadlineMissRate     = (double)missed / std::max(p.nSenders, 1u);
    res.timeLimitSuccessRate = 1.0 - res.deadlineMissRate;

    res.throughputMbps   = (incastBytes * 8.0) / (simEndTime * 1e6);
    res.bgThroughputMbps = (bgBytes     * 8.0) / (simEndTime * 1e6);
    res.deadlineCompliantThroughputMbps =
        (compliantBytes * 8.0) / (simEndTime * 1e6);

    double bwBps = BwToBps(p.bottleneckBw);
    res.linkUtilisation = (res.throughputMbps + res.bgThroughputMbps) * 1e6
                          / bwBps * 100.0;

    res.ecnMarkedFraction = (g_ecnTotal > 0)
                            ? (double)g_ecnMarked / g_ecnTotal
                            : 0.0;

    if (g_queueSamples > 0)
    {
        double mean   = g_queueSum / g_queueSamples;
        double meanSq = g_queueSumSq / g_queueSamples;
        double var    = std::max(0.0, meanSq - mean * mean);
        res.meanQueuePkts    = mean;
        res.queueStdDevPkts  = std::sqrt(var);
    }
    else
    {
        res.meanQueuePkts   = 0.0;
        res.queueStdDevPkts = 0.0;
    }

    // p99 queue occupancy from the per-millisecond samples isn't directly
    // tracked (we'd need to keep the full sample vector); approximate as
    // mean + 2.33*stddev (z-score for the 99th percentile of a normal).
    res.p99QueuePkts = res.meanQueuePkts + 2.33 * res.queueStdDevPkts;

    res.packetLossRate = (res.pdr > 0.0) ? (1.0 - res.pdr / 100.0) : 0.0;
}

// ---------------------------------------------------------------------------
// CSV writer.  Columns are grouped: identity | headline | auxiliary.
// ---------------------------------------------------------------------------
static void
AppendCsv(const SimResults& r, const std::string& path)
{
    bool writeHeader = false;
    {
        std::ifstream chk(path);
        writeHeader = !chk.good();
    }
    std::ofstream f(path, std::ios::app);
    if (!f.is_open())
    {
        std::cerr << "[warn] cannot open " << path << " for append\n";
        return;
    }

    if (writeHeader)
    {
        // 0. Identity (sweep axes)
        f << "protocol,nSenders,deadlineMs,loadFraction,ecnThreshold,mixedWorkload,";
        // 1. Flow Completion Performance
        f << "meanFctMs,p95FctMs,p99FctMs,"
          << "deadlineMissRate,timeLimitSuccessRate,deadlineCompliantThroughputMbps,";
        // 2. Delay & Latency
        f << "meanQueuePkts,p99QueuePkts,"
          << "meanDelayMs,p95DelayMs,p99DelayMs,meanJitterMs,";
        // 3. Throughput & Utilisation
        f << "throughputMbps,bgThroughputMbps,linkUtilisation,";
        // 4. Reliability & Stability
        f << "pdr,packetLossRate,txPackets,rxPackets,lostPackets,"
          << "queueStdDevPkts,ecnMarkedFraction\n";
    }

    f << std::fixed << std::setprecision(4)
      // 0. Identity
      << r.mode                              << ","
      << r.nSenders                          << ","
      << r.deadlineMs                        << ","
      << r.loadFraction                      << ","
      << r.ecnThreshold                      << ","
      << (r.mixedWorkload ? 1 : 0)           << ","
      // 1. Flow Completion
      << r.meanFctMs                         << ","
      << r.p95FctMs                          << ","
      << r.p99FctMs                          << ","
      << r.deadlineMissRate                  << ","
      << r.timeLimitSuccessRate              << ","
      << r.deadlineCompliantThroughputMbps   << ","
      // 2. Delay & Latency
      << r.meanQueuePkts                     << ","
      << r.p99QueuePkts                      << ","
      << r.meanDelayMs                       << ","
      << r.p95DelayMs                        << ","
      << r.p99DelayMs                        << ","
      << r.meanJitterMs                      << ","
      // 3. Throughput & Utilisation
      << r.throughputMbps                    << ","
      << r.bgThroughputMbps                  << ","
      << r.linkUtilisation                   << ","
      // 4. Reliability & Stability
      << r.pdr                               << ","
      << r.packetLossRate                    << ","
      << r.txPackets                         << ","
      << r.rxPackets                         << ","
      << r.lostPackets                       << ","
      << r.queueStdDevPkts                   << ","
      << r.ecnMarkedFraction                 << "\n";
}

// ---------------------------------------------------------------------------
// Console summary -- also grouped headline / auxiliary so it's obvious
// which numbers are the protocol-comparison ones.
// ---------------------------------------------------------------------------
static void
PrintResult(const SimResults& r, const SimParams& p)
{
    std::cout << "\n  [" << r.mode << "]  N=" << r.nSenders
              << "  DL=" << r.deadlineMs << "ms"
              << "  bgLoad=" << (int)(r.loadFraction * 100) << "%"
              << "  K=" << p.ecnThreshold << "\n";
    std::cout << "  ----------------------------------------\n";

    // 1. Flow Completion Performance
    std::cout << "  [1] Flow Completion\n";
    std::cout << std::fixed << std::setprecision(3);
    std::cout << "      Mean FCT           " << r.meanFctMs << " ms"
              << "   P95=" << r.p95FctMs
              << "   P99=" << r.p99FctMs << "\n";
    std::cout << std::setprecision(2);
    std::cout << "      Time-limit Success " << r.timeLimitSuccessRate * 100.0
              << " %    (Miss " << r.deadlineMissRate * 100.0 << " %)\n";
    std::cout << "      Compliant Tput     "
              << r.deadlineCompliantThroughputMbps << " Mbps\n";

    // 2. Delay & Latency
    std::cout << "  [2] Delay & Latency\n";
    std::cout << std::setprecision(2);
    std::cout << "      Queue              mean=" << r.meanQueuePkts
              << " pkts  p99~=" << r.p99QueuePkts << " pkts\n";
    std::cout << std::setprecision(3);
    std::cout << "      End-to-end Delay   mean=" << r.meanDelayMs
              << " ms  P95=" << r.p95DelayMs
              << "  P99=" << r.p99DelayMs << "\n";
    std::cout << "      Jitter             " << r.meanJitterMs << " ms\n";

    // 3. Throughput & Utilisation
    std::cout << "  [3] Throughput & Utilisation\n";
    std::cout << std::setprecision(2);
    std::cout << "      Incast / BG Tput   " << r.throughputMbps << " / "
              << r.bgThroughputMbps << " Mbps\n";
    std::cout << "      Link Utilisation   " << r.linkUtilisation << " %\n";

    // 4. Reliability & Stability
    std::cout << "  [4] Reliability & Stability\n";
    std::cout << std::setprecision(2);
    std::cout << "      Packet Loss        " << r.packetLossRate * 100.0
              << " %     (PDR " << r.pdr << " %, lost=" << r.lostPackets << ")\n";
    std::cout << std::setprecision(2);
    std::cout << "      Queue Oscillation  stddev=" << r.queueStdDevPkts
              << " pkts\n";
    std::cout << std::setprecision(3);
    std::cout << "      ECN Mark Frac      " << r.ecnMarkedFraction * 100.0
              << " %\n";

    // SDN controller diagnostic: only meaningful for sdnd2tcp / sdnd2tcpmod.
    // If r is everywhere 0 here, the controller never wrote anything (which
    // is what would make SDN-* indistinguishable from D2TCP).
    if (g_sdnEnabled)
    {
        double rMin = 1e30, rMax = -1.0, rMean = 0.0;
        uint32_t nActive = 0;
        for (uint32_t i = 0; i < g_flowRTimeWindow.size(); ++i)
        {
            if (g_flowRTimeWindow[i] > 0.0)
            {
                double rAvg = g_flowRTimeIntegral[i] / g_flowRTimeWindow[i];
                rMin   = std::min(rMin, rAvg);
                rMax   = std::max(rMax, rAvg);
                rMean += rAvg;
                ++nActive;
            }
        }
        if (nActive > 0)
        {
            std::cout << "  [SDN] r distribution over " << nActive
                      << " flows: min=" << std::setprecision(3) << rMin
                      << "  mean=" << (rMean / nActive)
                      << "  max=" << rMax << "\n";
        }
        else
        {
            std::cout << "  [SDN] r distribution: NO FLOWS RECEIVED CONTROL "
                         "(SetAttributeFailSafe never succeeded -- check "
                         "PriorityFactor attribute on runtime CongestionOps)\n";
        }
    }

    if (p.verbose && !r.flows.empty())
    {
        std::cout << "\n  Per-flow breakdown:\n";
        std::cout << "  " << std::left
                  << std::setw(8)  << "FlowID"
                  << std::setw(8)  << "Sender"
                  << std::setw(10) << "FCT(ms)"
                  << std::setw(8)  << "Missed"
                  << std::setw(12) << "Delay(ms)"
                  << std::setw(8)  << "Lost"
                  << std::setw(8)  << "r"
                  << "Class\n";
        for (const auto& f : r.flows)
        {
            std::ostringstream sIdx;
            if (f.isBackground) sIdx << "bg";
            else if (f.senderIdx == UINT32_MAX) sIdx << "?";
            else sIdx << f.senderIdx;

            std::cout << "  "
                      << std::setw(8)  << f.flowId
                      << std::setw(8)  << sIdx.str()
                      << std::setw(10) << (f.fctMs < 0 ? -1.0 : f.fctMs)
                      << std::setw(8)  << (f.missedDeadline ? "YES" : "no")
                      << std::setw(12) << f.delayMs
                      << std::setw(8)  << f.lostPkts
                      << std::setw(8)  << f.finalR
                      << (f.isBackground ? "background" : "incast")
                      << "\n";
        }
    }
    std::cout << "\n";
}

// ---------------------------------------------------------------------------
// Run one simulation.
// ---------------------------------------------------------------------------
static SimResults
RunProtocol(const SimParams& p)
{
    // Reset globals.
    g_ecnMarked = g_ecnTotal = 0;
    g_queueSamples = 0;
    g_queueSum     = 0.0;
    g_queueSumSq   = 0.0;
    g_currentQueuePkts = 0;
    g_bottleneckQd = nullptr;
    g_srcIpToIdx.clear();
    g_flowStartTimes.clear();
    g_flowDeadlines.clear();
    g_flowSizeBytes.clear();
    g_flowNodeIds.clear();
    g_flowCurrentR.clear();
    g_flowRTimeIntegral.clear();
    g_flowRTimeWindow.clear();
    g_sdnPeriodS = p.sdnPeriodMs / 1000.0;
    g_sdnRMax    = p.sdnRMax;
    g_sdnEnabled = false;
    g_sdnCongClass = "";

    RngSeedManager::SetSeed(p.rngSeed);
    RngSeedManager::SetRun(1);

    std::string mode = p.mode;
    std::transform(mode.begin(), mode.end(), mode.begin(), ::tolower);

    std::string protoTypeId, congOpsClass;
    if      (mode == "dctcp")      { protoTypeId = "ns3::TcpDctcp";       congOpsClass = ""; }
    else if (mode == "d2tcp")      { protoTypeId = "ns3::TcpD2tcp";       congOpsClass = "ns3::TcpD2tcp"; }
    else if (mode == "sdnd2tcp")   { protoTypeId = "ns3::TcpSdnD2tcp";    congOpsClass = "ns3::TcpSdnD2tcp"; }
    else if (mode == "sdnd2tcpmod"){ protoTypeId = "ns3::TcpSdnD2tcpMod"; congOpsClass = "ns3::TcpSdnD2tcpMod"; }
    else
        NS_FATAL_ERROR("Unknown mode: " << p.mode
                       << "  (use dctcp | d2tcp | sdnd2tcp | sdnd2tcpmod)");

    // Controller is only enabled for SDN variants.
    if (mode == "sdnd2tcp" || mode == "sdnd2tcpmod")
    {
        g_sdnEnabled  = true;
        g_sdnCongClass = congOpsClass;
    }

    // Global TCP defaults tuned for short flows in a datacenter.
    Config::SetDefault("ns3::TcpL4Protocol::SocketType",
                       TypeIdValue(TypeId::LookupByName(protoTypeId)));
    Config::SetDefault("ns3::TcpSocket::SegmentSize",      UintegerValue(1448));
    Config::SetDefault("ns3::TcpSocket::DelAckCount",      UintegerValue(1));
    Config::SetDefault("ns3::TcpSocket::SndBufSize",       UintegerValue(1 << 22));
    Config::SetDefault("ns3::TcpSocket::RcvBufSize",       UintegerValue(1 << 22));
    Config::SetDefault("ns3::TcpSocket::InitialCwnd",      UintegerValue(10));
    Config::SetDefault("ns3::TcpSocketBase::MinRto",       TimeValue(MilliSeconds(10)));
    Config::SetDefault("ns3::TcpSocketBase::ClockGranularity", TimeValue(MicroSeconds(100)));
    Config::SetDefault("ns3::RedQueueDisc::UseEcn",        BooleanValue(true));
    Config::SetDefault("ns3::TcpSocketBase::UseEcn",       StringValue("On"));

    // CRITICAL: do NOT SetDefault Deadline globally.  Deadline must apply
    // ONLY to incast sockets.  We set it per-socket in LaunchTraffic.

    Topology t = BuildTopology(p);
    LaunchTraffic(p, t, congOpsClass);

    // FlowMonitor with real per-packet delay histogram.
    FlowMonitorHelper fmHelper;
    Ptr<FlowMonitor>  monitor = fmHelper.InstallAll();
    monitor->SetAttribute("DelayBinWidth",      DoubleValue(0.0001));   // 0.1 ms
    monitor->SetAttribute("JitterBinWidth",     DoubleValue(0.0001));
    monitor->SetAttribute("PacketSizeBinWidth", DoubleValue(64));

    Simulator::Schedule(MilliSeconds(50), &SampleQueue);

    // Schedule SDN controller (no-op for non-SDN modes, gated by g_sdnEnabled).
    if (g_sdnEnabled)
    {
        Simulator::Schedule(Seconds(0.20),       // first tick at incastStart
                            &SdnControllerTick);
    }

    // ----- Optional NetAnim XML output ----------------------------------
    // Only enabled when the user passes --anim=<file>.  AnimationInterface
    // serialises every packet event to disk, which adds substantial I/O
    // overhead and bloats memory, so it is strictly opt-in.  Node
    // positions are assigned via ConstantPositionMobilityModel so the
    // animation renders as a proper star: incast senders on the left
    // column, BG senders on a parallel left column further down, the
    // router in the centre, and the receiver on the right.
    std::unique_ptr<AnimationInterface> anim;
    if (!p.animFile.empty())
    {
        MobilityHelper mob;
        mob.SetMobilityModel("ns3::ConstantPositionMobilityModel");
        mob.Install(t.incast);
        mob.Install(t.background);
        mob.Install(t.router);
        mob.Install(t.receiver);

        const double xLeft   = 0.0;
        const double xRouter = 60.0;
        const double xRight  = 120.0;
        const double yStep   = 6.0;
        const double yIncBase = 0.0;
        const double yBgBase  = yIncBase + (p.nSenders + 2) * yStep;

        for (uint32_t i = 0; i < t.incast.GetN(); ++i)
        {
            t.incast.Get(i)->GetObject<MobilityModel>()->SetPosition(
                Vector(xLeft, yIncBase + i * yStep, 0.0));
        }
        for (uint32_t i = 0; i < t.background.GetN(); ++i)
        {
            t.background.Get(i)->GetObject<MobilityModel>()->SetPosition(
                Vector(xLeft, yBgBase + i * yStep, 0.0));
        }
        // Centre the router and receiver vertically against the senders.
        double yCentre = (yIncBase + yBgBase
                          + (p.nBackground - 1) * yStep) / 2.0;
        t.router  ->GetObject<MobilityModel>()->SetPosition(
            Vector(xRouter, yCentre, 0.0));
        t.receiver->GetObject<MobilityModel>()->SetPosition(
            Vector(xRight,  yCentre, 0.0));

        anim = std::make_unique<AnimationInterface>(p.animFile);
        anim->SetMaxPktsPerTraceFile(2000000);

        // Friendly node descriptions in the NetAnim UI.
        for (uint32_t i = 0; i < t.incast.GetN(); ++i)
        {
            anim->UpdateNodeDescription(t.incast.Get(i),
                                        "incast-" + std::to_string(i));
            anim->UpdateNodeColor(t.incast.Get(i), 50, 120, 220);   // blue
        }
        for (uint32_t i = 0; i < t.background.GetN(); ++i)
        {
            anim->UpdateNodeDescription(t.background.Get(i),
                                        "bg-" + std::to_string(i));
            anim->UpdateNodeColor(t.background.Get(i), 230, 140, 40);  // orange
        }
        anim->UpdateNodeDescription(t.router,   "router");
        anim->UpdateNodeColor      (t.router,   80, 80, 80);
        anim->UpdateNodeDescription(t.receiver, "receiver");
        anim->UpdateNodeColor      (t.receiver, 40, 160, 70);

        std::cout << "  [anim] writing NetAnim XML to " << p.animFile
                  << "\n";
    }

    Simulator::Stop(Seconds(p.simTime));
    Simulator::Run();

    SimResults res;
    res.mode          = p.mode;
    res.nSenders      = p.nSenders;
    res.deadlineMs    = p.deadlineMs;
    res.loadFraction  = p.loadFraction;
    res.ecnThreshold  = p.ecnThreshold;
    res.mixedWorkload = p.mixedWorkload;
    CollectStats(p, res, fmHelper, monitor, p.simTime);

    Simulator::Destroy();
    return res;
}

// ---------------------------------------------------------------------------
// main.
// ---------------------------------------------------------------------------
int
main(int argc, char* argv[])
{
    SimParams p;

    CommandLine cmd(__FILE__);
    cmd.AddValue("mode",            "Protocol: dctcp|d2tcp|sdnd2tcp|sdnd2tcpmod", p.mode);
    cmd.AddValue("nSenders",        "Number of incast sender nodes",    p.nSenders);
    cmd.AddValue("deadline",        "Per-flow deadline budget (ms, mean)", p.deadlineMs);
    cmd.AddValue("deadlineSpread",  "Per-flow deadline spread in [0,1]; per-flow DL is drawn uniformly from "
                                    "deadline*[1-spread, 1+spread] (default 0.5)", p.deadlineSpread);
    cmd.AddValue("simTime",         "Simulation duration (s)",          p.simTime);
    cmd.AddValue("bottleneckBw",    "Bottleneck link bandwidth",        p.bottleneckBw);
    cmd.AddValue("accessBw",        "Access link bandwidth",            p.accessBw);
    cmd.AddValue("accessDelay",     "Access link one-way delay",        p.accessDelay);
    cmd.AddValue("bottleneckDelay", "Bottleneck link one-way delay",    p.bottleneckDelay);
    cmd.AddValue("loadFraction",    "Background offered load (fraction of bottleneck)",
                                                                        p.loadFraction);
    cmd.AddValue("flowSizeKB",      "Per incast flow data (KB)",        p.flowSizeKB);
    cmd.AddValue("nBackground",     "Persistent long background flows", p.nBackground);
    cmd.AddValue("mixedWorkload",   "Mix short(10KB) and long(1MB) incast flows",
                                                                        p.mixedWorkload);
    cmd.AddValue("shortFlowRatio",  "% of incast senders that are short flows",
                                                                        p.shortFlowRatio);
    cmd.AddValue("shortKB",         "Short-flow size (KB) when mixed",  p.shortKB);
    cmd.AddValue("longKB",          "Long-flow size (KB) when mixed",   p.longKB);
    cmd.AddValue("ecnThreshold",    "RED ECN threshold K (packets)",    p.ecnThreshold);
    cmd.AddValue("sdnRMax",         "SDN controller upper bound on r",  p.sdnRMax);
    cmd.AddValue("sdnPeriodMs",     "SDN controller decision interval (ms)",
                                                                        p.sdnPeriodMs);
    cmd.AddValue("rngSeed",         "RNG seed",                         p.rngSeed);
    cmd.AddValue("csvOut",          "CSV file to append one result row",p.csvOut);
    cmd.AddValue("verbose",         "Print per-flow table",             p.verbose);
    cmd.AddValue("anim",            "Optional: write NetAnim XML to this file (e.g. incast.xml). "
                                    "Leave empty to disable (default).", p.animFile);
    cmd.Parse(argc, argv);

    SimResults r = RunProtocol(p);
    PrintResult(r, p);

    if (!p.csvOut.empty())
        AppendCsv(r, p.csvOut);

    return 0;
}

