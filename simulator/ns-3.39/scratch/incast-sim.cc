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

static constexpr uint16_t kIncastPort = 9000;
static constexpr uint16_t kBgPort     = 9001;

struct SimParams
{
    std::string mode            = "dctcp";
    uint32_t    nSenders        = 20;
    std::string bottleneckBw    = "100Mbps";
    std::string accessBw        = "1Gbps";
    std::string accessDelay     = "10us";
    std::string bottleneckDelay = "25us";
    uint32_t    flowSizeKB      = 25;
    bool        mixedWorkload   = false;
    uint32_t    shortFlowRatio  = 50;
    uint32_t    shortKB         = 10;
    uint32_t    longKB          = 1024;
    uint32_t    nBackground     = 8;
    double      loadFraction    = 0.6;
    uint32_t    ecnThreshold    = 20;
    double      deadlineMs      = 30.0;
    double      deadlineSpread  = 0.5;
    double      sdnRMax         = 2.0;
    double      sdnPeriodMs     = 5.0;
    double      simTime         = 3.0;
    uint32_t    rngSeed         = 1;
    std::string csvOut          = "";
    bool        verbose         = false;
    std::string animFile        = "";
};

struct PerFlowResult
{
    uint32_t flowId;
    uint32_t senderIdx;
    double   fctMs;
    bool     missedDeadline;
    double   throughputMbps;
    double   delayMs;
    double   jitterMs;
    uint64_t txPkts;
    uint64_t rxPkts;
    uint64_t lostPkts;
    double   finalR;
    bool     isBackground;
    uint64_t compliantBytes;
};

struct SimResults
{
    std::string mode;
    uint32_t    nSenders;
    double      deadlineMs;
    double      loadFraction;
    uint32_t    ecnThreshold;
    bool        mixedWorkload;

    double   meanFctMs;
    double   p95FctMs;
    double   p99FctMs;
    double   deadlineMissRate;
    double   timeLimitSuccessRate;
    double   deadlineCompliantThroughputMbps;

    double   meanQueuePkts;
    double   p99QueuePkts;
    double   meanDelayMs;
    double   p95DelayMs;
    double   p99DelayMs;
    double   meanJitterMs;

    double   throughputMbps;
    double   bgThroughputMbps;
    double   linkUtilisation;

    double   pdr;
    double   packetLossRate;
    uint64_t txPackets;
    uint64_t rxPackets;
    uint64_t lostPackets;
    double   queueStdDevPkts;
    double   ecnMarkedFraction;

    std::vector<PerFlowResult> flows;
};

static uint32_t        g_queueSamples = 0;
static double          g_queueSum     = 0.0;
static double          g_queueSumSq   = 0.0;
static uint32_t        g_currentQueuePkts = 0;
static Ptr<QueueDisc>  g_bottleneckQd;

static uint64_t g_ecnMarked = 0;
static uint64_t g_ecnTotal  = 0;

static std::map<uint32_t, uint32_t> g_srcIpToIdx;
static std::vector<double>          g_flowStartTimes;
static std::vector<double>          g_flowDeadlines;
static std::vector<uint32_t>        g_flowSizeBytes;
static std::vector<uint32_t>        g_flowNodeIds;

