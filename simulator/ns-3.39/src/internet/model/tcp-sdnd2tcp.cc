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
                          MakeDoubleChecker<double>()); // Fixed Checker
    return tid;
}

TcpSdnD2tcp::TcpSdnD2tcp() : TcpD2tcp(), m_r(0.0) {}

TcpSdnD2tcp::TcpSdnD2tcp(const TcpSdnD2tcp& sock) : TcpD2tcp(sock), m_r(sock.m_r) {}

TcpSdnD2tcp::~TcpSdnD2tcp() {}

std::string TcpSdnD2tcp::GetName() const { return "TcpSdnD2tcp"; }

Ptr<TcpCongestionOps> TcpSdnD2tcp::Fork() { return CopyObject<TcpSdnD2tcp>(this); }

uint32_t
TcpSdnD2tcp::GetSsThresh(Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight)
{
    // Use the parent's logic to get the baseline DCTCP ssthresh
    uint32_t ssThreshDctcp = TcpDctcp::GetSsThresh(tcb, bytesInFlight);
    
    // Reconstruct alpha
    double alpha = 2.0 * (1.0 - static_cast<double>(ssThreshDctcp) / static_cast<double>(tcb->m_cWnd));
    alpha = std::min(1.0, std::max(0.0, alpha));

    // We can't call private ComputeGamma(), but since m_deadline is private, 
    // we should have made it 'protected' in the parent. 
    // Since we can't change the parent easily, we assume gamma = 1.0 (default) 
    // or you must change 'private:' to 'protected:' in tcp-d2tcp.h.
    double gamma = 1.0; 

    double penalty = ComputePenalty(alpha, gamma, m_r);

    return std::max(2 * tcb->m_segmentSize,
                    static_cast<uint32_t>(std::round((1.0 - penalty / 2.0) * tcb->m_cWnd)));
}

double
TcpSdnD2tcp::ComputePenalty(double alpha, double gamma, double r)
{
    if (alpha <= 0.0) return 0.0;
    
    // d = (exp(alpha/gamma)-1)/(e-1)
    double d = (std::exp(alpha / gamma) - 1.0) / (std::exp(1.0) - 1.0);
    d = std::min(1.0, std::max(0.0, d));

    // SDN-D2TCP Correction: p = alpha^(d+r) 
    return std::min(1.0, std::max(0.0, std::pow(alpha, d + r)));
}

} // namespace ns3
