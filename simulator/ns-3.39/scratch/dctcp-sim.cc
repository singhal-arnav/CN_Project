/* dctcp-sim.cc
 * ============
 * C++ ns-3 equivalent of the Python DCTCP / SDN-D2TCP simulation.
 *
 * Models:
 *   - 4-node topology:  Sender1 (n0), Sender2 (n1), Router (n2), Receiver (n3)
 *   - Bottleneck link:  Router → Receiver, 100 Mbps / 2 ms, RED+ECN queue (K=20)
 *   - Access links:     Sender → Router, 1 Gbps / 0.1 ms (non-bottleneck)
 *   - TCP:              DCTCP with ECN enabled (matches paper Section III-B)
 *   - Flows:            1 long flow (n0→n3) + 1 short flow (n1→n3)
 *   - Metrics:          FlowMonitor → per-flow throughput & mean delay printed to stdout
 *
 * Build (from your ns-3 root):
 *   cp dctcp-sim.cc scratch/dctcp-sim.cc
 *   ./ns3 build
 *   ./ns3 run scratch/dctcp-sim
 *
 * Tested against ns-3.40+. Requires the traffic-control and flow-monitor modules.
 */

#include "ns3/applications-module.h"
#include "ns3/core-module.h"
#include "ns3/flow-monitor-module.h"
#include "ns3/internet-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/traffic-control-module.h"

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("DctcpSim");

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

/**
 * Install a TCP PacketSink on `node`, listening on `port`.
 * Returns the ApplicationContainer so you can set Start/Stop times.
 */
static ApplicationContainer
InstallSink(Ptr<Node> node, uint16_t port, double startSec = 0.0, double stopSec = 11.0)
{
    PacketSinkHelper sinkHelper("ns3::TcpSocketFactory",
                                InetSocketAddress(Ipv4Address::GetAny(), port));
    ApplicationContainer apps = sinkHelper.Install(node);
    apps.Start(Seconds(startSec));
    apps.Stop(Seconds(stopSec));
    return apps;
}

/**
 * Install a BulkSend (long flow) sender on `srcNode` targeting `dstAddr:port`.
 * maxBytes = 0 means send indefinitely until Stop() time.
 */
static ApplicationContainer
InstallBulkSender(Ptr<Node>      srcNode,
                  Ipv4Address    dstAddr,
                  uint16_t       port,
                  uint64_t       maxBytes  = 0,
                  double         startSec  = 0.1,
                  double         stopSec   = 10.0)
{
    BulkSendHelper bulk("ns3::TcpSocketFactory",
                        InetSocketAddress(dstAddr, port));
    bulk.SetAttribute("MaxBytes", UintegerValue(maxBytes));
    ApplicationContainer apps = bulk.Install(srcNode);
    apps.Start(Seconds(startSec));
    apps.Stop(Seconds(stopSec));
    return apps;
}

/**
 * Install an OnOff (short/bursty flow) sender.
 * Mimics the short flows described in the paper (1–10 KB bursts).
 */
static ApplicationContainer
InstallOnOffSender(Ptr<Node>   srcNode,
                   Ipv4Address dstAddr,
                   uint16_t    port,
                   std::string dataRate = "10Mbps",
                   uint32_t    pktSize  = 1024,   // bytes
                   double      startSec = 1.0,
                   double      stopSec  = 9.0)
{
    OnOffHelper onoff("ns3::TcpSocketFactory",
                      InetSocketAddress(dstAddr, port));
    onoff.SetAttribute("DataRate",        StringValue(dataRate));
    onoff.SetAttribute("PacketSize",      UintegerValue(pktSize));
    // Short bursts: ON for 5 ms, OFF for 45 ms  → 10% duty cycle
    onoff.SetAttribute("OnTime",  StringValue("ns3::ConstantRandomVariable[Constant=0.005]"));
    onoff.SetAttribute("OffTime", StringValue("ns3::ConstantRandomVariable[Constant=0.045]"));
    ApplicationContainer apps = onoff.Install(srcNode);
    apps.Start(Seconds(startSec));
    apps.Stop(Seconds(stopSec));
    return apps;
}

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------