static std::vector<double>   g_flowCurrentR;
static std::vector<double>   g_flowRTimeIntegral;
static std::vector<double>   g_flowRTimeWindow;
static std::vector<uint64_t> g_flowBytesSent;
static double                g_sdnPeriodS   = 0.0;
static double                g_sdnRMax      = 0.0;
static std::string           g_sdnCongClass = "";
static bool                  g_sdnEnabled   = false;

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
    std::vector<Ipv4Address> incastIp;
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

    PointToPointHelper bottleneckP2p;
    bottleneckP2p.SetDeviceAttribute("DataRate", StringValue(p.bottleneckBw));
    bottleneckP2p.SetChannelAttribute("Delay",   StringValue(p.bottleneckDelay));

    NetDeviceContainer bottleneckDevs = bottleneckP2p.Install(t.router, t.receiver);

    uint32_t maxSizePkts = std::max(4u * p.ecnThreshold, 100u);
    TrafficControlHelper tch;
    tch.SetRootQueueDisc("ns3::RedQueueDisc",
        "MaxSize",       QueueSizeValue(QueueSize(QueueSizeUnit::PACKETS, maxSizePkts)),
        "LinkBandwidth", StringValue(p.bottleneckBw),
        "LinkDelay",     StringValue(p.bottleneckDelay),
        "MinTh",         DoubleValue(p.ecnThreshold),
        "MaxTh",         DoubleValue(p.ecnThreshold),
        "QW",            DoubleValue(1.0),
        "UseEcn",        BooleanValue(true),
        "UseHardDrop",   BooleanValue(false),
        "Gentle",        BooleanValue(false),
        "LInterm",       DoubleValue(1.0));
    QueueDiscContainer qdiscs = tch.Install(bottleneckDevs.Get(0));
    g_bottleneckQd = qdiscs.Get(0);
    g_bottleneckQd->TraceConnectWithoutContext("Mark",    MakeCallback(&TraceEcnMark));
    g_bottleneckQd->TraceConnectWithoutContext("Enqueue", MakeCallback(&TraceEnqueue));

    Ipv4AddressHelper address;
    t.incastIp.resize(p.nSenders);
    for (uint32_t i = 0; i < p.nSenders; ++i)
    {
        NetDeviceContainer d = accessP2p.Install(t.incast.Get(i), t.router);
        std::ostringstream base;
        base << "10.10." << (i + 1) << ".0";
        address.SetBase(base.str().c_str(), "255.255.255.0");
        Ipv4InterfaceContainer ifc = address.Assign(d);
        t.incastIp[i] = ifc.GetAddress(0);
    }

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

    address.SetBase("10.1.1.0", "255.255.255.0");
    Ipv4InterfaceContainer bottleneckIf = address.Assign(bottleneckDevs);
    t.rxIp = bottleneckIf.GetAddress(1);

    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    return t;
}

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

    Ptr<Object> sock = sockets.Get(0);
    if (!sock) return nullptr;

    PointerValue pv;
    sock->GetAttribute("CongestionOps", pv);
    return pv.Get<Object>();
}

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

static void
SdnControllerTick()
{
    if (!g_sdnEnabled)
        return;
    double now = Simulator::Now().GetSeconds();
    double dt  = g_sdnPeriodS;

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
            continue;

        double elapsed = std::max(now - start, 1e-4);
        double timeLeft = dl - now;

        uint64_t remaining = (flowSize > bytesSent) ? (flowSize - bytesSent)
                                                    : 0;
        double V_A = static_cast<double>(bytesSent) / elapsed;
        double V_E = (timeLeft > 1e-4)
                     ? static_cast<double>(remaining) / timeLeft
                     : static_cast<double>(remaining) / 1e-4;

        double ratio = (V_A < 1.0) ? (V_E / 1.0)
                                   : (V_E / V_A);
        ratios.emplace_back(ratio, i);
    }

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

    for (uint32_t k = 0; k < incastSinkApps.GetN(); ++k)
    {
        Ptr<PacketSink> ps = DynamicCast<PacketSink>(incastSinkApps.Get(k));
        if (ps)
        {
            ps->TraceConnectWithoutContext(
                "Rx", MakeCallback(&IncastRxTrace));
        }
    }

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
        bgSrc.SetAttribute("MaxBytes", UintegerValue(0));
        bgSrc.SetAttribute("SendSize", UintegerValue(1448));
        ApplicationContainer app = bgSrc.Install(t.background.Get(b));
        app.Start(Seconds(0.05));
        app.Stop (Seconds(p.simTime));
    }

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

        uint32_t ipKey = t.incastIp[i].Get();
        g_srcIpToIdx[ipKey] = i;

        BulkSendHelper src("ns3::TcpSocketFactory",
                           InetSocketAddress(t.rxIp, kIncastPort));
        src.SetAttribute("MaxBytes", UintegerValue(flowBytes));
        src.SetAttribute("SendSize", UintegerValue(1448));
        ApplicationContainer app = src.Install(t.incast.Get(i));
        app.Start(Seconds(startSec));
        app.Stop (Seconds(p.simTime));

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
            continue;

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

    for (uint32_t i = 0; i < p.nSenders; ++i)
    {
        if (seen[i]) continue;
        ++missed;
    }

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

    res.p99QueuePkts = res.meanQueuePkts + 2.33 * res.queueStdDevPkts;

    res.packetLossRate = (res.pdr > 0.0) ? (1.0 - res.pdr / 100.0) : 0.0;
}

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
        f << "protocol,nSenders,deadlineMs,loadFraction,ecnThreshold,mixedWorkload,";
        f << "meanFctMs,p95FctMs,p99FctMs,"
          << "deadlineMissRate,timeLimitSuccessRate,deadlineCompliantThroughputMbps,";
        f << "meanQueuePkts,p99QueuePkts,"
          << "meanDelayMs,p95DelayMs,p99DelayMs,meanJitterMs,";
        f << "throughputMbps,bgThroughputMbps,linkUtilisation,";
        f << "pdr,packetLossRate,txPackets,rxPackets,lostPackets,"
          << "queueStdDevPkts,ecnMarkedFraction\n";
    }

    f << std::fixed << std::setprecision(4)
      << r.mode                              << ","
      << r.nSenders                          << ","
      << r.deadlineMs                        << ","
      << r.loadFraction                      << ","
      << r.ecnThreshold                      << ","
      << (r.mixedWorkload ? 1 : 0)           << ","
      << r.meanFctMs                         << ","
      << r.p95FctMs                          << ","
      << r.p99FctMs                          << ","
      << r.deadlineMissRate                  << ","
      << r.timeLimitSuccessRate              << ","
      << r.deadlineCompliantThroughputMbps   << ","
      << r.meanQueuePkts                     << ","
      << r.p99QueuePkts                      << ","
      << r.meanDelayMs                       << ","
      << r.p95DelayMs                        << ","
      << r.p99DelayMs                        << ","
      << r.meanJitterMs                      << ","
      << r.throughputMbps                    << ","
      << r.bgThroughputMbps                  << ","
      << r.linkUtilisation                   << ","
      << r.pdr                               << ","
      << r.packetLossRate                    << ","
      << r.txPackets                         << ","
      << r.rxPackets                         << ","
      << r.lostPackets                       << ","
      << r.queueStdDevPkts                   << ","
      << r.ecnMarkedFraction                 << "\n";
}

