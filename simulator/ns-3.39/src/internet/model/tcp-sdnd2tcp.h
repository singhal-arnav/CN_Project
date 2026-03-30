#ifndef TCP_SDND2TCP_H
#define TCP_SDND2TCP_H

#include "tcp-d2tcp.h"

namespace ns3 {

class TcpSdnD2tcp : public TcpD2tcp
{
public:
  static TypeId GetTypeId();
  
  TcpSdnD2tcp();
  TcpSdnD2tcp(const TcpSdnD2tcp& sock);
  
  ~TcpSdnD2tcp() override;

  std::string GetName() const override;
  Ptr<TcpCongestionOps> Fork() override;

  // Overriding to implement p = alpha^(d + r)
  uint32_t GetSsThresh(Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight) override;
  
  void SetPriorityFactor (double r);
  
  static double ComputePenalty(double alpha, double gamma, double r);

protected:
  double m_r; // priority factor
};

} // namespace ns3
#endif
