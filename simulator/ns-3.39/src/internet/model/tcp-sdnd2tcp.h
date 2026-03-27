#ifndef TCP_SDND2TCP_H
#define TCP_SDND2TCP_H

#include "tcp-d2tcp.h"

namespace ns3 {

class TcpSdnD2tcp : public TcpD2tcp
{
public:
  static TypeId GetTypeId (void);
  TcpSdnD2tcp (void);
  TcpSdnD2tcp (const TcpSdnD2tcp& sock);
  virtual ~TcpSdnD2tcp (void);

  virtual std::string GetName () const;
  virtual Ptr<TcpCongestionOps> Fork ();

  // Overriding to implement p = alpha^(d + r) [cite: 32, 195]
  virtual uint32_t GetSsThresh (Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight);

  // New SDN penalty logic 
  static double ComputePenalty (double alpha, double gamma, double r);

private:
  double m_r; // The NEW priority factor [cite: 194]
};

} // namespace ns3
#endif