static void
PrintResult(const SimResults& r, const SimParams& p)
{
    std::cout << "\n  [" << r.mode << "]  N=" << r.nSenders
              << "  DL=" << r.deadlineMs << "ms"
              << "  bgLoad=" << (int)(r.loadFraction * 100) << "%"
              << "  K=" << p.ecnThreshold << "\n";
    std::cout << "  ----------------------------------------\n";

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

    std::cout << "  [2] Delay & Latency\n";
    std::cout << std::setprecision(2);
    std::cout << "      Queue              mean=" << r.meanQueuePkts
              << " pkts  p99~=" << r.p99QueuePkts << " pkts\n";
    std::cout << std::setprecision(3);
    std::cout << "      End-to-end Delay   mean=" << r.meanDelayMs
              << " ms  P95=" << r.p95DelayMs
              << "  P99=" << r.p99DelayMs << "\n";
    std::cout << "      Jitter             " << r.meanJitterMs << " ms\n";

    std::cout << "  [3] Throughput & Utilisation\n";
    std::cout << std::setprecision(2);
    std::cout << "      Incast / BG Tput   " << r.throughputMbps << " / "
              << r.bgThroughputMbps << " Mbps\n";
    std::cout << "      Link Utilisation   " << r.linkUtilisation << " %\n";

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

static SimResults
RunProtocol(const SimParams& p)
{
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

    if (mode == "sdnd2tcp" || mode == "sdnd2tcpmod")
    {
        g_sdnEnabled  = true;
        g_sdnCongClass = congOpsClass;
    }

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

    Topology t = BuildTopology(p);
    LaunchTraffic(p, t, congOpsClass);

    FlowMonitorHelper fmHelper;
    Ptr<FlowMonitor>  monitor = fmHelper.InstallAll();
    monitor->SetAttribute("DelayBinWidth",      DoubleValue(0.0001));
    monitor->SetAttribute("JitterBinWidth",     DoubleValue(0.0001));
    monitor->SetAttribute("PacketSizeBinWidth", DoubleValue(64));

    Simulator::Schedule(MilliSeconds(50), &SampleQueue);

    if (g_sdnEnabled)
    {
        Simulator::Schedule(Seconds(0.20),
                            &SdnControllerTick);
    }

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
        double yCentre = (yIncBase + yBgBase
                          + (p.nBackground - 1) * yStep) / 2.0;
        t.router  ->GetObject<MobilityModel>()->SetPosition(
            Vector(xRouter, yCentre, 0.0));
        t.receiver->GetObject<MobilityModel>()->SetPosition(
            Vector(xRight,  yCentre, 0.0));

        anim = std::make_unique<AnimationInterface>(p.animFile);
        anim->SetMaxPktsPerTraceFile(2000000);

        for (uint32_t i = 0; i < t.incast.GetN(); ++i)
        {
            anim->UpdateNodeDescription(t.incast.Get(i),
                                        "incast-" + std::to_string(i));
            anim->UpdateNodeColor(t.incast.Get(i), 50, 120, 220);
        }
        for (uint32_t i = 0; i < t.background.GetN(); ++i)
        {
            anim->UpdateNodeDescription(t.background.Get(i),
                                        "bg-" + std::to_string(i));
            anim->UpdateNodeColor(t.background.Get(i), 230, 140, 40);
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

