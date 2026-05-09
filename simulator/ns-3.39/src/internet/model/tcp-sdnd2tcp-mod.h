#ifndef TCP_SDND2TCP_MOD_H
#define TCP_SDND2TCP_MOD_H

#include "tcp-sdnd2tcp.h"

namespace ns3
{

class TcpSdnD2tcpMod : public TcpSdnD2tcp
{
  public:
    static TypeId GetTypeId();

    TcpSdnD2tcpMod();
    TcpSdnD2tcpMod(const TcpSdnD2tcpMod& sock);

    ~TcpSdnD2tcpMod() override;

    std::string GetName() const override;
    Ptr<TcpCongestionOps> Fork() override;

    uint32_t GetSsThresh(Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight) override;

  protected:
    double m_predictedAlpha;
    static constexpr double m_beta = 0.25;
};

} // namespace ns3
#endif

