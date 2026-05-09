#include "tcp-sdnd2tcp-mod.h"
#include "tcp-socket-state.h"
#include "ns3/log.h"
#include <algorithm>
#include <cmath>

namespace ns3
{

NS_LOG_COMPONENT_DEFINE("TcpSdnD2tcpMod");
NS_OBJECT_ENSURE_REGISTERED(TcpSdnD2tcpMod);

TypeId
TcpSdnD2tcpMod::GetTypeId()
{
    static TypeId tid = TypeId("ns3::TcpSdnD2tcpMod")
                            .SetParent<TcpSdnD2tcp>()
                            .AddConstructor<TcpSdnD2tcpMod>()
                            .SetGroupName("Internet");
    return tid;
}

TcpSdnD2tcpMod::TcpSdnD2tcpMod()
    : TcpSdnD2tcp(),
      m_predictedAlpha(0.0)
{
    NS_LOG_FUNCTION(this);
}

TcpSdnD2tcpMod::TcpSdnD2tcpMod(const TcpSdnD2tcpMod& sock)
    : TcpSdnD2tcp(sock),
      m_predictedAlpha(sock.m_predictedAlpha)
{
    NS_LOG_FUNCTION(this);
}

TcpSdnD2tcpMod::~TcpSdnD2tcpMod()
{
    NS_LOG_FUNCTION(this);
}

std::string
TcpSdnD2tcpMod::GetName() const
{
    return "TcpSdnD2tcpMod";
}

Ptr<TcpCongestionOps>
TcpSdnD2tcpMod::Fork()
{
    NS_LOG_FUNCTION(this);
    return CopyObject<TcpSdnD2tcpMod>(this);
}

uint32_t
TcpSdnD2tcpMod::GetSsThresh(Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight)
{
    NS_LOG_FUNCTION(this << tcb << bytesInFlight);

    double alpha = std::min(1.0, std::max(0.0, m_alpha));

    m_predictedAlpha = (1.0 - m_beta) * m_predictedAlpha + m_beta * alpha;
    double proactiveAlpha = std::max(alpha, m_predictedAlpha);

    double gamma = (m_deadline != Time::Max()) ? ComputeGamma() : 1.0;
    double penalty = ComputePenalty(proactiveAlpha, gamma, m_r);
    uint32_t result = std::max(2 * tcb->m_segmentSize,
                               static_cast<uint32_t>(std::round((1.0 - penalty / 2.0) * tcb->m_cWnd)));

    NS_LOG_INFO("SdnD2tcpMod GetSsThresh: alpha=" << alpha
                << " predictedAlpha=" << m_predictedAlpha
                << " proactiveAlpha=" << proactiveAlpha
                << " gamma=" << gamma
                << " r=" << m_r
                << " penalty=" << penalty
                << " cwnd=" << tcb->m_cWnd
                << " ssthresh=" << result);

    return result;
}

} // namespace ns3

