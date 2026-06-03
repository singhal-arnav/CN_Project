#include "tcp-sdnd2tcp.h"
#include "tcp-socket-state.h"
#include "ns3/log.h"
#include "ns3/simulator.h"
#include <cmath>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("TcpSdnD2tcp");
NS_OBJECT_ENSURE_REGISTERED(TcpSdnD2tcp);

TypeId
TcpSdnD2tcp::GetTypeId()
{
    static TypeId tid = TypeId("ns3::TcpSdnD2tcp")
            .SetParent<TcpD2tcp>()
            .AddConstructor<TcpSdnD2tcp>()
            .SetGroupName("Internet")
            .AddAttribute("PriorityFactor", 
                          "The SDN-calculated priority factor r.", 
                          DoubleValue(0.0), 
                          MakeDoubleAccessor(&TcpSdnD2tcp::m_r), 
                          MakeDoubleChecker<double>(0.0));
    return tid;
}

TcpSdnD2tcp::TcpSdnD2tcp() 
    : TcpD2tcp(), 
      m_r(0.0) 
{
    NS_LOG_FUNCTION(this);
}

TcpSdnD2tcp::TcpSdnD2tcp(const TcpSdnD2tcp& sock) 
    : TcpD2tcp(sock), 
      m_r(sock.m_r) 
{
    NS_LOG_FUNCTION(this);
}

TcpSdnD2tcp::~TcpSdnD2tcp()
{
    NS_LOG_FUNCTION(this);
}

std::string TcpSdnD2tcp::GetName() const 
{ 
    return "TcpSdnD2tcp";
}

Ptr<TcpCongestionOps> TcpSdnD2tcp::Fork() 
{
    NS_LOG_FUNCTION(this);
    return CopyObject<TcpSdnD2tcp>(this);
}

void 
TcpSdnD2tcp::SetPriorityFactor (double r)
{
    NS_LOG_FUNCTION(this << r);
    m_r = r;
}

uint32_t
TcpSdnD2tcp::GetSsThresh(Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight)
{    
    NS_LOG_FUNCTION (this << tcb << bytesInFlight);
    
    double alpha = std::min(1.0, std::max(0.0, m_alpha));
    double d      = (m_deadline != Time::Max()) ? ComputeGamma() : 1.0; 
    double penalty = ComputePenalty(alpha, d, m_r);
    uint32_t result = std::max(2 * tcb->m_segmentSize, static_cast<uint32_t>(std::round((1.0 - penalty / 2.0) * tcb->m_cWnd)));

    NS_LOG_INFO("SdnD2tcp GetSsThresh: alpha=" << alpha 
                << " d=" << d << " r=" << m_r 
                << " penalty=" << penalty 
                << " cwnd=" << tcb->m_cWnd 
                << " ssthresh=" << result);

    return result;
}

double
TcpSdnD2tcp::ComputePenalty(double alpha, double d, double r)
{
    alpha = std::min(1.0, std::max(0.0, alpha));
    // d is already clamped to [D_MIN, D_MAX] by ComputeGamma(); r >= 0.
    if (alpha <= 0.0) return 0.0;

    // p = alpha^(d + r)  — SDN extension of the D2TCP gamma-correction.
    // r is the SDN-assigned priority boost: larger r lowers the penalty
    // for near-deadline flows (they back off less).
    return std::min(1.0, std::max(0.0, std::pow(alpha, d + r)));
}

} // namespace ns3

