#ifndef TCP_D2TCP_H
#define TCP_D2TCP_H

#include "tcp-dctcp.h"

#include "ns3/nstime.h"
#include "ns3/traced-callback.h"

namespace ns3
{

class TcpD2tcp : public TcpDctcp
{
  public:
    static TypeId GetTypeId();

    TcpD2tcp();

    TcpD2tcp(const TcpD2tcp& sock);

    ~TcpD2tcp() override;

    std::string GetName() const override;
    Ptr<TcpCongestionOps> Fork() override;

    uint32_t GetSsThresh(Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight) override;

    void SetDeadline(Time deadline);

    void SetFlowStartTime(Time startTime);

    typedef void (*PenaltyTracedCallback)(double alpha,
                                          double gamma,
                                          double penalty,
                                          uint32_t ssThresh);

  protected:
    double ComputeGamma() const;

    static double ComputePenalty(double alpha, double d);

    Time m_deadline;
    Time m_flowStartTime;

    static constexpr double D_MIN = 0.5;   //!< Lower cap on d (paper Section 4.1.1)
    static constexpr double D_MAX = 2.0;   //!< Upper cap on d (paper Section 4.1.1)

    TracedCallback<double, double, double, uint32_t> m_tracePenalty;
};

} // namespace ns3

#endif