int
main(int argc, char* argv[])
{
    // -----------------------------------------------------------------------
    // 0. Command-line arguments (optional overrides)
    // -----------------------------------------------------------------------
    double      simDuration   = 10.0;   // seconds
    std::string bottleneckBw  = "100Mbps";
    std::string bottleneckDly = "2ms";
    double      redMinTh      = 20.0;   // ECN marking threshold K (packets)
    double      redMaxTh      = 20.0;   // Set equal to MinTh → step-function marking

    CommandLine cmd;
    cmd.AddValue("duration",    "Simulation duration (s)",       simDuration);
    cmd.AddValue("bw",          "Bottleneck bandwidth",          bottleneckBw);
    cmd.AddValue("delay",       "Bottleneck one-way delay",      bottleneckDly);
    cmd.AddValue("redMinTh",    "RED ECN min threshold (pkts)",  redMinTh);
    cmd.AddValue("redMaxTh",    "RED ECN max threshold (pkts)",  redMaxTh);
    cmd.Parse(argc, argv);

    // -----------------------------------------------------------------------
    // 1. Global TCP configuration  (matches Python Section 1)
    //    Set socket type to DCTCP and enable ECN globally.
    // -----------------------------------------------------------------------
    Config::SetDefault("ns3::TcpL4Protocol::SocketType",
                       TypeIdValue(TcpDctcp::GetTypeId()));

    Config::SetDefault("ns3::TcpSocketBase::UseEcn",
                       StringValue("On")); // ns3::EcnMode_t: Off | On | ClassicEcn

    // Recommended DCTCP tunables
    Config::SetDefault("ns3::TcpSocket::SndBufSize",  UintegerValue(1 << 23)); // 8 MB
    Config::SetDefault("ns3::TcpSocket::RcvBufSize",  UintegerValue(1 << 23));
    Config::SetDefault("ns3::TcpSocket::InitialCwnd", UintegerValue(10));

    // -----------------------------------------------------------------------
    // 2. Create nodes  (matches Python Section 2)
    //    n0 = Sender1, n1 = Sender2, n2 = Router, n3 = Receiver
    // -----------------------------------------------------------------------
    NodeContainer allNodes;
    allNodes.Create(4);

    Ptr<Node> sender1  = allNodes.Get(0);
    Ptr<Node> sender2  = allNodes.Get(1);
    Ptr<Node> router   = allNodes.Get(2);
    Ptr<Node> receiver = allNodes.Get(3);

    // -----------------------------------------------------------------------
    // 3. Create links  (matches Python Section 3)
    //
    //    Access links  (Sender → Router):  1 Gbps, 0.1 ms  — non-bottleneck
    //    Bottleneck    (Router → Receiver): 100 Mbps, 2 ms
    // -----------------------------------------------------------------------

    // --- Access links (fast, no queue discipline needed) ---
    PointToPointHelper accessP2p;
    accessP2p.SetDeviceAttribute ("DataRate", StringValue("1Gbps"));
    accessP2p.SetChannelAttribute("Delay",    StringValue("0.1ms"));

    NetDeviceContainer devS1R = accessP2p.Install(sender1, router);
    NetDeviceContainer devS2R = accessP2p.Install(sender2, router);

    // --- Bottleneck link (Router → Receiver) ---
    PointToPointHelper bottleneckP2p;
    bottleneckP2p.SetDeviceAttribute ("DataRate", StringValue(bottleneckBw));
    bottleneckP2p.SetChannelAttribute("Delay",    StringValue(bottleneckDly));
    // Disable ns-3's built-in device queue so the RED qdisc is the only buffer
    bottleneckP2p.SetQueue("ns3::DropTailQueue", "MaxSize", StringValue("1p"));

    NetDeviceContainer devRRx = bottleneckP2p.Install(router, receiver);

    // -----------------------------------------------------------------------
    // 4. Internet stack  (matches Python Section 4)
    // -----------------------------------------------------------------------
    InternetStackHelper stack;
    stack.InstallAll();

    // -----------------------------------------------------------------------
    // 5. Traffic control: RED with ECN  (matches Python Section 5)
    //
    //    Paper description (Section III-B): switch marks packets with ECN when
    //    queue length exceeds threshold K.  Setting MinTh = MaxTh = K gives the
    //    step-function marking used in data-centre networks.
    // -----------------------------------------------------------------------

    // Configure RED defaults BEFORE installing the qdisc
    Config::SetDefault("ns3::RedQueueDisc::MinTh",   DoubleValue(redMinTh));
    Config::SetDefault("ns3::RedQueueDisc::MaxTh",   DoubleValue(redMaxTh));
    Config::SetDefault("ns3::RedQueueDisc::UseEcn",  BooleanValue(true));
    Config::SetDefault("ns3::RedQueueDisc::UseHardDrop", BooleanValue(false));
    // QW=1 → instantaneous queue measurement (standard for DCN RED)
    Config::SetDefault("ns3::RedQueueDisc::QW",      DoubleValue(1.0));
    // Limit the queue to 200 packets (tail-drop above this)
    Config::SetDefault("ns3::RedQueueDisc::MaxSize",
                       QueueSizeValue(QueueSize("200p")));

    // Install only on the bottleneck egress port (router-side device of devRRx)
    TrafficControlHelper tch;
    tch.SetRootQueueDisc("ns3::RedQueueDisc");
    tch.Install(devRRx);

    // -----------------------------------------------------------------------
    // 6. IP addressing  (matches Python Section 6)
    // -----------------------------------------------------------------------
    Ipv4AddressHelper address;

    address.SetBase("10.1.1.0", "255.255.255.0");
    Ipv4InterfaceContainer ifS1R = address.Assign(devS1R);

    address.SetBase("10.1.2.0", "255.255.255.0");
    Ipv4InterfaceContainer ifS2R = address.Assign(devS2R);

    address.SetBase("10.1.3.0", "255.255.255.0");
    Ipv4InterfaceContainer ifRRx = address.Assign(devRRx);

    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    // Receiver's IP on the bottleneck link (used as the flow destination)
    Ipv4Address receiverIp = ifRRx.GetAddress(1);

    // -----------------------------------------------------------------------
    // 7. Applications  (matches Python Section 7)
    //
    //    Port 9  → long flow  (BulkSend from Sender1)
    //    Port 10 → short flow (OnOff  from Sender2)
    // -----------------------------------------------------------------------
    const uint16_t portLong  = 9;
    const uint16_t portShort = 10;

    // Sinks on receiver
    InstallSink(receiver, portLong,  0.0, simDuration + 1.0);
    InstallSink(receiver, portShort, 0.0, simDuration + 1.0);

    // Long flow: Sender1 → Receiver (continuous bulk transfer)
    InstallBulkSender(sender1, receiverIp, portLong,
                      /*maxBytes=*/ 0,
                      /*start=*/   0.1,
                      /*stop=*/    simDuration);

    // Short flow: Sender2 → Receiver (bursty, simulates 1–10 KB short flows)
    InstallOnOffSender(sender2, receiverIp, portShort,
                       /*dataRate=*/ "10Mbps",
                       /*pktSize=*/  1024,
                       /*start=*/   1.0,
                       /*stop=*/    simDuration - 1.0);

    // -----------------------------------------------------------------------
    // 8. Flow Monitor  (matches Python Section 8)
    // -----------------------------------------------------------------------
    FlowMonitorHelper flowmonHelper;
    Ptr<FlowMonitor>  monitor = flowmonHelper.InstallAll();

    // -----------------------------------------------------------------------
    // 9. Run simulation  (matches Python Section 9)
    // -----------------------------------------------------------------------
    NS_LOG_UNCOND("Starting DCTCP simulation for " << simDuration << " seconds ...");

    Simulator::Stop(Seconds(simDuration));
    Simulator::Run();

    // -----------------------------------------------------------------------
    // 10. Extract and print results  (matches Python Section 10)
    // -----------------------------------------------------------------------
    monitor->CheckForLostPackets();

    Ptr<Ipv4FlowClassifier> classifier =
        DynamicCast<Ipv4FlowClassifier>(flowmonHelper.GetClassifier());

    FlowMonitor::FlowStatsContainer stats = monitor->GetFlowStats();

    std::cout << "\n===== Flow Statistics =====\n";

    for (auto& kv : stats)
    {
        FlowId                       flowId = kv.first;
        FlowMonitor::FlowStats const& fs    = kv.second;

        Ipv4FlowClassifier::FiveTuple t = classifier->FindFlow(flowId);

        std::cout << "\nFlow " << flowId
                  << "  (" << t.sourceAddress      << ":" << t.sourcePort
                  << " -> " << t.destinationAddress << ":" << t.destinationPort << ")\n";

        // Throughput (Mbps)
        if (fs.rxBytes > 0)
        {
            double throughputMbps = fs.rxBytes * 8.0 / simDuration / 1e6;
            std::cout << "  Tx Packets : " << fs.txPackets                          << "\n"
                      << "  Rx Packets : " << fs.rxPackets                          << "\n"
                      << "  Lost Pkts  : " << fs.lostPackets                        << "\n"
                      << "  Throughput : " << throughputMbps                        << " Mbps\n";

            if (fs.rxPackets > 0)
            {
                double meanDelayMs = fs.delaySum.GetSeconds() / fs.rxPackets * 1000.0;
                double meanJitterMs = (fs.rxPackets > 1)
                                      ? fs.jitterSum.GetSeconds() / (fs.rxPackets - 1) * 1000.0
                                      : 0.0;
                std::cout << "  Mean Delay : " << meanDelayMs  << " ms\n"
                          << "  Mean Jitter: " << meanJitterMs << " ms\n";
            }
        }
        else
        {
            std::cout << "  No packets received.\n";
        }
    }

    std::cout << "\n===========================\n";

    Simulator::Destroy();
    return 0;
}
