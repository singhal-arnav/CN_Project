#include "tcp-d2tcp.h"

#include "tcp-socket-state.h"

#include "ns3/log.h"
#include "ns3/simulator.h"

#include <algorithm>
#include <cmath>

namespace ns3
{

NS_LOG_COMPONENT_DEFINE("TcpD2tcp");

NS_OBJECT_ENSURE_REGISTERED(TcpD2tcp);

TypeId
TcpD2tcp::GetTypeId()
{
    static TypeId tid =
        TypeId("ns3::TcpD2tcp")
            .SetParent<TcpDctcp>()
            .AddConstructor<TcpD2tcp>()
            .SetGroupName("Internet")
            .AddAttribute(
                "Deadline",
                "Absolute simulation time by which this flow must complete. "
                "Set to Time::Max() (the default) to disable deadline-awareness "
                "and fall back to standard DCTCP behaviour.",
                TimeValue(Time::Max()),
                MakeTimeAccessor(&TcpD2tcp::m_deadline),
                MakeTimeChecker())
            .AddAttribute(
                "FlowStartTime",
                "Absolute simulation time at which this flow started. "
                "If left at the default (0 ns) the value is set automatically "
                "on the first call to GetSsThresh().",
                TimeValue(Seconds(0.0)),
                MakeTimeAccessor(&TcpD2tcp::m_flowStartTime),
                MakeTimeChecker())
            .AddTraceSource(
                "D2tcpPenalty",
                "Fired on every ssthresh reduction. "
                "Arguments: alpha (DCTCP estimate), gamma (urgency factor), "
                "penalty d, new ssthresh (bytes).",
                MakeTraceSourceAccessor(&TcpD2tcp::m_tracePenalty),
                "ns3::TcpD2tcp::PenaltyTracedCallback");
    return tid;
}

TcpD2tcp::TcpD2tcp()
    : TcpDctcp(),
      m_deadline(Time::Max()),
      m_flowStartTime(Seconds(0.0))
{
    NS_LOG_FUNCTION(this);
}

TcpD2tcp::TcpD2tcp(const TcpD2tcp& sock)
    : TcpDctcp(sock),
      m_deadline(sock.m_deadline),
      m_flowStartTime(sock.m_flowStartTime)
{
    NS_LOG_FUNCTION(this);
}

TcpD2tcp::~TcpD2tcp()
{
    NS_LOG_FUNCTION(this);
}

std::string
TcpD2tcp::GetName() const
{
    return "TcpD2tcp";
}

Ptr<TcpCongestionOps>
TcpD2tcp::Fork()
{
    NS_LOG_FUNCTION(this);
    return CopyObject<TcpD2tcp>(this);
}

uint32_t
TcpD2tcp::GetSsThresh(Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight)
{
    NS_LOG_FUNCTION(this << tcb << bytesInFlight);

    const uint32_t cwnd = tcb->m_cWnd;
    const uint32_t smss = tcb->m_segmentSize;

    if (cwnd == 0 || smss == 0)
    {
        NS_LOG_WARN("GetSsThresh called with cwnd=0 or segmentSize=0; returning 2*SMSS");
        return 2 * smss;
    }

    if (m_flowStartTime == Seconds(0.0) && Simulator::Now() > Seconds(0.0))
    {
        m_flowStartTime = Simulator::Now();
        NS_LOG_INFO("D2TCP: flow start time auto-set to " << m_flowStartTime.GetSeconds() << " s");
    }
    
    if (m_deadline == Time::Max())
    {
        NS_LOG_WARN("No deadline set for this flow; degrading to standard DCTCP behavior.");
    }

    const double alpha = m_alpha;
    const double gamma = (m_deadline != Time::Max()) ? ComputeGamma() : 1.0;
    const double penalty = ComputePenalty(alpha, gamma);

    const uint32_t ssThresh =
        std::max(2 * smss,
                 static_cast<uint32_t>(std::round((1.0 - penalty / 2.0) * cwnd)));

    NS_LOG_INFO("D2TCP GetSsThresh:"
                << " alpha=" << alpha
                << " d=" << gamma
                << " penalty=" << penalty
                << " cwnd=" << cwnd
                << " ssthresh=" << ssThresh);

    m_tracePenalty(alpha, gamma, penalty, ssThresh);

    return ssThresh;
}

void
TcpD2tcp::SetDeadline(Time deadline)
{
    NS_LOG_FUNCTION(this << deadline);
    m_deadline = deadline;
}

void
TcpD2tcp::SetFlowStartTime(Time startTime)
{
    NS_LOG_FUNCTION(this << startTime);
    m_flowStartTime = startTime;
}

double
TcpD2tcp::ComputeGamma() const
{
    const Time now = Simulator::Now();

    const double totalSec = (m_deadline - m_flowStartTime).GetSeconds();
    if (totalSec <= 0.0)
    {
        NS_LOG_WARN("D2TCP: deadline has passed or total interval <= 0; d=D_MAX");
        return D_MAX;
    }

    const double remainSec = (m_deadline - now).GetSeconds();
    if (remainSec <= 0.0)
    {
        NS_LOG_WARN("D2TCP: deadline has passed (remain <= 0); d=D_MAX");
        return D_MAX;
    }

    // d = Tc / D  (Section 3.2.3 of the D2TCP paper).
    // We approximate Tc ~ totalSec (the original flow duration budget) and
    // D ~ remainSec (time remaining until the deadline), giving:
    //   d = totalSec / remainSec
    // A flow with a far deadline yields d < 1 (back off more aggressively);
    // a flow with an imminent deadline yields d > 1 (back off less).
    // Cap d to [D_MIN, D_MAX] as recommended in Section 4.1.1 of the paper.
    const double d = totalSec / remainSec;
    return std::min(D_MAX, std::max(D_MIN, d));
}

double
TcpD2tcp::ComputePenalty(double alpha, double d)
{
    alpha = std::min(1.0, std::max(0.0, alpha));
    d     = std::min(D_MAX, std::max(D_MIN, d));

    if (alpha <= 0.0)
    {
        return 0.0;
    }

    // p = alpha^d  (gamma-correction function, Section 3.2.1 of the paper).
    const double p = std::pow(alpha, d);

    return std::min(1.0, std::max(0.0, p));
}

} // namespace ns3

