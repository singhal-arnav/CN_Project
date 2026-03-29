#include "tcp-sdnd2tcp-mod.h"
#include "tcp-socket-state.h"
#include "ns3/log.h"
#include "ns3/simulator.h"
#include <cmath>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("TcpSdnD2tcpMod");
NS_OBJECT_ENSURE_REGISTERED(TcpSdnD2tcpMod);

TypeId
TcpSdnD2tcpMod::GetTypeId()
{
    static TypeId tid = TypeId("ns3::TcpSdnD2tcpMod")
            .SetParent<TcpD2tcp>()
            .AddConstructor<TcpSdnD2tcpMod>()
            .SetGroupName("Internet")
            .AddAttribute("PriorityFactor", 
                          "The SDN-calculated priority factor r.", 
                          DoubleValue(0.0), 
                          MakeDoubleAccessor(&TcpSdnD2tcpMod::m_r), 
                          MakeDoubleChecker<double>()); // Fixed Checker
    return tid;
}

TcpSdnD2tcpMod::TcpSdnD2tcpMod() : TcpD2tcp(), m_r(0.0), m_predictedAlpha(0.0) {}

TcpSdnD2tcpMod::TcpSdnD2tcpMod(const TcpSdnD2tcpMod& sock) : TcpD2tcp(sock), m_r(sock.m_r), m_predictedAlpha(sock.m_predictedAlpha) {}

TcpSdnD2tcpMod::~TcpSdnD2tcpMod() {}

std::string TcpSdnD2tcpMod::GetName() const { return "TcpSdnD2tcpMod"; }

Ptr<TcpCongestionOps> TcpSdnD2tcpMod::Fork() { return CopyObject<TcpSdnD2tcpMod>(this); }

uint32_t
TcpSdnD2tcpMod::GetSsThresh(Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight)
{
    uint32_t ssThreshDctcp = TcpDctcp::GetSsThresh(tcb, bytesInFlight);
    
    double currentAlpha = 2.0 * (1.0 - static_cast<double>(ssThreshDctcp) / static_cast<double>(tcb->m_cWnd));
    currentAlpha = std::min(1.0, std::max(0.0, currentAlpha));

    // --- PROACTIVE LOGIC START ---
    // Update EWMA: predicted = (1-beta)*predicted + beta*current
    m_predictedAlpha = (1.0 - m_beta) * m_predictedAlpha + m_beta * currentAlpha;

    // Proactive Alpha: If current > predicted, congestion is rising. 
    // We "overshoot" the current alpha slightly to act early.
    double proactiveAlpha = std::max(currentAlpha, m_predictedAlpha);
    // --- PROACTIVE LOGIC END ---

    double gamma = 1.0; 
    double penalty = ComputePenalty(proactiveAlpha, gamma, m_r);

    return std::max(2 * tcb->m_segmentSize,
                    static_cast<uint32_t>(std::round((1.0 - penalty / 2.0) * tcb->m_cWnd)));
}

double
TcpSdnD2tcpMod::ComputePenalty(double alpha, double gamma, double r)
{
    if (alpha <= 0.0) return 0.0;
    
    // d = (exp(alpha/gamma)-1)/(e-1)
    double d = (std::exp(alpha / gamma) - 1.0) / (std::exp(1.0) - 1.0);
    d = std::min(1.0, std::max(0.0, d));

    // SDN-D2TCP Correction: p = alpha^(d+r) 
    return std::min(1.0, std::max(0.0, std::pow(alpha, d + r)));
}

} // namespace ns3
